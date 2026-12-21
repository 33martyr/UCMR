// np_matching2.cpp - sceNpMatching2 (rooms) over RPCN's Matching2 commands (see np_matching2.h). Used by Uncharted 2
// GOTY; Uncharted 3 imports only GetEventData / ClearEventData, which pass through until a game calls
// sceNpMatching2Init2.
//
// How it maps (behaviour from our notes RPCN-MATCHING2.md, our PC client u2_online.cpp and PORT-MATCHMAKING.md):
//   - ContextStartAsync: waits for the RPCN session, asks GetServerList (12) and then fires the Start event; the
//     server list is what GetServerIdListLocal returns. GetServerInfo / Create- / DeleteServerContext are local.
//   - Requests: GetWorldInfoList 13, CreateJoinRoom 14, JoinRoom 15, LeaveRoom 16, SearchRoom 17,
//     SetRoomDataExternal 19, SetRoomDataInternal 21, SetRoomMemberDataInternal 23, SignalingGetPingInfo 25,
//     GetRoomMemberDataExternalList 62. Replies become SDK event data; the request callback fires from the frame hook.
//   - GrantRoomOwner / KickoutRoomMember: RPCN has no such command; answered locally (success, no data).
//   - Notifications 0..4 -> room events MemberJoined / MemberLeft / RoomDestroyed / UpdatedRoomDataInternal /
//     UpdatedRoomMemberDataInternal; 9 -> room message. RPCN moves the ownership silently when the owner leaves, so
//     after the owner's MemberLeft the room data is read again (GetRoomDataInternal 20) and RoomOwnerChanged is fired
//     from it (our PC client does the same).
//   - Signaling: U2 creates its rooms with signaling type NONE and connects every member itself through
//     sceNpSignaling (np_signaling.cpp), so no Matching2 signaling is needed.
//   - Event data: built in our heap with offsets in place of pointers; GetEventData copies it into the game's buffer
//     and turns the offsets into addresses of that buffer, then frees it (ClearEventData frees without copying).
#include "np_matching2.h"

#include "np_common.h"
#include "rpcn.h"

namespace m2 {

// ============================================================================================ game memory
namespace {

const uint8_t *G(uint32_t a) { return (const uint8_t *)rt::ptr(a); }
uint8_t g8(uint32_t a) { return *G(a); }
uint16_t g16(uint32_t a) { return rt::get_be16(G(a)); }
uint32_t g32(uint32_t a) { return rt::get_be32(G(a)); }
uint64_t g64(uint32_t a) { return rt::get_be64(G(a)); }
uint32_t min32(uint32_t a, uint32_t b) { return a < b ? a : b; }

enum : uint32_t { ERR_OUT_OF_MEMORY = 0x80022301 };

// ============================================================================================ request bodies
constexpr uint32_t SCR = 640;   // one sub-message (a 256-byte attribute and its keys fit)

// A shape-A body under construction: [com id 12][u32 LE length][proto3][scratch 1][scratch 2]. Sub-messages are
// built in a scratch area and then copied as a length-delimited field (one nesting level inside another: filters).
struct Body {
    uint8_t *mem = nullptr;
    rpcn::PbOut o;
    uint8_t *s1 = nullptr, *s2 = nullptr;
    bool begin(uint32_t cap) {
        mem = (uint8_t *)rt::alloc(16 + cap + 2 * SCR);
        if (!mem) return false;
        o.init(mem + 16, cap);
        s1 = mem + 16 + cap;
        s2 = s1 + SCR;
        return true;
    }
    // The finished body in a block of its own size; nullptr (and *err) on overflow / no memory.
    uint8_t *finish(const char com[12], uint32_t *len, int32_t *err) {
        uint8_t *out = nullptr;
        if (o.err) *err = (int32_t)ERR_INVALID_ARGUMENT;
        else if (!(out = (uint8_t *)rt::alloc(16 + o.n))) *err = (int32_t)ERR_OUT_OF_MEMORY;
        else {
            rt::mem_copy(out, com, 12);
            rt::put_le32(out + 12, o.n);
            rt::mem_copy(out + 16, mem + 16, o.n);
            *len = 16 + o.n;
        }
        rt::release(mem);
        mem = nullptr;
        return out;
    }
};

template <class F> void sub(rpcn::PbOut &o, uint32_t field, uint8_t *scratch, F fill) {
    rpcn::PbOut m;
    m.init(scratch, SCR);
    fill(m);
    if (m.err) { o.err = true; return; }
    o.key(field, 2);   // always written, also when empty (wrappers and attributes must be present)
    o.varint(m.n);
    o.raw(scratch, m.n);
}

// BinAttr array checks: count, id range, size, data present.
int32_t check_bin(uint32_t arr, uint32_t num, uint32_t max_num, uint16_t lo, uint16_t hi, uint32_t max_size) {
    if (num > max_num || (num && !arr)) return (int32_t)ERR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < num; i++) {
        uint32_t a = arr + i * BIN_SIZE;
        uint16_t id = g16(a + BIN_ID);
        uint32_t size = g32(a + BIN_SIZE_);
        if (id < lo || id > hi) return (int32_t)ERR_INVALID_ATTRIBUTE_ID;
        if (size > max_size) return (int32_t)ERR_INVALID_ATTRIBUTE_SIZE;
        if (size && !g32(a + BIN_PTR)) return (int32_t)ERR_INVALID_ARGUMENT;
    }
    return 0;
}
int32_t check_int(uint32_t arr, uint32_t num) {
    if (num > 8 || (num && !arr)) return (int32_t)ERR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < num; i++) {
        uint16_t id = g16(arr + i * INT_SIZE + INT_ID);
        if (id < ATTR_SEARCHABLE_INT_FIRST || id > ATTR_SEARCHABLE_INT_LAST) return (int32_t)ERR_INVALID_ATTRIBUTE_ID;
    }
    return 0;
}
// BinAttr {1 id u16 wrapper, 2 data bytes} from a game BinAttr at a
void bin_attr(rpcn::PbOut &m, uint32_t a) {
    m.wrap(1, g16(a + BIN_ID));
    uint32_t size = g32(a + BIN_SIZE_);
    if (size) m.bytes(2, G(g32(a + BIN_PTR)), size);
}
void put_bins(Body &b, uint32_t field, uint32_t arr, uint32_t num) {
    for (uint32_t i = 0; i < num; i++) sub(b.o, field, b.s1, [&](rpcn::PbOut &m) { bin_attr(m, arr + i * BIN_SIZE); });
}
// IntAttr {1 id u16 wrapper, 2 num uint32}
void put_ints(Body &b, uint32_t field, uint32_t arr, uint32_t num) {
    for (uint32_t i = 0; i < num; i++)
        sub(b.o, field, b.s1, [&](rpcn::PbOut &m) {
            m.wrap(1, g16(arr + i * INT_SIZE + INT_ID));
            m.u(2, g32(arr + i * INT_SIZE + INT_NUM));
        });
}
// PresenceOptionData {1 data bytes(16), 2 len}: always the 16 bytes, as RPCS3 sends it
void put_presence(Body &b, uint32_t field, uint32_t opt) {
    static const uint8_t zero[16] = {};
    const uint8_t *d = opt ? G(opt) : zero;
    uint32_t len = opt ? min32(g32(opt + PRESENCE_LEN), 16) : 0;
    sub(b.o, field, b.s1, [&](rpcn::PbOut &m) {
        m.bytes(1, d, 16);
        m.u(2, len);
    });
}
// packed repeated uint64 with one value
void put_packed_u64(rpcn::PbOut &o, uint32_t field, uint64_t v) {
    uint32_t n = 1;
    for (uint64_t x = v; x >= 0x80; x >>= 7) n++;
    o.key(field, 2);
    o.varint(n);
    o.varint(v);
}
int32_t check_users(uint32_t arr, uint32_t num) {
    if (num > 100 || (num && !arr)) return (int32_t)ERR_INVALID_ARGUMENT;
    char name[17];
    for (uint32_t i = 0; i < num; i++)
        if (!np::npid_read(G(arr + i * np::NPID_SIZE), name)) return (int32_t)ERR_INVALID_ARGUMENT;
    return 0;
}
void put_users(Body &b, uint32_t field, uint32_t arr, uint32_t num) {
    char name[17];
    for (uint32_t i = 0; i < num; i++)
        if (np::npid_read(G(arr + i * np::NPID_SIZE), name)) b.o.str(field, name);
}

}  // namespace

bool com_id_text(const uint8_t *sdk, char out[13]) {
    for (uint32_t i = 0; i < 9; i++) {
        char c = (char)sdk[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
        out[i] = c;
    }
    uint32_t num = sdk[COMID_NUM];
    if (num > 99) return false;
    out[9] = '_';
    out[10] = (char)('0' + num / 10);
    out[11] = (char)('0' + num % 10);
    out[12] = 0;
    return true;
}

// CreateJoinRoomRequest (RPCN-MATCHING2.md 2.3)
uint8_t *body_create_join_room(const char com[12], uint32_t req, uint32_t *len, int32_t *err) {
    *err = 0;
    uint32_t max_slot = g32(req + CJR_MAX_SLOT);
    if (!max_slot || max_slot > 64) { *err = (int32_t)ERR_INVALID_MAX_SLOT; return nullptr; }
    uint32_t bi = g32(req + CJR_BIN_INTERNAL), nbi = g32(req + CJR_BIN_INTERNAL_NUM);
    uint32_t si = g32(req + CJR_SINT), nsi = g32(req + CJR_SINT_NUM);
    uint32_t sb = g32(req + CJR_SBIN), nsb = g32(req + CJR_SBIN_NUM);
    uint32_t be = g32(req + CJR_BIN_EXTERNAL), nbe = g32(req + CJR_BIN_EXTERNAL_NUM);
    uint32_t mb = g32(req + CJR_MEMBER_BIN), nmb = g32(req + CJR_MEMBER_BIN_NUM);
    uint32_t gc = g32(req + CJR_GROUP_CONFIG), ngc = g32(req + CJR_GROUP_CONFIG_NUM);
    uint32_t al = g32(req + CJR_ALLOWED), nal = g32(req + CJR_ALLOWED_NUM);
    uint32_t bl = g32(req + CJR_BLOCKED), nbl = g32(req + CJR_BLOCKED_NUM);
    int32_t e;
    if ((e = check_bin(bi, nbi, 2, ATTR_BIN_INTERNAL_1, ATTR_BIN_INTERNAL_2, 256)) || (e = check_int(si, nsi)) ||
        (e = check_bin(sb, nsb, 1, ATTR_SEARCHABLE_BIN, ATTR_SEARCHABLE_BIN, 64)) ||
        (e = check_bin(be, nbe, 2, ATTR_BIN_EXTERNAL_1, ATTR_BIN_EXTERNAL_2, 256)) ||
        (e = check_bin(mb, nmb, 1, ATTR_MEMBER_BIN_INTERNAL, ATTR_MEMBER_BIN_INTERNAL, 64)) || (e = check_users(al, nal)) ||
        (e = check_users(bl, nbl))) {
        *err = e;
        return nullptr;
    }
    if (ngc > 16 || (ngc && !gc)) { *err = (int32_t)ERR_INVALID_ARGUMENT; return nullptr; }
    Body b;
    if (!b.begin(2048 + (nal + nbl) * 20 + ngc * 24)) { *err = (int32_t)ERR_OUT_OF_MEMORY; return nullptr; }
    b.o.u(1, g32(req + CJR_WORLD_ID));
    b.o.u(2, g64(req + CJR_LOBBY_ID));
    b.o.u(3, max_slot);
    b.o.u(4, g32(req + CJR_FLAG_ATTR));
    put_bins(b, 5, bi, nbi);
    put_ints(b, 6, si, nsi);
    put_bins(b, 7, sb, nsb);
    put_bins(b, 8, be, nbe);
    if (uint32_t pw = g32(req + CJR_PASSWORD)) b.o.bytes(9, G(pw), 8);
    for (uint32_t i = 0; i < ngc; i++) {   // GroupConfig {1 slotNum, 2 label, 3 withPassword}
        uint32_t a = gc + i * GCF_SIZE;
        sub(b.o, 10, b.s1, [&](rpcn::PbOut &m) {
            m.u(1, g32(a + GCF_SLOT_NUM));
            if (g8(a + GCF_WITH_LABEL)) m.bytes(2, G(a + GCF_LABEL), 8);
            m.u(3, g8(a + GCF_WITH_PASSWORD) ? 1 : 0);
        });
    }
    if (uint32_t mask = g32(req + CJR_PASSWORD_SLOT_MASK)) b.o.u(11, g64(mask));
    put_users(b, 12, al, nal);
    put_users(b, 13, bl, nbl);
    if (uint32_t lbl = g32(req + CJR_GROUP_LABEL)) b.o.bytes(14, G(lbl), 8);
    put_bins(b, 15, mb, nmb);
    b.o.wrap(16, g8(req + CJR_TEAM_ID));   // required, also for team 0
    if (uint32_t sop = g32(req + CJR_SIG_OPT))
        sub(b.o, 17, b.s1, [&](rpcn::PbOut &m) {
            m.wrap(1, g8(sop + SOP_TYPE));
            m.wrap(2, g8(sop + SOP_FLAG));
            m.wrap(3, g16(sop + SOP_HUB));
        });
    return b.finish(com, len, err);
}

// JoinRoomRequest (2.4)
uint8_t *body_join_room(const char com[12], uint32_t req, uint32_t *len, int32_t *err) {
    *err = 0;
    uint32_t mb = g32(req + JR_MEMBER_BIN), nmb = g32(req + JR_MEMBER_BIN_NUM);
    if ((*err = check_bin(mb, nmb, 1, ATTR_MEMBER_BIN_INTERNAL, ATTR_MEMBER_BIN_INTERNAL, 64))) return nullptr;
    Body b;
    if (!b.begin(512)) { *err = (int32_t)ERR_OUT_OF_MEMORY; return nullptr; }
    b.o.u(1, g64(req + JR_ROOM_ID));
    if (uint32_t pw = g32(req + JR_PASSWORD)) b.o.bytes(2, G(pw), 8);
    if (uint32_t lbl = g32(req + JR_GROUP_LABEL)) b.o.bytes(3, G(lbl), 8);
    put_bins(b, 4, mb, nmb);
    put_presence(b, 5, req + JR_OPT);
    b.o.wrap(6, g8(req + JR_TEAM_ID));
    return b.finish(com, len, err);
}

// LeaveRoomRequest (2.5)
uint8_t *body_leave_room(const char com[12], uint64_t room, uint32_t opt_data, uint32_t *len) {
    int32_t err = 0;
    Body b;
    if (!b.begin(64)) return nullptr;
    b.o.u(1, room);
    put_presence(b, 2, opt_data);
    return b.finish(com, len, &err);
}

// SearchRoomRequest (2.6)
uint8_t *body_search_room(const char com[12], uint32_t req, uint32_t *len, int32_t *err) {
    *err = 0;
    uint32_t inf = g32(req + SR_INT_FILTER), ninf = g32(req + SR_INT_FILTER_NUM);
    uint32_t bnf = g32(req + SR_BIN_FILTER), nbnf = g32(req + SR_BIN_FILTER_NUM);
    uint32_t at = g32(req + SR_ATTR), nat = g32(req + SR_ATTR_NUM);
    if (ninf > 16 || (ninf && !inf) || nbnf > 4 || (nbnf && !bnf) || nat > 16 || (nat && !at)) {
        *err = (int32_t)ERR_INVALID_ARGUMENT;
        return nullptr;
    }
    for (uint32_t i = 0; i < ninf; i++) {   // operators 1 EQ .. 6 GE on the searchable ints
        uint32_t a = inf + i * ISF_SIZE;
        uint8_t op = g8(a + ISF_OP);
        if (op < 1 || op > 6) { *err = (int32_t)ERR_INVALID_ARGUMENT; return nullptr; }
        if ((*err = check_int(a + ISF_ATTR, 1))) return nullptr;
    }
    for (uint32_t i = 0; i < nbnf; i++) {   // EQ / NE only (other operators break RPCN's search task)
        uint32_t a = bnf + i * BSF_SIZE;
        uint8_t op = g8(a + BSF_OP);
        if (op < 1 || op > 2) { *err = (int32_t)ERR_INVALID_ARGUMENT; return nullptr; }
        if ((*err = check_bin(a + BSF_ATTR, 1, 1, ATTR_SEARCHABLE_BIN, ATTR_SEARCHABLE_BIN, 64))) return nullptr;
    }
    for (uint32_t i = 0; i < nat; i++) {
        uint16_t id = g16(at + i * 2);
        if (id < ATTR_SEARCHABLE_INT_FIRST || id > ATTR_BIN_EXTERNAL_2) { *err = (int32_t)ERR_INVALID_ATTRIBUTE_ID; return nullptr; }
    }
    Body b;
    if (!b.begin(1024)) { *err = (int32_t)ERR_OUT_OF_MEMORY; return nullptr; }
    b.o.u(1, (uint64_t)(int64_t)(int32_t)g32(req + SR_OPTION));
    b.o.u(2, g32(req + SR_WORLD_ID));
    b.o.u(3, g64(req + SR_LOBBY_ID));
    b.o.u(4, g32(req + SR_START));
    b.o.u(5, g32(req + SR_MAX));
    b.o.u(6, g32(req + SR_FLAG_FILTER));
    b.o.u(7, g32(req + SR_FLAG_ATTR));
    for (uint32_t i = 0; i < ninf; i++) {   // IntSearchFilter {1 op u8 wrapper, 2 IntAttr}
        uint32_t a = inf + i * ISF_SIZE;
        sub(b.o, 8, b.s1, [&](rpcn::PbOut &m) {
            m.wrap(1, g8(a + ISF_OP));
            sub(m, 2, b.s2, [&](rpcn::PbOut &x) {
                x.wrap(1, g16(a + ISF_ATTR + INT_ID));
                x.u(2, g32(a + ISF_ATTR + INT_NUM));
            });
        });
    }
    for (uint32_t i = 0; i < nbnf; i++) {   // BinSearchFilter {1 op u8 wrapper, 2 BinAttr}
        uint32_t a = bnf + i * BSF_SIZE;
        sub(b.o, 9, b.s1, [&](rpcn::PbOut &m) {
            m.wrap(1, g8(a + BSF_OP));
            sub(m, 2, b.s2, [&](rpcn::PbOut &x) { bin_attr(x, a + BSF_ATTR); });
        });
    }
    for (uint32_t i = 0; i < nat; i++) b.o.wrap(10, g16(at + i * 2));
    return b.finish(com, len, err);
}

// SetRoomDataExternalRequest (2.8)
uint8_t *body_set_room_data_external(const char com[12], uint32_t req, uint32_t *len, int32_t *err) {
    uint32_t si = g32(req + SRE_SINT), nsi = g32(req + SRE_SINT_NUM);
    uint32_t sb = g32(req + SRE_SBIN), nsb = g32(req + SRE_SBIN_NUM);
    uint32_t be = g32(req + SRE_BIN), nbe = g32(req + SRE_BIN_NUM);
    if ((*err = check_int(si, nsi)) || (*err = check_bin(sb, nsb, 1, ATTR_SEARCHABLE_BIN, ATTR_SEARCHABLE_BIN, 64)) ||
        (*err = check_bin(be, nbe, 2, ATTR_BIN_EXTERNAL_1, ATTR_BIN_EXTERNAL_2, 256)))
        return nullptr;
    Body b;
    if (!b.begin(1024)) { *err = (int32_t)ERR_OUT_OF_MEMORY; return nullptr; }
    b.o.u(1, g64(req + SRE_ROOM_ID));
    put_ints(b, 2, si, nsi);
    put_bins(b, 3, sb, nsb);
    put_bins(b, 4, be, nbe);
    return b.finish(com, len, err);
}

// SetRoomDataInternalRequest (2.10)
uint8_t *body_set_room_data_internal(const char com[12], uint32_t req, uint32_t *len, int32_t *err) {
    uint32_t bi = g32(req + SRI_BIN), nbi = g32(req + SRI_BIN_NUM);
    uint32_t pc = g32(req + SRI_PW_CONFIG), npc = g32(req + SRI_PW_CONFIG_NUM);
    uint32_t rk = g32(req + SRI_OWNER_RANK), nrk = g32(req + SRI_OWNER_RANK_NUM);
    if ((*err = check_bin(bi, nbi, 2, ATTR_BIN_INTERNAL_1, ATTR_BIN_INTERNAL_2, 256))) return nullptr;
    if (npc > 16 || (npc && !pc) || nrk > 64 || (nrk && !rk)) { *err = (int32_t)ERR_INVALID_ARGUMENT; return nullptr; }
    Body b;
    if (!b.begin(1024 + nrk * 6 + npc * 8)) { *err = (int32_t)ERR_OUT_OF_MEMORY; return nullptr; }
    b.o.u(1, g64(req + SRI_ROOM_ID));
    b.o.u(2, g32(req + SRI_FLAG_FILTER));
    b.o.u(3, g32(req + SRI_FLAG_ATTR));
    put_bins(b, 4, bi, nbi);
    for (uint32_t i = 0; i < npc; i++)   // RoomGroupPasswordConfig {u8 groupId, bool withPassword} -> {1 w, 2 bool}
        sub(b.o, 5, b.s1, [&](rpcn::PbOut &m) {
            m.wrap(1, g8(pc + i * 2));
            m.u(2, g8(pc + i * 2 + 1) ? 1 : 0);
        });
    if (uint32_t mask = g32(req + SRI_PASSWORD_SLOT_MASK)) put_packed_u64(b.o, 6, g64(mask));
    for (uint32_t i = 0; i < nrk; i++) b.o.wrap(7, g16(rk + i * 2));
    return b.finish(com, len, err);
}

// SetRoomMemberDataInternalRequest (2.12): RPCN wants exactly one member attribute 0x59
uint8_t *body_set_room_member_data_internal(const char com[12], uint32_t req, uint32_t *len, int32_t *err) {
    uint32_t mb = g32(req + SMI_BIN), nmb = g32(req + SMI_BIN_NUM);
    if (nmb != 1) { *err = (int32_t)ERR_INVALID_ARGUMENT; return nullptr; }
    if ((*err = check_bin(mb, nmb, 1, ATTR_MEMBER_BIN_INTERNAL, ATTR_MEMBER_BIN_INTERNAL, 64))) return nullptr;
    Body b;
    if (!b.begin(256)) { *err = (int32_t)ERR_OUT_OF_MEMORY; return nullptr; }
    b.o.u(1, g64(req + SMI_ROOM_ID));
    b.o.wrap(2, g16(req + SMI_MEMBER_ID));
    b.o.wrap(3, g8(req + SMI_TEAM_ID));
    put_bins(b, 4, mb, nmb);
    return b.finish(com, len, err);
}

// GetRoomDataInternalRequest (2.9): {1 roomId}
uint8_t *body_get_room_data_internal(const char com[12], uint64_t room, uint32_t *len) {
    int32_t err = 0;
    Body b;
    if (!b.begin(32)) return nullptr;
    b.o.u(1, room);
    return b.finish(com, len, &err);
}

uint8_t *body_raw(const char com[12], uint64_t value, uint32_t value_bytes, uint32_t *len) {
    uint8_t *b = (uint8_t *)rt::alloc(12 + 8);
    if (!b) return nullptr;
    rt::mem_copy(b, com, 12);
    if (value_bytes == 2) rt::put_le16(b + 12, (uint16_t)value);
    else if (value_bytes == 8) rt::put_le64(b + 12, value);
    else value_bytes = 0;
    *len = 12 + value_bytes;
    return b;
}

// ============================================================================================ event data
void blob_free(Blob *b) {
    if (b->data) rt::release(b->data);
    b->data = nullptr;
    b->size = b->nrel = 0;
    b->rel = nullptr;
}

void blob_place(const Blob &b, uint8_t *dst, uint32_t dst_addr) {
    rt::mem_copy(dst, b.data, b.size);
    for (uint32_t i = 0; i < b.nrel; i++) {
        uint32_t o = b.rel[i];
        rt::put_be32(dst + o, rt::get_be32(b.data + o) + dst_addr);
    }
}

namespace {

// Block writer. Run twice: first without memory (b == nullptr) to measure the size and the pointer count, then into
// a block of exactly that size. Every write is bounds-checked.
struct Out {
    uint8_t *b = nullptr;
    uint32_t n = 0, cap = 0;
    uint32_t *rel = nullptr;
    uint32_t nrel = 0, relcap = 0;
    bool err = false;
    uint32_t take(uint32_t size, uint32_t align) {
        uint32_t o = (n + align - 1) & ~(align - 1);
        if (b && (o > cap || size > cap - o)) { err = true; return 0; }
        n = o + size;
        return o;
    }
    bool ok(uint32_t o, uint32_t k) const { return b && !err && o <= cap && k <= cap - o; }
    void u8(uint32_t o, uint8_t v) { if (ok(o, 1)) b[o] = v; }
    void u16(uint32_t o, uint16_t v) { if (ok(o, 2)) rt::put_be16(b + o, v); }
    void u32(uint32_t o, uint32_t v) { if (ok(o, 4)) rt::put_be32(b + o, v); }
    void u64(uint32_t o, uint64_t v) { if (ok(o, 8)) rt::put_be64(b + o, v); }
    void mem(uint32_t o, const void *p, uint32_t k) { if (k && ok(o, k)) rt::mem_copy(b + o, p, k); }
    void ptr(uint32_t o, uint32_t target) {
        u32(o, target);
        if (b) {
            if (nrel < relcap) rel[nrel] = o;
            else err = true;
        }
        nrel++;
    }
};

template <class F> bool make(F fill, Blob *out) {
    out->data = nullptr;
    out->size = out->nrel = 0;
    out->rel = nullptr;
    Out m;
    if (!fill(m) || m.err) return false;
    uint32_t size = (m.n + 7) & ~7u;
    uint8_t *mem = (uint8_t *)rt::alloc_zero(size + m.nrel * 4 + 8);
    if (!mem) return false;
    Out w;
    w.b = mem;
    w.cap = size;
    w.rel = (uint32_t *)(mem + size);
    w.relcap = m.nrel;
    if (!fill(w) || w.err || w.n != m.n || w.nrel != m.nrel) {
        rt::release(mem);
        return false;
    }
    out->data = mem;
    out->size = size;
    out->rel = w.rel;
    out->nrel = w.nrel;
    return true;
}

// proto3 iteration: fn(field, varint, sub pointer, sub length) for every field; false if the message is malformed.
template <class F> bool each(const uint8_t *p, uint32_t n, F fn) {
    rpcn::PbIn in;
    in.init(p, n);
    uint32_t f, sn;
    uint64_t v;
    const uint8_t *sp;
    while (in.next(&f, &v, &sp, &sn)) fn(f, v, sp, sn);
    return !in.err;
}
uint32_t wrapped(const uint8_t *sp, uint32_t sn) { return sp ? rpcn::pb_wrapped(sp, sn) : 0; }

// UserInfo {1 npId, 2 onlineName, 3 avatarUrl}: the NP ID handle
void user_npid(const uint8_t *pb, uint32_t n, char out[17]) {
    out[0] = 0;
    each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        if (f == 1 && sp) {
            uint32_t k = min32(sn, 16);
            rt::mem_copy(out, sp, k);
            out[k] = 0;
        }
    });
}
// RoomMemberDataInternal: memberId (3) and the NP ID of its userInfo (1)
void member_ident(const uint8_t *pb, uint32_t n, uint16_t *id, char npid[17]) {
    *id = 0;
    npid[0] = 0;
    each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        if (f == 3 && !sp) *id = (uint16_t)v;
        else if (f == 1 && sp) user_npid(sp, sn, npid);
    });
}

// SceNpUserInfo2 at `at` from UserInfo
void put_user(Out &o, uint32_t at, const uint8_t *pb, uint32_t n, const Who &w) {
    char npid[17];
    user_npid(pb, n, npid);
    if (o.ok(at, np::NPID_SIZE)) np::npid_write(o.b + at, npid);
    // A context made with these options gets an online name and an avatar URL for every user from PSN, and games
    // read them without a check (Uncharted 2 copies the avatar URL of every room member). So both are always there:
    // RPCN leaves an empty one out of its message, then the name is the account name and the URL an empty string.
    const uint32_t name = (w.option & OPT_ONLINE_NAME) ? o.take(ONLINE_NAME_BYTES, 4) : 0;
    const uint32_t url = (w.option & OPT_AVATAR_URL) ? o.take(AVATAR_URL_BYTES, 4) : 0;
    bool named = false;
    each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        if (f == 2 && sp && sn && (w.option & OPT_ONLINE_NAME)) {
            o.mem(name, sp, min32(sn, 48));
            named = true;
        } else if (f == 3 && sp && sn && (w.option & OPT_AVATAR_URL)) {
            o.mem(url, sp, min32(sn, 127));
        }
    });
    if (w.option & OPT_ONLINE_NAME) {
        if (!named) o.mem(name, npid, (uint32_t)rt::str_len(npid));
        o.ptr(at + UI2_ONLINE_NAME, name);
    }
    if (w.option & OPT_AVATAR_URL) o.ptr(at + UI2_AVATAR_URL, url);
}
// SceNpMatching2BinAttr at `at` from BinAttr {1 id w, 2 data}
void put_bin(Out &o, uint32_t at, const uint8_t *pb, uint32_t n) {
    each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        if (f == 1) o.u16(at + BIN_ID, (uint16_t)wrapped(sp, sn));
        else if (f == 2 && sp && sn) {
            uint32_t p = o.take(sn, 4);
            o.mem(p, sp, sn);
            o.ptr(at + BIN_PTR, p);
            o.u32(at + BIN_SIZE_, sn);
        }
    });
}
uint16_t bin_id(const uint8_t *pb, uint32_t n) {   // the id of a BinAttr
    uint16_t id = 0;
    each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) { if (f == 1) id = (uint16_t)wrapped(sp, sn); });
    return id;
}
// SceNpMatching2IntAttr from IntAttr {1 id w, 2 num}
void put_int(Out &o, uint32_t at, const uint8_t *pb, uint32_t n) {
    each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        if (f == 1) o.u16(at + INT_ID, (uint16_t)wrapped(sp, sn));
        else if (f == 2 && !sp) o.u32(at + INT_NUM, (uint32_t)v);
    });
}
// SceNpMatching2RoomGroup from RoomGroup {1 groupId w, 2 withPassword, 3 label, 4 slotNum, 5 curGroupMemberNum}
void put_group(Out &o, uint32_t at, const uint8_t *pb, uint32_t n) {
    each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        if (f == 1) o.u8(at + GRP_ID, (uint8_t)wrapped(sp, sn));
        else if (f == 2 && !sp) o.u8(at + GRP_WITH_PASSWORD, v ? 1 : 0);
        else if (f == 3 && sp && sn) { o.u8(at + GRP_WITH_LABEL, 1); o.mem(at + GRP_LABEL, sp, min32(sn, 8)); }
        else if (f == 4 && !sp) o.u32(at + GRP_SLOT_NUM, (uint32_t)v);
        else if (f == 5 && !sp) o.u32(at + GRP_CUR, (uint32_t)v);
    });
}
// An array of `count` entries of `size` bytes for every occurrence of `field`, filled by put(at, sub, len);
// *first = its offset (0 when count is 0).
template <class F>
uint32_t put_array(Out &o, const uint8_t *pb, uint32_t n, uint32_t field, uint32_t size, uint32_t align, F put,
                   uint32_t *first) {
    uint32_t count = 0;
    each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t) { if (f == field && sp) count++; });
    *first = 0;
    if (!count) return 0;
    uint32_t arr = o.take(count * size, align), i = 0;
    *first = arr;
    each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        if (f == field && sp && i < count) put(arr + size * i++, sp, sn);
    });
    return count;
}

// Where the bin attributes of a member / a room landed, by id (for the update infos' "changed" lists).
struct BinPlaces {
    uint32_t first, count;
    uint16_t id[8];
};

// SceNpMatching2RoomMemberDataInternal from RoomMemberDataInternal {1 userInfo, 2 joinDate, 3 memberId, 4 teamId w,
// 5 roomGroup, 6 natType w, 7 flagAttr, 8 repeated RoomMemberBinAttrInternal {1 updateDate, 2 data BinAttr}}
void put_member(Out &o, uint32_t at, const uint8_t *pb, uint32_t n, const Who &w, BinPlaces *bp) {
    each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        switch (f) {
        case 1: if (sp) put_user(o, at + MDI_USER, sp, sn, w); break;
        case 2: if (!sp) o.u64(at + MDI_JOIN_DATE, v); break;
        case 3: if (!sp) o.u16(at + MDI_MEMBER_ID, (uint16_t)v); break;
        case 4: o.u8(at + MDI_TEAM_ID, (uint8_t)wrapped(sp, sn)); break;
        case 5:
            if (sp) {
                uint32_t g = o.take(GRP_SIZE, 4);
                put_group(o, g, sp, sn);
                o.ptr(at + MDI_GROUP, g);
            }
            break;
        case 6: o.u8(at + MDI_NAT_TYPE, (uint8_t)wrapped(sp, sn)); break;
        case 7: if (!sp) o.u32(at + MDI_FLAG_ATTR, (uint32_t)v); break;
        default: break;
        }
    });
    uint32_t first, k = 0;
    uint32_t count = put_array(o, pb, n, 8, MBI_SIZE, 8, [&](uint32_t e, const uint8_t *sp, uint32_t sn) {
        each(sp, sn, [&](uint32_t f, uint64_t v, const uint8_t *s2, uint32_t n2) {
            if (f == 1 && !s2) o.u64(e + MBI_DATE, v);
            else if (f == 2 && s2) {
                put_bin(o, e + MBI_DATA, s2, n2);
                if (bp && k < 8) bp->id[k] = bin_id(s2, n2);
            }
        });
        k++;
    }, &first);
    if (count) {
        o.ptr(at + MDI_BIN, first);
        o.u32(at + MDI_BIN_NUM, count);
    }
    if (bp) { bp->first = first; bp->count = count < 8 ? count : 8; }
}

// SceNpMatching2RoomDataInternal from RoomDataInternal {1 serverId w, 2 worldId, 3 lobbyId, 4 roomId,
// 5 passwordSlotMask, 6 maxSlot, 7 members, 8 ownerId w, 9 groups, 10 flagAttr, 11 RoomBinAttrInternal
// {1 updateDate, 2 updateMemberId w, 3 data}}
void put_room(Out &o, uint32_t at, const uint8_t *pb, uint32_t n, const Who &w, RoomFacts *rf, BinPlaces *bp) {
    uint16_t owner = 0;
    uint64_t room = 0;
    each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        switch (f) {
        case 1: o.u16(at + RDI_SERVER_ID, (uint16_t)wrapped(sp, sn)); break;
        case 2: if (!sp) o.u32(at + RDI_WORLD_ID, (uint32_t)v); break;
        case 3: if (!sp) o.u64(at + RDI_LOBBY_ID, v); break;
        case 4: if (!sp) { o.u64(at + RDI_ROOM_ID, v); room = v; } break;
        case 5: if (!sp) o.u64(at + RDI_PASSWORD_SLOT_MASK, v); break;
        case 6: if (!sp) o.u32(at + RDI_MAX_SLOT, (uint32_t)v); break;
        case 8: owner = (uint16_t)wrapped(sp, sn); break;
        case 10: if (!sp) o.u32(at + RDI_FLAG_ATTR, (uint32_t)v); break;
        default: break;
        }
    });
    // members: one array, linked by next; "me" by NP ID, "owner" by member id
    uint32_t first, me_at = 0, owner_at = 0;
    uint16_t me_id = 0;
    uint32_t count = put_array(o, pb, n, 7, MDI_SIZE, 8, [&](uint32_t e, const uint8_t *sp, uint32_t sn) {
        put_member(o, e, sp, sn, w, nullptr);
        uint16_t id;
        char npid[17];
        member_ident(sp, sn, &id, npid);
        if (w.me && !rt::str_cmp(npid, w.me)) { me_at = e; me_id = id; }
        if (id && id == owner) owner_at = e;
    }, &first);
    for (uint32_t k = 0; k + 1 < count; k++) o.ptr(first + k * MDI_SIZE + MDI_NEXT, first + (k + 1) * MDI_SIZE);
    if (count) {
        o.ptr(at + RDI_MEMBERS, first);
        o.u32(at + RDI_MEMBERS_NUM, count);
    }
    if (me_at) o.ptr(at + RDI_ME, me_at);
    if (owner_at) o.ptr(at + RDI_OWNER, owner_at);
    uint32_t groups = put_array(o, pb, n, 9, GRP_SIZE, 4, [&](uint32_t e, const uint8_t *sp, uint32_t sn) {
        put_group(o, e, sp, sn);
    }, &first);
    if (groups) {
        o.ptr(at + RDI_GROUP, first);
        o.u32(at + RDI_GROUP_NUM, groups);
    }
    uint32_t k = 0;
    uint32_t bins = put_array(o, pb, n, 11, RBI_SIZE, 8, [&](uint32_t e, const uint8_t *sp, uint32_t sn) {
        each(sp, sn, [&](uint32_t f, uint64_t v, const uint8_t *s2, uint32_t n2) {
            if (f == 1 && !s2) o.u64(e + RBI_DATE, v);
            else if (f == 2) o.u16(e + RBI_MEMBER, (uint16_t)wrapped(s2, n2));
            else if (f == 3 && s2) {
                put_bin(o, e + RBI_DATA, s2, n2);
                if (bp && k < 8) bp->id[k] = bin_id(s2, n2);
            }
        });
        k++;
    }, &first);
    if (bins) {
        o.ptr(at + RDI_BIN, first);
        o.u32(at + RDI_BIN_NUM, bins);
    }
    if (bp) { bp->first = first; bp->count = bins < 8 ? bins : 8; }
    if (rf) { rf->room = room; rf->me = me_id; rf->owner = owner; }
}

// SceNpMatching2RoomDataExternal from RoomDataExternal (field numbers in RPCN-MATCHING2.md 4.5)
void put_room_ext(Out &o, uint32_t at, const uint8_t *pb, uint32_t n, const Who &w) {
    each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        switch (f) {
        case 1: o.u16(at + RDE_SERVER_ID, (uint16_t)wrapped(sp, sn)); break;
        case 2: if (!sp) o.u32(at + RDE_WORLD_ID, (uint32_t)v); break;
        case 3: o.u16(at + RDE_PUBLIC_SLOTS, (uint16_t)wrapped(sp, sn)); break;
        case 4: o.u16(at + RDE_PRIVATE_SLOTS, (uint16_t)wrapped(sp, sn)); break;
        case 5: if (!sp) o.u64(at + RDE_LOBBY_ID, v); break;
        case 6: if (!sp) o.u64(at + RDE_ROOM_ID, v); break;
        case 7: o.u16(at + RDE_OPEN_PUBLIC_SLOTS, (uint16_t)wrapped(sp, sn)); break;
        case 8: o.u16(at + RDE_MAX_SLOT, (uint16_t)wrapped(sp, sn)); break;
        case 9: o.u16(at + RDE_OPEN_PRIVATE_SLOTS, (uint16_t)wrapped(sp, sn)); break;
        case 10: o.u16(at + RDE_CUR_MEMBERS, (uint16_t)wrapped(sp, sn)); break;
        case 11: if (!sp) o.u64(at + RDE_PASSWORD_SLOT_MASK, v); break;
        case 12:
            if (sp) {
                uint32_t u = o.take(UI2_SIZE, 4);
                put_user(o, u, sp, sn, w);
                o.ptr(at + RDE_OWNER, u);
            }
            break;
        case 14: if (!sp) o.u32(at + RDE_FLAG_ATTR, (uint32_t)v); break;
        default: break;
        }
    });
    uint32_t first, c;
    c = put_array(o, pb, n, 13, GRP_SIZE, 4, [&](uint32_t e, const uint8_t *sp, uint32_t sn) { put_group(o, e, sp, sn); }, &first);
    if (c) { o.ptr(at + RDE_GROUP, first); o.u32(at + RDE_GROUP_NUM, c); }
    c = put_array(o, pb, n, 15, INT_SIZE, 4, [&](uint32_t e, const uint8_t *sp, uint32_t sn) { put_int(o, e, sp, sn); }, &first);
    if (c) { o.ptr(at + RDE_INT, first); o.u32(at + RDE_INT_NUM, c); }
    c = put_array(o, pb, n, 16, BIN_SIZE, 4, [&](uint32_t e, const uint8_t *sp, uint32_t sn) { put_bin(o, e, sp, sn); }, &first);
    if (c) { o.ptr(at + RDE_SBIN, first); o.u32(at + RDE_SBIN_NUM, c); }
    c = put_array(o, pb, n, 17, BIN_SIZE, 4, [&](uint32_t e, const uint8_t *sp, uint32_t sn) { put_bin(o, e, sp, sn); }, &first);
    if (c) { o.ptr(at + RDE_BIN, first); o.u32(at + RDE_BIN_NUM, c); }
}

// PresenceOptionData {1 data, 2 len} -> SceNpMatching2PresenceOptionData at `at`
void put_presence_data(Out &o, uint32_t at, const uint8_t *pb, uint32_t n) {
    each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        if (f == 1 && sp) o.mem(at, sp, min32(sn, 16));
        else if (f == 2 && !sp) o.u32(at + PRESENCE_LEN, min32((uint32_t)v, 16));
    });
}

// The pointers to the entries of `bp` whose id is in the repeated u16 wrapper `field` of pb.
void put_changed(Out &o, uint32_t ptr_at, uint32_t num_at, const BinPlaces &bp, uint32_t entry_size,
                 const uint8_t *pb, uint32_t n, uint32_t field) {
    uint32_t c = 0;
    uint16_t ids[8];
    each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        if (f != field || c >= 8) return;
        uint16_t id = (uint16_t)wrapped(sp, sn);
        for (uint32_t i = 0; i < bp.count; i++)
            if (bp.id[i] == id) { ids[c++] = id; break; }
    });
    if (!c) return;
    uint32_t arr = o.take(4 * c, 4);
    for (uint32_t k = 0; k < c; k++)
        for (uint32_t i = 0; i < bp.count; i++)
            if (bp.id[i] == ids[k]) { o.ptr(arr + 4 * k, bp.first + i * entry_size); break; }
    o.ptr(ptr_at, arr);
    o.u32(num_at, c);
}

bool sub_of(const uint8_t *pb, uint32_t n, uint32_t field, const uint8_t **sp_out, uint32_t *sn_out) {
    *sp_out = nullptr;
    *sn_out = 0;
    bool ok = each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        if (f == field && sp) { *sp_out = sp; *sn_out = sn; }
    });
    return ok && *sp_out;
}

}  // namespace

bool ev_server_info(uint16_t server, uint8_t status, Blob *out) {
    return make([&](Out &o) {
        uint32_t r = o.take(SERVER_INFO_SIZE, 8);
        o.u16(r, server);
        o.u8(r + 2, status);
        return true;
    }, out);
}

bool ev_world_list(const uint8_t *raw, uint32_t n, Blob *out) {
    if (n < 4) return false;
    uint32_t count = rt::get_le32(raw);
    if (count > (n - 4) / 4 || count > 256) return false;
    return make([&](Out &o) {
        uint32_t r = o.take(WORLD_LIST_SIZE, 8);
        if (count) {
            uint32_t arr = o.take(count * WORLD_SIZE, 4);
            for (uint32_t i = 0; i < count; i++) o.u32(arr + i * WORLD_SIZE + WORLD_ID, rt::get_le32(raw + 4 + 4 * i));
            o.ptr(r, arr);
        }
        o.u32(r + 4, count);
        return true;
    }, out);
}

bool ev_join_room(const uint8_t *pb, uint32_t n, const Who &w, Blob *out, RoomFacts *f) {
    const uint8_t *rd;
    uint32_t rn;
    if (!sub_of(pb, n, 1, &rd, &rn)) return false;   // CreateRoomResponse / JoinRoomResponse field 1
    return make([&](Out &o) {
        uint32_t r = o.take(JOIN_ROOM_SIZE, 8);
        uint32_t room = o.take(RDI_SIZE, 8);
        put_room(o, room, rd, rn, w, f, nullptr);
        o.ptr(r, room);
        return true;
    }, out);
}

bool ev_leave_room(uint64_t room, Blob *out) {
    return make([&](Out &o) {
        uint32_t r = o.take(LEAVE_ROOM_SIZE, 8);
        o.u64(r, room);
        return true;
    }, out);
}

bool ev_search_room(const uint8_t *pb, uint32_t n, const Who &w, Blob *out) {
    // SearchRoomResponse {1 startIndex, 2 total, 3 repeated RoomDataExternal}
    return make([&](Out &o) {
        uint32_t r = o.take(SEARCH_ROOM_SIZE, 8);
        bool ok = each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t) {
            if (f == 1 && !sp) o.u32(r, (uint32_t)v);
            else if (f == 2 && !sp) o.u32(r + 4, (uint32_t)v);
        });
        uint32_t first;
        uint32_t c = put_array(o, pb, n, 3, RDE_SIZE, 8, [&](uint32_t e, const uint8_t *sp, uint32_t sn) {
            put_room_ext(o, e, sp, sn, w);
        }, &first);
        for (uint32_t k = 0; k + 1 < c; k++) o.ptr(first + k * RDE_SIZE + RDE_NEXT, first + (k + 1) * RDE_SIZE);
        o.u32(r + 8, c);
        if (c) o.ptr(r + 12, first);
        return ok;
    }, out);
}

bool ev_member_ext_list(const uint8_t *pb, uint32_t n, const Who &w, Blob *out) {
    // GetRoomMemberDataExternalListResponse {1 repeated RoomMemberDataExternal {1 UserInfo, 2 joinDate, 3 role w}}
    return make([&](Out &o) {
        uint32_t r = o.take(MEMBER_EXT_LIST_SIZE, 8), first;
        uint32_t c = put_array(o, pb, n, 1, MDE_SIZE, 8, [&](uint32_t e, const uint8_t *sp, uint32_t sn) {
            each(sp, sn, [&](uint32_t f, uint64_t v, const uint8_t *s2, uint32_t n2) {
                if (f == 1 && s2) put_user(o, e + MDE_USER, s2, n2, w);
                else if (f == 2 && !s2) o.u64(e + MDE_JOIN_DATE, v);
                else if (f == 3) o.u8(e + MDE_ROLE, (uint8_t)wrapped(s2, n2));
            });
        }, &first);
        for (uint32_t k = 0; k + 1 < c; k++) o.ptr(first + k * MDE_SIZE + MDE_NEXT, first + (k + 1) * MDE_SIZE);
        if (c) o.ptr(r, first);
        o.u32(r + 4, c);
        return each(pb, n, [](uint32_t, uint64_t, const uint8_t *, uint32_t) {});
    }, out);
}

bool ev_ping_info(const uint8_t *pb, uint32_t n, Blob *out) {
    // GetPingInfoResponse {1 serverId w, 2 worldId, 3 roomId, 4 rtt}
    return make([&](Out &o) {
        uint32_t r = o.take(PING_INFO_SIZE, 8);
        return each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
            if (f == 1) o.u16(r, (uint16_t)wrapped(sp, sn));
            else if (f == 2 && !sp) o.u32(r + 4, (uint32_t)v);
            else if (f == 3 && !sp) o.u64(r + 8, v);
            else if (f == 4 && !sp) o.u32(r + 16, (uint32_t)v);
        });
    }, out);
}

bool ev_member_update(const uint8_t *pb, uint32_t n, const Who &w, Blob *out, uint16_t *member) {
    // RoomMemberUpdateInfo {1 RoomMemberDataInternal, 2 eventCause w, 3 optData}
    const uint8_t *md;
    uint32_t mn;
    if (!sub_of(pb, n, 1, &md, &mn)) return false;
    char npid[17];
    member_ident(md, mn, member, npid);
    return make([&](Out &o) {
        uint32_t r = o.take(MUI_SIZE, 8);
        uint32_t m = o.take(MDI_SIZE, 8);
        put_member(o, m, md, mn, w, nullptr);
        o.ptr(r + MUI_MEMBER, m);
        return each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
            if (f == 2) o.u8(r + MUI_CAUSE, (uint8_t)wrapped(sp, sn));
            else if (f == 3 && sp) put_presence_data(o, r + MUI_OPT, sp, sn);
        });
    }, out);
}

bool ev_room_update(const uint8_t *pb, uint32_t n, Blob *out) {
    // RoomUpdateInfo {1 eventCause w, 2 errorCode int32, 3 optData}
    return make([&](Out &o) {
        uint32_t r = o.take(RUI_SIZE, 8);
        return each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
            if (f == 1) o.u8(r + RUI_CAUSE, (uint8_t)wrapped(sp, sn));
            else if (f == 2 && !sp) o.u32(r + RUI_ERROR, (uint32_t)v);
            else if (f == 3 && sp) put_presence_data(o, r + RUI_OPT, sp, sn);
        });
    }, out);
}

bool ev_room_data_internal_update(const uint8_t *pb, uint32_t n, const Who &w, Blob *out, RoomFacts *f) {
    // {1 newRoomDataInternal, 2 prevFlagAttr, 3 prevRoomPasswordSlotMask, 4 newRoomGroup (bytes), 5 repeated u16w
    // newRoomBinAttrInternal (changed ids)}
    const uint8_t *rd;
    uint32_t rn;
    if (!sub_of(pb, n, 1, &rd, &rn)) return false;
    return make([&](Out &o) {
        uint32_t r = o.take(RDU_SIZE, 8);
        uint32_t room = o.take(RDI_SIZE, 8);
        BinPlaces bp{};
        put_room(o, room, rd, rn, w, f, &bp);
        o.ptr(r + RDU_ROOM, room);
        o.ptr(r + RDU_NEW_FLAG, room + RDI_FLAG_ATTR);
        o.ptr(r + RDU_NEW_MASK, room + RDI_PASSWORD_SLOT_MASK);
        uint32_t prev_flag = o.take(4, 4), prev_mask = o.take(8, 8);
        o.ptr(r + RDU_PREV_FLAG, prev_flag);
        o.ptr(r + RDU_PREV_MASK, prev_mask);
        bool ok = each(pb, n, [&](uint32_t fl, uint64_t v, const uint8_t *sp, uint32_t) {
            if (fl == 2 && !sp) o.u32(prev_flag, (uint32_t)v);
            else if (fl == 3 && !sp) o.u64(prev_mask, v);
        });
        put_changed(o, r + RDU_BIN, r + RDU_BIN_NUM, bp, RBI_SIZE, pb, n, 5);
        return ok;
    }, out);
}

bool ev_member_data_internal_update(const uint8_t *pb, uint32_t n, const Who &w, Blob *out) {
    // {1 newRoomMemberDataInternal, 2 prevFlagAttr, 3 prevTeamId w, 4 repeated u16w newRoomMemberBinAttrInternal}
    const uint8_t *md;
    uint32_t mn;
    if (!sub_of(pb, n, 1, &md, &mn)) return false;
    return make([&](Out &o) {
        uint32_t r = o.take(MDU_SIZE, 8);
        uint32_t m = o.take(MDI_SIZE, 8);
        BinPlaces bp{};
        put_member(o, m, md, mn, w, &bp);
        o.ptr(r + MDU_MEMBER, m);
        o.ptr(r + MDU_NEW_FLAG, m + MDI_FLAG_ATTR);
        o.ptr(r + MDU_NEW_TEAM, m + MDI_TEAM_ID);
        uint32_t prev_flag = o.take(4, 4);
        o.ptr(r + MDU_PREV_FLAG, prev_flag);
        bool ok = each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t) {
            if (f == 2 && !sp) o.u32(prev_flag, (uint32_t)v);
        });
        put_changed(o, r + MDU_BIN, r + MDU_BIN_NUM, bp, MBI_SIZE, pb, n, 4);
        return ok;
    }, out);
}

bool ev_room_message(const uint8_t *pb, uint32_t n, const Who &w, Blob *out) {
    // RoomMessageInfo {1 filtered, 2 castType w, 3 repeated u16w dst, 4 srcMember UserInfo, 5 msg}
    return make([&](Out &o) {
        uint32_t r = o.take(MSG_SIZE, 8);
        uint32_t cast = 0, ndst = 0;
        bool ok = each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
            if (f == 1 && !sp) o.u8(r + MSG_FILTERED, v ? 1 : 0);
            else if (f == 2) { cast = wrapped(sp, sn); o.u8(r + MSG_CAST, (uint8_t)cast); }
            else if (f == 3) ndst++;
        });
        // dst points at a destination of its own (a broadcast has none): the member id of a unicast, the member ids
        // of a multicast as {u16 *memberId, u32 memberIdNum}, the team id of a team multicast
        if ((cast == 2 || cast == 3 || cast == 4) && ndst) {
            const uint32_t dst = o.take(DST_SIZE, 4);
            if (cast == 3) {
                uint32_t arr = o.take(2 * ndst, 4), i = 0;
                each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
                    if (f == 3 && i < ndst) o.u16(arr + 2 * i++, (uint16_t)wrapped(sp, sn));
                });
                o.ptr(dst + DST_TARGET, arr);
                o.u32(dst + DST_NUM, ndst);
            } else {
                bool done = false;
                each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
                    if (f != 3 || done) return;
                    if (cast == 2) o.u16(dst + DST_TARGET, (uint16_t)wrapped(sp, sn));
                    else o.u8(dst + DST_TARGET, (uint8_t)wrapped(sp, sn));
                    done = true;
                });
            }
            o.ptr(r + MSG_DST, dst);
        }
        each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
            if (f == 4 && sp) {
                uint32_t u = o.take(UI2_SIZE, 4);
                put_user(o, u, sp, sn, w);
                o.ptr(r + MSG_SRC, u);
            } else if (f == 5 && sp && sn) {
                uint32_t d = o.take(sn, 4);
                o.mem(d, sp, sn);
                o.ptr(r + MSG_DATA, d);
                o.u32(r + MSG_LEN, sn);
            }
        });
        return ok;
    }, out);
}

bool ev_owner_update(uint16_t prev, uint16_t now, uint8_t cause, Blob *out) {
    return make([&](Out &o) {
        uint32_t r = o.take(OUI_SIZE, 8);
        o.u16(r + OUI_PREV, prev);
        o.u16(r + OUI_NEW, now);
        o.u8(r + OUI_CAUSE, cause);
        return true;
    }, out);
}

bool room_facts(const uint8_t *pb, uint32_t n, const char *me, RoomFacts *f) {
    f->room = 0;
    f->me = f->owner = 0;
    bool ok = each(pb, n, [&](uint32_t fl, uint64_t v, const uint8_t *sp, uint32_t sn) {
        if (fl == 4 && !sp) f->room = v;
        else if (fl == 8) f->owner = (uint16_t)wrapped(sp, sn);
        else if (fl == 7 && sp) {
            uint16_t id;
            char npid[17];
            member_ident(sp, sn, &id, npid);
            if (me && !rt::str_cmp(npid, me)) f->me = id;
        }
    });
    return ok && f->room;
}

bool reply_pb(const uint8_t *b, uint32_t n, const uint8_t **pb, uint32_t *pn) {
    if (n < 4) return false;
    uint32_t l = rt::get_le32(b);
    if (l > n - 4) return false;
    *pb = b + 4;
    *pn = l;
    return true;
}

bool notify_split(uint16_t type, const uint8_t *b, uint32_t n, uint64_t *room, uint16_t *src, const uint8_t **pb,
                  uint32_t *pn) {
    *room = 0;
    *src = 0;
    *pb = nullptr;
    *pn = 0;
    if (type == rpcn::N_USER_JOINED_ROOM) {   // u32 len + {1 room_id, 2 update_info, 3 signaling}
        const uint8_t *q;
        uint32_t qn;
        if (!reply_pb(b, n, &q, &qn)) return false;
        bool ok = each(q, qn, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
            if (f == 1 && !sp) *room = v;
            else if (f == 2 && sp) { *pb = sp; *pn = sn; }
        });
        return ok && *room && *pb;
    }
    if (n < 8) return false;
    *room = rt::get_le64(b);   // u64 room + (9: u16 source member) + u32 len + message
    uint32_t at = 8;
    if (type == rpcn::N_ROOM_MESSAGE) {
        if (n < 10) return false;
        *src = rt::get_le16(b + 8);
        at = 10;
    }
    return reply_pb(b + at, n - at, pb, pn);
}

int32_t server_error(uint16_t cmd, uint8_t e) {
    switch (e) {
    case 0: return 0;
    case 14: return (int32_t)SRV_NO_SUCH_ROOM;
    case 15: return (int32_t)SRV_ALREADY_JOINED;
    case 16: return (int32_t)SRV_ROOM_FULL;
    case 17: return (int32_t)SRV_PASSWORD_MISMATCH;
    case 18: return (int32_t)SRV_NO_PASSWORD;
    case 19: return (int32_t)SRV_NO_JOIN_GROUP_LABEL;
    case 20: return (int32_t)SRV_GROUP_FULL;
    case 21: return (int32_t)SRV_NO_SUCH_GROUP;
    case 22: return (int32_t)SRV_MAX_OVER_SLOT_GROUP;
    case 23: return (int32_t)SRV_FORBIDDEN;
    case 26: return (int32_t)(cmd == rpcn::C_LEAVE_ROOM ? SRV_NO_SUCH_ROOM : SRV_NO_SUCH_USER);
    default: return (int32_t)SRV_SERVICE_UNAVAILABLE;
    }
}

// ============================================================================================ state
namespace {

constexpr uint32_t MAX_CTX = 2, MAX_REQ = 32, MAX_DATA = 32, MAX_CB = 64, MAX_ROOMS = 4, MAX_SERVERS = 16;
constexpr uint64_t DEFAULT_TIMEOUT_US = 20000000, OWNER_CHECK_US = 15000000;

struct Ctx {
    bool used, starting, started;
    char com[13];                 // "NPWR00462_00"
    uint32_t option;              // CreateContext option (OPT_*)
    uint32_t ctx_cb, ctx_arg, room_cb, room_arg, msg_cb, msg_arg;
    uint32_t def_cb, def_arg, def_timeout;
    uint64_t start_deadline;
    uint32_t start_req;           // the GetServerList request while starting (0: not sent yet)
    uint16_t servers[MAX_SERVERS];
    uint32_t nservers;
};
enum Kind : uint8_t { K_GAME = 0, K_START = 1, K_OWNER = 2 };
struct Req {
    uint32_t id;                  // 0 = free; also the RPCN cookie
    uint16_t ctx, event, cmd;
    uint8_t kind;
    uint32_t cb, arg;
    uint64_t deadline;
    uint64_t room;
};
struct Data {
    uint32_t key;                 // 0 = free
    uint16_t ctx;
    Blob blob;
};
enum CbKind : uint8_t { CB_NONE = 0, CB_CTX, CB_REQ, CB_ROOM, CB_MSG };
struct Cb {
    uint8_t kind, cause;
    uint16_t ctx, event, src;
    uint32_t opd, arg, req, key, size;
    int32_t error;
    uint64_t room;
};
struct Room {
    uint64_t id;                  // 0 = free
    uint16_t ctx, me, owner;
};

rt::Lock g_lock;
bool g_inited;
Ctx g_ctx[MAX_CTX];
Req g_req[MAX_REQ];
Data g_data[MAX_DATA];
Cb g_cb[MAX_CB];
uint32_t g_cbh, g_cbt;
Room g_rooms[MAX_ROOMS];
uint32_t g_next_req, g_next_key;
char g_last_com[13];              // for leaving a room whose context is gone (a late reply)
bool (*g_send)(uint16_t, uint8_t *, uint32_t, uint32_t);
int (*g_state)();

bool send(uint16_t cmd, uint8_t *body, uint32_t len, uint32_t cookie) {
    if (!body) return false;
    if (g_send) return g_send(cmd, body, len, cookie);
    return rpcn::request(cmd, body, len, cookie);
}
bool online() { return (g_state ? g_state() : rpcn::state()) == rpcn::ONLINE; }

// ---- everything below with g_lock held unless noted
Ctx *ctx_get(uint32_t id) {
    id &= 0xffff;
    return id >= 1 && id <= MAX_CTX && g_ctx[id - 1].used ? &g_ctx[id - 1] : nullptr;
}
Req *req_new(uint16_t ctx, uint8_t kind, uint16_t cmd, uint64_t timeout_us) {
    for (uint32_t i = 0; i < MAX_REQ; i++)
        if (!g_req[i].id) {
            Req &r = g_req[i];
            rt::mem_set(&r, 0, sizeof r);
            do { r.id = ++g_next_req; } while (!r.id);
            r.ctx = ctx;
            r.kind = kind;
            r.cmd = cmd;
            r.deadline = rt::now_us() + (timeout_us ? timeout_us : DEFAULT_TIMEOUT_US);
            return &r;
        }
    return nullptr;
}
bool req_take(uint32_t id, Req *out) {
    if (!id) return false;
    for (uint32_t i = 0; i < MAX_REQ; i++)
        if (g_req[i].id == id) {
            *out = g_req[i];
            g_req[i].id = 0;
            return true;
        }
    return false;
}
void push(const Cb &c) {
    if (g_cbh - g_cbt >= MAX_CB) {
        rt::log("m2: callback queue full: event 0x%x dropped", g_cb[g_cbt % MAX_CB].event);
        g_cbt++;
    }
    g_cb[g_cbh % MAX_CB] = c;
    g_cbh++;
}
// Keeps event data for GetEventData; returns its key (0 when there is none). The oldest entry makes room.
uint32_t store(uint16_t ctx, Blob *b) {
    if (!b->data) return 0;
    Data *slot = nullptr;
    for (uint32_t i = 0; i < MAX_DATA && !slot; i++)
        if (!g_data[i].key) slot = &g_data[i];
    if (!slot) {   // keys only grow: the smallest is the oldest
        slot = &g_data[0];
        for (uint32_t i = 1; i < MAX_DATA; i++)
            if (g_data[i].key < slot->key) slot = &g_data[i];
        rt::log("m2: event data store full: key %u dropped", slot->key);
        blob_free(&slot->blob);
    }
    do { slot->key = ++g_next_key; } while (!slot->key);
    slot->ctx = ctx;
    slot->blob = *b;
    b->data = nullptr;
    return slot->key;
}
Room *room_find(uint64_t id) {
    if (!id) return nullptr;
    for (uint32_t i = 0; i < MAX_ROOMS; i++)
        if (g_rooms[i].id == id) return &g_rooms[i];
    return nullptr;
}
void room_add(uint16_t ctx, const RoomFacts &f) {
    Room *r = room_find(f.room);
    for (uint32_t i = 0; i < MAX_ROOMS && !r; i++)
        if (!g_rooms[i].id) r = &g_rooms[i];
    if (!r) { rt::log("m2: too many rooms: room %llu not tracked", (unsigned long long)f.room); return; }
    r->id = f.room;
    r->ctx = ctx;
    r->me = f.me;
    r->owner = f.owner;
}
void room_drop(uint64_t id) {
    if (Room *r = room_find(id)) r->id = 0;
}
// Queues a request's callback with its event data (taken over).
void complete(const Req &r, int32_t error, Blob *b) {
    Cb c{};
    c.kind = CB_REQ;
    c.ctx = r.ctx;
    c.event = r.event;
    c.opd = r.cb;
    c.arg = r.arg;
    c.req = r.id;
    c.error = error;
    if (b && b->data && !error && r.cb) {
        c.size = b->size;
        c.key = store(r.ctx, b);
    }
    if (b) blob_free(b);
    if (r.cb) push(c);
}
void ctx_event(uint16_t ctx, uint16_t event, uint8_t cause, int32_t error) {
    Cb c{};
    c.kind = CB_CTX;
    c.ctx = ctx;
    c.event = event;
    c.cause = cause;
    c.error = error;
    push(c);
}
void room_event(uint8_t kind, uint16_t ctx, uint64_t room, uint16_t event, uint16_t src, Blob *b) {
    Cb c{};
    c.kind = kind;
    c.ctx = ctx;
    c.room = room;
    c.event = event;
    c.src = src;
    c.size = b->size;
    c.key = store(ctx, b);
    push(c);
}
// Forgets a context's requests, data and queued callbacks (DestroyContext / Term2); collects its rooms to leave.
uint32_t ctx_forget(uint16_t id, uint64_t *rooms, uint32_t cap) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < MAX_REQ; i++)
        if (g_req[i].id && g_req[i].ctx == id) g_req[i].id = 0;
    for (uint32_t i = 0; i < MAX_DATA; i++)
        if (g_data[i].key && g_data[i].ctx == id) { blob_free(&g_data[i].blob); g_data[i].key = 0; }
    for (uint32_t i = g_cbt; i != g_cbh; i++)
        if (g_cb[i % MAX_CB].ctx == id) g_cb[i % MAX_CB].kind = CB_NONE;
    for (uint32_t i = 0; i < MAX_ROOMS; i++)
        if (g_rooms[i].id && g_rooms[i].ctx == id) {
            if (n < cap) rooms[n++] = g_rooms[i].id;
            g_rooms[i].id = 0;
        }
    return n;
}

// ---- without the lock
void leave_quietly(const char com[13], uint64_t room) {   // no callback (context stopped / a late reply)
    uint32_t len = 0;
    if (send(rpcn::C_LEAVE_ROOM, body_leave_room(com, room, 0, &len), len, 0))
        rt::log("m2: leaving room %llu", (unsigned long long)room);
}
Who who(uint32_t option) {
    Who w;
    w.me = np::cfg().user;
    w.option = option;
    return w;
}

}  // namespace

void set_transport(bool (*s)(uint16_t, uint8_t *, uint32_t, uint32_t), int (*st)()) {
    g_send = s;
    g_state = st;
}

}  // namespace m2

// ============================================================================================ RPCN thread
namespace np {

using namespace m2;

void m2_on_reply(uint16_t cmd, uint32_t cookie, const uint8_t *b, uint32_t n) {
    Req r;
    uint32_t option = 0;
    bool found;
    {
        rt::Guard l(g_lock);
        found = req_take(cookie, &r);
        if (found) {
            Ctx *c = ctx_get(r.ctx);
            if (c) option = c->option;
        }
    }
    const uint8_t err = b && n ? b[0] : 0xff;
    const uint8_t *body = b && n ? b + 1 : nullptr;
    const uint32_t len = b && n ? n - 1 : 0;
    const uint8_t *pb = nullptr;
    uint32_t pn = 0;
    if (!found) {
        // a reply after the time-out / after the context went away: do not stay in a room nobody knows about
        if ((cmd == rpcn::C_CREATE_ROOM || cmd == rpcn::C_JOIN_ROOM) && b && !err && reply_pb(body, len, &pb, &pn)) {
            const uint8_t *rd = nullptr;
            uint32_t rn = 0;
            rpcn::PbIn in;
            in.init(pb, pn);
            uint32_t f, sn;
            uint64_t v;
            const uint8_t *sp;
            while (in.next(&f, &v, &sp, &sn)) if (f == 1 && sp) { rd = sp; rn = sn; }
            RoomFacts rf;
            char com[13];
            { rt::Guard l(g_lock); rt::str_copy(com, sizeof com, g_last_com); }
            if (rd && room_facts(rd, rn, nullptr, &rf) && com[0]) leave_quietly(com, rf.room);
        }
        return;
    }
    if (r.kind == K_START) {
        // GetServerList: u8 err + u16 count + count x u16
        rt::Guard l(g_lock);
        Ctx *c = ctx_get(r.ctx);
        if (!c || !c->starting || c->start_req != r.id) return;
        c->start_req = 0;
        if (!b) return;   // the session ended: asked again once it is back (or the start times out)
        if (err) {
            c->starting = false;
            ctx_event(r.ctx, CTX_EV_START, CAUSE_CONTEXT_ERROR, server_error(cmd, err));
            return;
        }
        uint32_t count = len >= 2 ? rt::get_le16(body) : 0;
        c->nservers = 0;
        for (uint32_t i = 0; i < count && 2 + 2 * i + 2 <= len && c->nservers < MAX_SERVERS; i++)
            c->servers[c->nservers++] = rt::get_le16(body + 2 + 2 * i);
        c->starting = false;
        c->started = true;
        rt::log("m2: context %u started (%u server(s))", r.ctx, c->nservers);
        ctx_event(r.ctx, CTX_EV_START, CAUSE_CONTEXT_ACTION, 0);
        return;
    }
    if (r.kind == K_OWNER) {
        // GetRoomDataInternal after the owner left: RPCN moved the ownership silently
        RoomFacts rf;
        if (!b || err || !reply_pb(body, len, &pb, &pn) || !room_facts(pb, pn, nullptr, &rf)) return;
        Blob ob{};
        uint16_t prev = 0, ctx = 0;
        {
            rt::Guard l(g_lock);
            Room *rm = room_find(r.room);
            if (!rm || !rf.owner || rm->owner == rf.owner) return;
            prev = rm->owner;
            rm->owner = rf.owner;
            ctx = rm->ctx;
        }
        if (!ev_owner_update(prev, rf.owner, CAUSE_LEAVE_ACTION, &ob)) return;
        rt::log("m2: room %llu owner %u -> %u", (unsigned long long)r.room, prev, rf.owner);
        rt::Guard l(g_lock);
        room_event(CB_ROOM, ctx, r.room, ROOM_EV_ROOM_OWNER_CHANGED, 0, &ob);
        blob_free(&ob);
        return;
    }
    // a game request
    int32_t error = !b ? (int32_t)ERR_TIMEDOUT : server_error(cmd, err);
    Blob ev{};
    RoomFacts rf{};
    bool have_room = false;
    if (!error) {
        Who w = who(option);
        bool ok = true;
        switch (cmd) {
        case rpcn::C_GET_WORLD_LIST: ok = ev_world_list(body, len, &ev); break;
        case rpcn::C_CREATE_ROOM:
        case rpcn::C_JOIN_ROOM:
            ok = reply_pb(body, len, &pb, &pn) && ev_join_room(pb, pn, w, &ev, &rf);
            have_room = ok && rf.room;
            break;
        case rpcn::C_LEAVE_ROOM: ok = ev_leave_room(len >= 8 ? rt::get_le64(body) : r.room, &ev); break;
        case rpcn::C_SEARCH_ROOM: ok = reply_pb(body, len, &pb, &pn) && ev_search_room(pb, pn, w, &ev); break;
        case rpcn::C_PING_ROOM_OWNER: ok = reply_pb(body, len, &pb, &pn) && ev_ping_info(pb, pn, &ev); break;
        case rpcn::C_GET_ROOM_MEMBER_DATA_EXTERNAL_LIST:
            ok = reply_pb(body, len, &pb, &pn) && ev_member_ext_list(pb, pn, w, &ev);
            break;
        default: break;   // Set* requests: no data
        }
        if (!ok) {
            rt::log("m2: reply to command %u not understood", cmd);
            error = (int32_t)SRV_SERVICE_UNAVAILABLE;
            blob_free(&ev);
        }
    } else {
        rt::log("m2: request 0x%x (command %u) failed: 0x%08x", r.event, cmd, (uint32_t)error);
    }
    rt::Guard l(g_lock);
    if (have_room) {
        room_add(r.ctx, rf);
        rt::log("m2: in room %llu as member %u (owner %u)", (unsigned long long)rf.room, rf.me, rf.owner);
    }
    if (cmd == rpcn::C_LEAVE_ROOM) room_drop(r.room);
    complete(r, error, &ev);
}

void m2_on_notify(uint16_t type, const uint8_t *b, uint32_t n) {
    uint64_t room;
    uint16_t src;
    const uint8_t *pb;
    uint32_t pn;
    if (!notify_split(type, b, n, &room, &src, &pb, &pn)) {
        rt::log("m2: notification %u not understood", type);
        return;
    }
    uint16_t ctx, owner;
    uint32_t option;
    char com[13];
    {
        rt::Guard l(g_lock);
        Room *rm = room_find(room);
        Ctx *c = rm ? ctx_get(rm->ctx) : nullptr;
        if (!rm || !c) return;   // a room we have left
        ctx = rm->ctx;
        owner = rm->owner;
        option = c->option;
        rt::str_copy(com, sizeof com, c->com);
    }
    Who w = who(option);
    Blob ev{};
    uint16_t event = 0, member = 0;
    uint8_t kind = CB_ROOM;
    RoomFacts rf{};
    bool ok = false, check_owner = false;
    switch (type) {
    case rpcn::N_USER_JOINED_ROOM:
        ok = ev_member_update(pb, pn, w, &ev, &member);
        event = ROOM_EV_MEMBER_JOINED;
        break;
    case rpcn::N_USER_LEFT_ROOM:
        ok = ev_member_update(pb, pn, w, &ev, &member);
        event = ROOM_EV_MEMBER_LEFT;
        check_owner = ok && member && member == owner;
        break;
    case rpcn::N_ROOM_DESTROYED:
        ok = ev_room_update(pb, pn, &ev);
        event = ROOM_EV_ROOM_DESTROYED;
        break;
    case rpcn::N_UPDATED_ROOM_DATA_INTERNAL:
        ok = ev_room_data_internal_update(pb, pn, w, &ev, &rf);
        event = ROOM_EV_UPDATED_ROOM_DATA_INTERNAL;
        break;
    case rpcn::N_UPDATED_ROOM_MEMBER_DATA_INTERNAL:
        ok = ev_member_data_internal_update(pb, pn, w, &ev);
        event = ROOM_EV_UPDATED_ROOM_MEMBER_DATA_INTERNAL;
        break;
    case rpcn::N_ROOM_MESSAGE:
        ok = ev_room_message(pb, pn, w, &ev);
        event = ROOM_MSG_EV_MESSAGE;
        kind = CB_MSG;
        break;
    default: break;
    }
    if (!ok) {
        rt::log("m2: notification %u for room %llu not understood", type, (unsigned long long)room);
        blob_free(&ev);
        return;
    }
    Blob oe{};
    uint16_t prev_owner = 0;
    uint32_t check_id = 0;
    {
        rt::Guard l(g_lock);
        room_event(kind, ctx, room, event, src, &ev);
        blob_free(&ev);
        if (type == rpcn::N_ROOM_DESTROYED) room_drop(room);
        Room *rm = room_find(room);
        if (rm && type == rpcn::N_UPDATED_ROOM_DATA_INTERNAL && rf.owner && rf.owner != rm->owner) {
            prev_owner = rm->owner;
            rm->owner = rf.owner;
        }
        if (check_owner && rm) {
            Req *q = req_new(ctx, K_OWNER, rpcn::C_GET_ROOM_DATA_INTERNAL, OWNER_CHECK_US);
            if (q) { q->room = room; check_id = q->id; }
        }
    }
    if (prev_owner && ev_owner_update(prev_owner, rf.owner, CAUSE_LEAVE_ACTION, &oe)) {
        rt::Guard l(g_lock);
        room_event(CB_ROOM, ctx, room, ROOM_EV_ROOM_OWNER_CHANGED, 0, &oe);
        blob_free(&oe);
    }
    if (check_id) {
        uint32_t len = 0;
        if (!send(rpcn::C_GET_ROOM_DATA_INTERNAL, body_get_room_data_internal(com, room, &len), len, check_id)) {
            rt::Guard l(g_lock);
            Req dummy;
            req_take(check_id, &dummy);
        }
    }
}

}  // namespace np

// ============================================================================================ frame
namespace m2 {
namespace {

void frame() {
    if (!g_inited) return;
    const uint64_t now = rt::now_us();
    const bool on = online();
    // 1. contexts: start (server list once the session is up), time-outs, a lost session
    struct Ask { uint32_t id; char com[13]; } ask[MAX_CTX];
    uint32_t nask = 0;
    {
        rt::Guard l(g_lock);
        for (uint32_t i = 0; i < MAX_CTX; i++) {
            Ctx &c = g_ctx[i];
            uint16_t id = (uint16_t)(i + 1);
            if (!c.used) continue;
            if (c.starting && now > c.start_deadline) {
                c.starting = false;
                if (c.start_req) { Req d; req_take(c.start_req, &d); c.start_req = 0; }
                rt::log("m2: context %u: no RPCN session in time", id);
                ctx_event(id, CTX_EV_START, CAUSE_CONTEXT_ERROR, (int32_t)ERR_TIMEDOUT);
            } else if (c.starting && on && !c.start_req) {
                Req *q = req_new(id, K_START, rpcn::C_GET_SERVER_LIST, c.start_deadline - now);
                if (q) {
                    c.start_req = q->id;
                    ask[nask].id = q->id;
                    rt::str_copy(ask[nask].com, 13, c.com);
                    nask++;
                }
            } else if (c.started && !on) {
                c.started = false;
                rt::log("m2: context %u: the RPCN session ended", id);
                for (uint32_t k = 0; k < MAX_ROOMS; k++)
                    if (g_rooms[k].id && g_rooms[k].ctx == id) g_rooms[k].id = 0;   // RPCN left them for us
                ctx_event(id, CTX_EV_START_OVER, CAUSE_CONTEXT_ERROR, (int32_t)ERR_KEEPALIVE_TIMEOUT);
            }
        }
        // 2. request time-outs
        for (uint32_t i = 0; i < MAX_REQ; i++) {
            Req &q = g_req[i];
            if (!q.id || now <= q.deadline) continue;
            Req r = q;
            q.id = 0;
            if (r.kind == K_START) {
                if (Ctx *c = ctx_get(r.ctx)) if (c->start_req == r.id) c->start_req = 0;
            } else if (r.kind == K_GAME) {   // (a late Create/JoinRoom success is left again in m2_on_reply)
                rt::log("m2: request 0x%x timed out", r.event);
                complete(r, (int32_t)ERR_TIMEDOUT, nullptr);
            }
        }
    }
    for (uint32_t i = 0; i < nask; i++) {
        uint32_t len = 0;
        if (!send(rpcn::C_GET_SERVER_LIST, body_raw(ask[i].com, 0, 0, &len), len, ask[i].id)) {
            rt::Guard l(g_lock);
            Req r;
            if (req_take(ask[i].id, &r))
                if (Ctx *c = ctx_get(r.ctx)) if (c->start_req == r.id) c->start_req = 0;
        }
    }
    // 3. callbacks, without the lock (the game calls GetEventData from them)
    for (;;) {
        Cb c;
        uint32_t opd = 0, arg = 0;
        {
            rt::Guard l(g_lock);
            if (g_cbt == g_cbh) break;
            c = g_cb[g_cbt % MAX_CB];
            g_cbt++;
            Ctx *x = c.kind != CB_NONE ? ctx_get(c.ctx) : nullptr;
            if (!x) continue;
            switch (c.kind) {
            case CB_CTX: opd = x->ctx_cb; arg = x->ctx_arg; break;
            case CB_REQ: opd = c.opd; arg = c.arg; break;
            case CB_ROOM: opd = x->room_cb; arg = x->room_arg; break;
            case CB_MSG: opd = x->msg_cb; arg = x->msg_arg; break;
            default: break;
            }
            if (!opd && c.key) {   // nobody to fetch it
                for (uint32_t i = 0; i < MAX_DATA; i++)
                    if (g_data[i].key == c.key) { blob_free(&g_data[i].blob); g_data[i].key = 0; }
            }
        }
        if (!opd) continue;
        switch (c.kind) {
        case CB_CTX:   // (ctxId, event, eventCause, errorCode, arg)
            rt::call(opd, c.ctx, c.event, c.cause, np::sx(c.error), arg);
            break;
        case CB_REQ:   // (ctxId, reqId, event, eventKey, errorCode, dataSize, arg)
            rt::call(opd, c.ctx, c.req, c.event, c.key, np::sx(c.error), c.size, arg);
            break;
        case CB_ROOM:  // (ctxId, roomId, event, eventKey, errorCode, dataSize, arg)
            rt::call(opd, c.ctx, c.room, c.event, c.key, np::sx(c.error), c.size, arg);
            break;
        case CB_MSG:   // (ctxId, roomId, srcMemberId, event, eventKey, errorCode, dataSize, arg)
            rt::call(opd, c.ctx, c.room, c.src, c.event, c.key, np::sx(c.error), c.size, arg);
            break;
        default: break;
        }
    }
}

// ---- request plumbing (game threads)
// Registers a game request (context started, a free slot): its id is written to *id_ptr. 0 or an SDK error.
int32_t add_request(uint32_t ctx, uint32_t opt, uint32_t id_ptr, uint16_t event, uint16_t cmd, uint64_t room, Req *out) {
    rt::Guard l(g_lock);
    Ctx *c = ctx_get(ctx);
    if (!c) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    if (!c->started) return (int32_t)ERR_CONTEXT_NOT_STARTED;
    uint32_t cb = c->def_cb, arg = c->def_arg, timeout = c->def_timeout;
    if (opt) {
        cb = g32(opt + OPT_CB);
        arg = g32(opt + OPT_ARG);
        timeout = g32(opt + OPT_TIMEOUT) ? g32(opt + OPT_TIMEOUT) : c->def_timeout;
    }
    Req *r = req_new((uint16_t)(ctx & 0xffff), K_GAME, cmd, timeout);
    if (!r) return (int32_t)ERR_REQUEST_QUEUE_FULL;
    r->event = event;
    r->cb = cb;
    r->arg = arg;
    r->room = room;
    if (id_ptr) rt::put_be32((uint8_t *)rt::ptr(id_ptr), r->id);
    *out = *r;
    return 0;
}
// Answers a registered request at once (local requests; refused ones). Data taken over.
void answer(const Req &r, int32_t error, Blob *b) {
    rt::Guard l(g_lock);
    Req mine;
    if (!req_take(r.id, &mine)) { if (b) blob_free(b); return; }
    complete(mine, error, b);
}
bool com_of(uint32_t ctx, char com[13], bool *started) {
    rt::Guard l(g_lock);
    Ctx *c = ctx_get(ctx);
    if (!c) return false;
    rt::str_copy(com, 13, c->com);
    *started = c->started;
    return true;
}
bool room_known(uint64_t room) {
    rt::Guard l(g_lock);
    return room_find(room) != nullptr;
}

typedef uint8_t *(*Builder)(const char com[12], uint32_t req, uint32_t *len, int32_t *err);

// The request functions that go to RPCN: argument checks (synchronous errors), then the request; its callback
// fires from the frame hook. room_check: the request names a room (u64 at +0) that must be one of ours, else the
// callback reports ERR_ROOM_NOT_FOUND without asking RPCN.
int32_t rpcn_request(uint32_t ctx, uint32_t req, uint32_t opt, uint32_t id_ptr, uint16_t event, uint16_t cmd, Builder build,
                     bool room_check) {
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    if (!req) return (int32_t)ERR_INVALID_ARGUMENT;
    char com[13];
    bool started;
    if (!com_of(ctx, com, &started)) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    if (!started) return (int32_t)ERR_CONTEXT_NOT_STARTED;
    uint32_t len = 0;
    int32_t err = 0;
    uint8_t *body = build(com, req, &len, &err);
    if (!body) return err ? err : (int32_t)ERR_OUT_OF_MEMORY;
    uint64_t room = room_check ? g64(req) : 0;
    Req r;
    int32_t e = add_request(ctx, opt, id_ptr, event, cmd, room, &r);
    if (e) { rt::release(body); return e; }
    if (room_check && !room_known(room)) {
        rt::release(body);
        answer(r, (int32_t)ERR_ROOM_NOT_FOUND, nullptr);
        return 0;
    }
    if (!send(cmd, body, len, r.id)) answer(r, (int32_t)ERR_TIMEDOUT, nullptr);   // the session is going down
    return 0;
}

// Builders for the shape-B and leave bodies (same signature as the others)
uint8_t *build_world_list(const char com[12], uint32_t req, uint32_t *len, int32_t *) {
    return body_raw(com, g16(req + SERVER_REQ_ID), 2, len);
}
uint8_t *build_room_u64(const char com[12], uint32_t req, uint32_t *len, int32_t *) {
    return body_raw(com, g64(req + ROOM_REQ_ROOM_ID), 8, len);
}
uint8_t *build_leave(const char com[12], uint32_t req, uint32_t *len, int32_t *) {
    return body_leave_room(com, g64(req + LR_ROOM_ID), req + LR_OPT, len);
}

bool server_known(uint32_t ctx, uint16_t server) {
    rt::Guard l(g_lock);
    Ctx *c = ctx_get(ctx);
    if (!c) return false;
    for (uint32_t i = 0; i < c->nservers; i++)
        if (c->servers[i] == server) return true;
    return false;
}

// Local requests (GetServerInfo, Create/DeleteServerContext, GrantRoomOwner, KickoutRoomMember)
int32_t local_request(uint32_t ctx, uint32_t req, uint32_t opt, uint32_t id_ptr, uint16_t event) {
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    if (!req) return (int32_t)ERR_INVALID_ARGUMENT;
    Req r;
    int32_t e = add_request(ctx, opt, id_ptr, event, 0, 0, &r);
    if (e) return e;
    Blob b{};
    int32_t error = 0;
    switch (event) {
    case REQ_GET_SERVER_INFO: {
        uint16_t server = g16(req + SERVER_REQ_ID);
        if (!server_known(ctx, server)) error = (int32_t)ERR_SERVER_NOT_FOUND;
        else if (!ev_server_info(server, SERVER_STATUS_AVAILABLE, &b)) error = (int32_t)ERR_OUT_OF_MEMORY;
        break;
    }
    case REQ_CREATE_SERVER_CONTEXT:
        if (!server_known(ctx, g16(req + SERVER_REQ_ID))) error = (int32_t)ERR_SERVER_NOT_FOUND;
        break;
    case REQ_GRANT_ROOM_OWNER:
    case REQ_KICKOUT_ROOM_MEMBER:
        // no RPCN command: the request succeeds here (RPCN-MATCHING2.md 2.19); the server keeps its owner / member
        if (!room_known(g64(req + ROOM_REQ_ROOM_ID))) error = (int32_t)ERR_ROOM_NOT_FOUND;
        else rt::log("m2: %s member %u of room %llu: answered locally (RPCN has no such command)",
                     event == REQ_GRANT_ROOM_OWNER ? "grant owner to" : "kick", g16(req + ROOM_REQ_MEMBER),
                     (unsigned long long)g64(req + ROOM_REQ_ROOM_ID));
        break;
    default: break;
    }
    answer(r, error, &b);
    return 0;
}

}  // namespace
}  // namespace m2

namespace np {
void m2_init() { rt::on_frame(m2::frame); }
}  // namespace np

// ============================================================================================ hooks
using namespace m2;
using np::active;

// sceNpMatching2Init2(u32 stackSize, s32 priority, SceNpMatching2UtilityInitParam *param)
extern "C" int32_t m2_init2(uint32_t stack, uint32_t prio, uint32_t param) {
    if (!active()) return rt::orig(0xf4babd3f, stack, prio, param);
    rt::Guard l(g_lock);
    if (g_inited) return (int32_t)ERR_ALREADY_INITIALIZED;
    g_inited = true;
    rt::log("m2: Matching2 over RPCN");
    return 0;
}
UCMR_HOOK(0xf4babd3f, m2_init2)

namespace {
void destroy_ctx(uint16_t id) {   // g_lock not held
    uint64_t rooms[MAX_ROOMS];
    uint32_t n;
    char com[13];
    {
        rt::Guard l(g_lock);
        Ctx *c = ctx_get(id);
        if (!c) return;
        rt::str_copy(com, sizeof com, c->com);
        n = ctx_forget(id, rooms, MAX_ROOMS);
        c->used = false;
    }
    for (uint32_t i = 0; i < n; i++) leave_quietly(com, rooms[i]);
}
}  // namespace

extern "C" int32_t m2_term2() {
    if (!active()) return rt::orig(0x23009d07);
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    for (uint32_t i = 1; i <= MAX_CTX; i++) destroy_ctx((uint16_t)i);
    rt::Guard l(g_lock);
    g_inited = false;
    return 0;
}
UCMR_HOOK(0x23009d07, m2_term2)

// sceNpMatching2CreateContext(const SceNpId *npId, const SceNpCommunicationId *commId,
//                             const SceNpCommunicationPassphrase *passPhrase, SceNpMatching2ContextId *ctxId, s32 option)
extern "C" int32_t m2_create_context(uint32_t npid, uint32_t com_id, uint32_t pass, uint32_t ctx_ptr, uint32_t option) {
    if (!active()) return rt::orig(0x9cbce3f2, npid, com_id, pass, ctx_ptr, option);
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    char com[13];
    if (!npid || !com_id || !ctx_ptr || !com_id_text(G(com_id), com)) return (int32_t)ERR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    for (uint32_t i = 0; i < MAX_CTX; i++)
        if (!g_ctx[i].used) {
            Ctx &c = g_ctx[i];
            rt::mem_set(&c, 0, sizeof c);
            c.used = true;
            rt::str_copy(c.com, sizeof c.com, com);
            rt::str_copy(g_last_com, sizeof g_last_com, com);
            c.option = option;
            rt::put_be16((uint8_t *)rt::ptr(ctx_ptr), (uint16_t)(i + 1));
            rt::log("m2: context %u for %s (option %u)", i + 1, com, option);
            return 0;
        }
    return (int32_t)ERR_CONTEXT_MAX;
}
UCMR_HOOK(0x9cbce3f2, m2_create_context)

extern "C" int32_t m2_destroy_context(uint32_t ctx) {
    if (!active()) return rt::orig(0x01379fd7, ctx);
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    {
        rt::Guard l(g_lock);
        if (!ctx_get(ctx)) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    }
    destroy_ctx((uint16_t)(ctx & 0xffff));
    return 0;
}
UCMR_HOOK(0x01379fd7, m2_destroy_context)

// sceNpMatching2ContextStartAsync(ctxId, u32 timeout in microseconds)
extern "C" int32_t m2_context_start_async(uint32_t ctx, uint32_t timeout) {
    if (!active()) return rt::orig(0x6ba4c668, ctx, timeout);
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    rt::Guard l(g_lock);
    Ctx *c = ctx_get(ctx);
    if (!c) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    if (c->started || c->starting) return (int32_t)ERR_CONTEXT_ALREADY_STARTED;
    c->starting = true;
    c->start_req = 0;
    c->start_deadline = rt::now_us() + (timeout ? timeout : DEFAULT_TIMEOUT_US);
    return 0;
}
UCMR_HOOK(0x6ba4c668, m2_context_start_async)

extern "C" int32_t m2_context_stop(uint32_t ctx) {
    if (!active()) return rt::orig(0xf43c647a, ctx);
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    uint64_t rooms[MAX_ROOMS];
    uint32_t n = 0;
    char com[13];
    {
        rt::Guard l(g_lock);
        Ctx *c = ctx_get(ctx);
        if (!c) return (int32_t)ERR_CONTEXT_NOT_FOUND;
        if (!c->started && !c->starting) return (int32_t)ERR_CONTEXT_NOT_STARTED;
        uint16_t id = (uint16_t)(ctx & 0xffff);
        rt::str_copy(com, sizeof com, c->com);
        for (uint32_t i = 0; i < MAX_ROOMS; i++)
            if (g_rooms[i].id && g_rooms[i].ctx == id) { rooms[n++] = g_rooms[i].id; g_rooms[i].id = 0; }
        c->started = c->starting = false;
        c->start_req = 0;
        ctx_event(id, CTX_EV_STOP, CAUSE_CONTEXT_ACTION, 0);
    }
    for (uint32_t i = 0; i < n; i++) leave_quietly(com, rooms[i]);
    return 0;
}
UCMR_HOOK(0xf43c647a, m2_context_stop)

extern "C" int32_t m2_abort_context_start(uint32_t ctx) {
    if (!active()) return rt::orig(0x430ce063, ctx);
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    rt::Guard l(g_lock);
    Ctx *c = ctx_get(ctx);
    if (!c) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    if (!c->starting) return (int32_t)ERR_CONTEXT_NOT_STARTED;
    c->starting = false;
    c->start_req = 0;
    ctx_event((uint16_t)(ctx & 0xffff), CTX_EV_START, CAUSE_CONTEXT_ACTION, (int32_t)ERR_ABORTED);
    return 0;
}
UCMR_HOOK(0x430ce063, m2_abort_context_start)

namespace {
int32_t register_cb(uint32_t ctx, uint32_t cb, uint32_t arg, int which) {
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    rt::Guard l(g_lock);
    Ctx *c = ctx_get(ctx);
    if (!c) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    if (which == 0) { c->ctx_cb = cb; c->ctx_arg = arg; }
    else if (which == 1) { c->room_cb = cb; c->room_arg = arg; }
    else { c->msg_cb = cb; c->msg_arg = arg; }
    return 0;
}
}  // namespace

extern "C" int32_t m2_register_context_callback(uint32_t ctx, uint32_t cb, uint32_t arg) {
    if (!active()) return rt::orig(0x748029a2, ctx, cb, arg);
    return register_cb(ctx, cb, arg, 0);
}
UCMR_HOOK(0x748029a2, m2_register_context_callback)

extern "C" int32_t m2_register_room_event_callback(uint32_t ctx, uint32_t cb, uint32_t arg) {
    if (!active()) return rt::orig(0xdcb6b27d, ctx, cb, arg);
    return register_cb(ctx, cb, arg, 1);
}
UCMR_HOOK(0xdcb6b27d, m2_register_room_event_callback)

extern "C" int32_t m2_register_room_message_callback(uint32_t ctx, uint32_t cb, uint32_t arg) {
    if (!active()) return rt::orig(0xfee11e72, ctx, cb, arg);
    return register_cb(ctx, cb, arg, 2);
}
UCMR_HOOK(0xfee11e72, m2_register_room_message_callback)

// sceNpMatching2SetDefaultRequestOptParam(ctxId, const SceNpMatching2RequestOptParam *optParam)
extern "C" int32_t m2_set_default_request_opt_param(uint32_t ctx, uint32_t opt) {
    if (!active()) return rt::orig(0xdb87b088, ctx, opt);
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    if (!opt) return (int32_t)ERR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    Ctx *c = ctx_get(ctx);
    if (!c) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    c->def_cb = g32(opt + OPT_CB);
    c->def_arg = g32(opt + OPT_ARG);
    c->def_timeout = g32(opt + OPT_TIMEOUT);
    return 0;
}
UCMR_HOOK(0xdb87b088, m2_set_default_request_opt_param)

// sceNpMatching2GetServerIdListLocal(ctxId, SceNpMatching2ServerId *serverId, u32 maxServers): the number of ids
extern "C" int32_t m2_get_server_id_list_local(uint32_t ctx, uint32_t ids, uint32_t max) {
    if (!active()) return rt::orig(0x8e5cfe9f, ctx, ids, max);
    if (!g_inited) return (int32_t)ERR_NOT_INITIALIZED;
    rt::Guard l(g_lock);
    Ctx *c = ctx_get(ctx);
    if (!c) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    if (!c->started) return (int32_t)ERR_CONTEXT_NOT_STARTED;
    uint32_t n = 0;
    for (; n < c->nservers && n < max && ids; n++) rt::put_be16((uint8_t *)rt::ptr(ids + 2 * n), c->servers[n]);
    return ids ? (int32_t)n : (int32_t)c->nservers;
}
UCMR_HOOK(0x8e5cfe9f, m2_get_server_id_list_local)

// The request functions: (ctxId, const Request *reqParam, const SceNpMatching2RequestOptParam *optParam,
// SceNpMatching2RequestId *assignedReqId)
#define M2_LOCAL(nid, fn, event)                                                                  \
    extern "C" int32_t fn(uint32_t ctx, uint32_t req, uint32_t opt, uint32_t id) {                \
        if (!active()) return rt::orig(nid, ctx, req, opt, id);                                   \
        return local_request(ctx, req, opt, id, event);                                           \
    }                                                                                             \
    UCMR_HOOK(nid, fn)
#define M2_RPCN(nid, fn, event, cmd, build, room_check)                                           \
    extern "C" int32_t fn(uint32_t ctx, uint32_t req, uint32_t opt, uint32_t id) {                \
        if (!active()) return rt::orig(nid, ctx, req, opt, id);                                   \
        return rpcn_request(ctx, req, opt, id, event, cmd, build, room_check);                    \
    }                                                                                             \
    UCMR_HOOK(nid, fn)

M2_LOCAL(0x3457c0db, m2_get_server_info, REQ_GET_SERVER_INFO)
M2_LOCAL(0x16b3e5a4, m2_create_server_context, REQ_CREATE_SERVER_CONTEXT)
M2_LOCAL(0xc6b63b7e, m2_delete_server_context, REQ_DELETE_SERVER_CONTEXT)
M2_LOCAL(0x9344d41f, m2_grant_room_owner, REQ_GRANT_ROOM_OWNER)
M2_LOCAL(0x66f19527, m2_kickout_room_member, REQ_KICKOUT_ROOM_MEMBER)
// GetWorldInfoList: RPCN closes the session (DbFail) for a server id it does not have, so only listed ids go out
extern "C" int32_t m2_get_world_info_list(uint32_t ctx, uint32_t req, uint32_t opt, uint32_t id) {
    if (!active()) return rt::orig(0x05bf2fbd, ctx, req, opt, id);
    if (g_inited && req && !server_known(ctx, g16(req + SERVER_REQ_ID))) {
        bool started;
        char com[13];
        if (!com_of(ctx, com, &started)) return (int32_t)ERR_CONTEXT_NOT_FOUND;
        if (!started) return (int32_t)ERR_CONTEXT_NOT_STARTED;
        return (int32_t)ERR_SERVER_NOT_FOUND;
    }
    return rpcn_request(ctx, req, opt, id, REQ_GET_WORLD_INFO_LIST, rpcn::C_GET_WORLD_LIST, build_world_list, false);
}
UCMR_HOOK(0x05bf2fbd, m2_get_world_info_list)
M2_RPCN(0xe7a3bc7a, m2_create_join_room, REQ_CREATE_JOIN_ROOM, rpcn::C_CREATE_ROOM, body_create_join_room, false)
M2_RPCN(0x5721e711, m2_join_room, REQ_JOIN_ROOM, rpcn::C_JOIN_ROOM, body_join_room, false)
M2_RPCN(0x1f372697, m2_leave_room, REQ_LEAVE_ROOM, rpcn::C_LEAVE_ROOM, build_leave, true)
M2_RPCN(0x0d22867f, m2_search_room, REQ_SEARCH_ROOM, rpcn::C_SEARCH_ROOM, body_search_room, false)
M2_RPCN(0x215b0d75, m2_set_room_data_external, REQ_SET_ROOM_DATA_EXTERNAL, rpcn::C_SET_ROOM_DATA_EXTERNAL,
        body_set_room_data_external, true)
M2_RPCN(0x817d1090, m2_set_room_data_internal, REQ_SET_ROOM_DATA_INTERNAL, rpcn::C_SET_ROOM_DATA_INTERNAL,
        body_set_room_data_internal, true)
M2_RPCN(0xb851aacf, m2_set_room_member_data_internal, REQ_SET_ROOM_MEMBER_DATA_INTERNAL,
        rpcn::C_SET_ROOM_MEMBER_DATA_INTERNAL, body_set_room_member_data_internal, true)
M2_RPCN(0x8d3f8d49, m2_signaling_get_ping_info, REQ_SIGNALING_GET_PING_INFO, rpcn::C_PING_ROOM_OWNER, build_room_u64,
        false)
M2_RPCN(0x2c5b7fc9, m2_get_room_member_data_external_list, REQ_GET_ROOM_MEMBER_DATA_EXTERNAL_LIST,
        rpcn::C_GET_ROOM_MEMBER_DATA_EXTERNAL_LIST, build_room_u64, false)

// sceNpMatching2GetEventData(ctxId, SceNpMatching2EventKey eventKey, void *buf, u32 bufLen): the bytes copied.
// Pass-through until Init2 (Uncharted 3 imports this one without using our Matching2).
extern "C" int32_t m2_get_event_data(uint32_t ctx, uint32_t key, uint32_t buf, uint32_t buf_len) {
    if (!active() || !g_inited) return rt::orig(0x3c00c9d4, ctx, key, buf, buf_len);
    if (!buf) return (int32_t)ERR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (!ctx_get(ctx)) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    for (uint32_t i = 0; i < MAX_DATA; i++) {
        Data &d = g_data[i];
        if (!key || d.key != key || d.ctx != (ctx & 0xffff)) continue;
        if (buf_len < d.blob.size) return (int32_t)ERR_INSUFFICIENT_BUFFER;
        uint32_t size = d.blob.size;
        blob_place(d.blob, (uint8_t *)rt::ptr(buf), buf);
        blob_free(&d.blob);
        d.key = 0;
        return (int32_t)size;
    }
    return (int32_t)ERR_EVENT_DATA_NOT_FOUND;
}
UCMR_HOOK(0x3c00c9d4, m2_get_event_data)

extern "C" int32_t m2_clear_event_data(uint32_t ctx, uint32_t key) {
    if (!active() || !g_inited) return rt::orig(0xaa6c2c43, ctx, key);
    rt::Guard l(g_lock);
    if (!ctx_get(ctx)) return (int32_t)ERR_CONTEXT_NOT_FOUND;
    for (uint32_t i = 0; i < MAX_DATA; i++)
        if (key && g_data[i].key == key && g_data[i].ctx == (ctx & 0xffff)) {
            blob_free(&g_data[i].blob);
            g_data[i].key = 0;
            return 0;
        }
    return (int32_t)ERR_EVENT_DATA_NOT_FOUND;
}
UCMR_HOOK(0xaa6c2c43, m2_clear_event_data)
