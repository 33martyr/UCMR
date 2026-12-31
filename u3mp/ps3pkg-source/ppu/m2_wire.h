// m2_wire.h - building and reading the proto3 messages of RPCN's room commands: shared by np_matching2.cpp (the games
// that use sceNpMatching2) and tlou_rooms.cpp (The Last of Us, whose own session server we answer).
#pragma once
#include "np_common.h"
#include "np_matching2.h"
#include "rpcn.h"

namespace m2 {

inline uint32_t min32(uint32_t a, uint32_t b) { return a < b ? a : b; }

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

// ============================================================================================ reading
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
inline uint32_t wrapped(const uint8_t *sp, uint32_t sn) { return sp ? rpcn::pb_wrapped(sp, sn) : 0; }

// UserInfo {1 npId, 2 onlineName, 3 avatarUrl}: the NP ID handle
inline void user_npid(const uint8_t *pb, uint32_t n, char out[17]) {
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
inline void member_ident(const uint8_t *pb, uint32_t n, uint16_t *id, char npid[17]) {
    *id = 0;
    npid[0] = 0;
    each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        if (f == 3 && !sp) *id = (uint16_t)v;
        else if (f == 1 && sp) user_npid(sp, sn, npid);
    });
}

// Where the requests go (rpcn::request / rpcn::state, or a test's functions: set_transport).
bool send_request(uint16_t cmd, uint8_t *body, uint32_t len, uint32_t cookie);
bool online();

}  // namespace m2
