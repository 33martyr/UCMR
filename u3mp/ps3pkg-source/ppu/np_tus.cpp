// np_tus.cpp - title user storage (sceNpTus) over RPCN, as far as Uncharted 2 uses it: title and transaction
// contexts, the timeout, and the blocking SetData / GetData of one data slot. RPCS3 keeps the same storage on RPCN
// (TusSetData / TusGetData), so a player's data is the same whether the game runs with RPCS3's own RPCN client or with
// this layer. Init / Term stay the system's own (local) functions.
//
// Requests: [communication id 12][u32 LE length][proto3]; TusSetDataRequest {1 user TusUser {1 vuser, 2 npid},
// 2 slotId, 3 data, 4 info}, TusGetDataRequest {1 user, 2 slotId}. Replies start with an RPCN error byte; GetData's
// then carries [u32 LE length] TusData {1 status TusDataStatus {1 ownerId, 2 hasData, 3 lastChangedDate,
// 4 lastChangedAuthorId, 5 info}, 2 data}. RPCN errors become the SDK's server errors as RPCS3 reports them: NotFound
// "user not assigned", Unauthorized "forbidden", CondFail "conditions not satisfied"; a slot without data "data not
// found".
//
// SetData's ninth argument (an optional "only if unchanged since" condition) is passed on the stack, where a hook does
// not see it; it is taken as absent (U2 writes only its own slots). Data may come in several SetData calls (sendSize
// below totalSize): it is collected and sent once complete. GetData copies at most recvSize bytes; a further GetData
// on the same transaction returns the rest, as on the console.
#include "np_common.h"
#include "rpcn.h"

namespace {

enum : uint32_t {
    ERR_NOT_INITIALIZED = 0x8002a102, ERR_INVALID_ARGUMENT = 0x8002a104, ERR_TOO_MANY_OBJECTS = 0x8002a107,
    ERR_ABORTED = 0x8002a109, ERR_BAD_RESPONSE = 0x8002a10b, ERR_TIMEOUT = 0x8002a10f,
    ERR_INSUFFICIENT_ARGUMENT = 0x8002a1a1, ERR_INVALID_ID = 0x8002a1a3, ERR_INVALID_ONLINE_ID = 0x8002a1a4,
    ERR_INVALID_ALIGNMENT = 0x8002a1ac, ERR_OUT_OF_MEMORY = 0x8002a103,
    SERVER_FORBIDDEN = 0x8002a406, SERVER_USER_NOT_ASSIGNED = 0x8002a42b, SERVER_DATA_NOT_FOUND = 0x8002a44a,
    SERVER_CONDITIONS = 0x8002a473,
};
// RPCN ErrorType values in replies
enum : uint8_t { RPCN_OK = 0, RPCN_UNAUTHORIZED = 23, RPCN_NOT_FOUND = 26, RPCN_COND_FAIL = 32 };
// SDK sizes: SceNpTusDataInfo {u32 infoSize; pad 4; u8 data[384]}; SceNpTusDataStatus {SceNpId ownerId; s32 hasData;
// CellRtcTick lastChangedDate; SceNpId lastChangedAuthorId; u32 data; u32 dataSize; pad 4; SceNpTusDataInfo info}
enum : uint32_t {
    INFO_MAX = 384, INFO_SIZE = 392, STATUS_SIZE = 488,
    ST_OWNER = 0, ST_HAS_DATA = 36, ST_DATE = 40, ST_AUTHOR = 48, ST_DATA = 84, ST_DATA_SIZE = 88, ST_INFO = 96,
};
// Title contexts are ids 1..MAX_TITLE, transactions TRANS_BASE+1..TRANS_BASE+MAX_TRANS (SetTimeout takes either).
// Timeouts in microseconds: at least MIN_TIMEOUT_US when set; 0 (never set) waits DEFAULT_TIMEOUT_US.
enum : uint32_t { MAX_TITLE = 8, MAX_TRANS = 16, TRANS_BASE = 0x20, MAX_DATA = 128 * 1024 };
enum : uint32_t { MIN_TIMEOUT_US = 10000000, DEFAULT_TIMEOUT_US = 30000000 };
enum : uint32_t { COOKIE = 0x54550000 };   // "TU" + transaction id: our requests' cookies

struct Title {
    bool used;
    char com[13];
    uint32_t timeout_us;       // given to the transactions created after it was set
};
struct Trans {
    bool used;
    uint8_t title;
    uint32_t timeout_us;
    uint8_t *set_buf;          // SetData: the data collected so far
    uint32_t set_total, set_n;
    bool sent;                 // SetData: the data went out; later SetData calls send nothing
    bool fetched;              // GetData: the reply came; later GetData calls only return what is left of it
    uint8_t *rest;             // GetData: what the reply had beyond recvSize
    uint32_t rest_n, rest_at;
    volatile bool waiting, done;
    uint8_t *reply;            // the reply body (error byte first), nullptr = the session ended
    uint32_t reply_n;
};

rt::Lock g_lock;
Title g_title[MAX_TITLE];
Trans g_trans[MAX_TRANS];

Title *title_get(int32_t id) { return id >= 1 && id <= (int32_t)MAX_TITLE && g_title[id - 1].used ? &g_title[id - 1] : nullptr; }
Trans *trans_get(int32_t id) {
    const int32_t i = id - (int32_t)TRANS_BASE - 1;
    return i >= 0 && i < (int32_t)MAX_TRANS && g_trans[i].used ? &g_trans[i] : nullptr;
}

void trans_clear(Trans &t) {
    rt::release(t.set_buf);
    rt::release(t.rest);
    rt::release(t.reply);
    t.set_buf = t.rest = t.reply = nullptr;
    t.set_total = t.set_n = t.rest_n = t.rest_at = t.reply_n = 0;
    t.sent = t.fetched = t.waiting = t.done = false;
}

int32_t server_error(uint8_t e) {
    switch (e) {
    case RPCN_NOT_FOUND: return (int32_t)SERVER_USER_NOT_ASSIGNED;
    case RPCN_UNAUTHORIZED: return (int32_t)SERVER_FORBIDDEN;
    case RPCN_COND_FAIL: return (int32_t)SERVER_CONDITIONS;
    default: return (int32_t)ERR_BAD_RESPONSE;
    }
}

// TusUser {1 vuser, 2 npid} as a sub-message
void put_user(rpcn::PbOut &o, const char *npid) {
    uint8_t sub[32];
    rpcn::PbOut s;
    s.init(sub, sizeof sub);
    s.str(2, npid);
    o.bytes(1, sub, s.n);
}

// Sends one request on transaction id and waits for its reply; the reply body (error byte first) is left in t.reply.
// Returns 0 or an SDK error.
int32_t exchange(int32_t id, uint16_t cmd, const char *com, const uint8_t *pb, uint32_t pb_n) {
    uint8_t *body = (uint8_t *)rt::alloc(16 + pb_n);
    if (!body) return (int32_t)ERR_OUT_OF_MEMORY;
    rt::mem_copy(body, com, 12);
    rt::put_le32(body + 12, pb_n);
    rt::mem_copy(body + 16, pb, pb_n);
    uint32_t timeout;
    {
        rt::Guard l(g_lock);
        Trans *t = trans_get(id);
        if (!t) {
            rt::release(body);
            return (int32_t)ERR_INVALID_ID;
        }
        rt::release(t->reply);
        t->reply = nullptr;
        t->reply_n = 0;
        t->done = false;
        t->waiting = true;
        timeout = t->timeout_us ? t->timeout_us : DEFAULT_TIMEOUT_US;
    }
    if (!rpcn::request(cmd, body, 16 + pb_n, COOKIE | (uint32_t)id)) {
        rt::Guard l(g_lock);
        if (Trans *t = trans_get(id)) t->waiting = false;
        return (int32_t)ERR_INVALID_ONLINE_ID;
    }
    const uint64_t until = rt::now_us() + timeout;
    for (;;) {
        {
            rt::Guard l(g_lock);
            Trans *t = trans_get(id);
            if (!t) return (int32_t)ERR_ABORTED;
            if (t->done) {
                t->waiting = false;
                return t->reply ? 0 : (int32_t)ERR_ABORTED;
            }
            if (rt::now_us() >= until) {
                t->waiting = false;
                return (int32_t)ERR_TIMEOUT;
            }
        }
        rt::sleep_us(2000);
    }
}

// TusDataStatus into the game's SceNpTusDataStatus (already zeroed); returns hasData
bool put_status(uint8_t *st, const uint8_t *p, uint32_t n) {
    rpcn::PbIn in;
    in.init(p, n);
    uint32_t f, sn;
    uint64_t v;
    const uint8_t *sp;
    bool has = false;
    char npid[17];
    while (in.next(&f, &v, &sp, &sn)) {
        if ((f == 1 || f == 4) && sp && sn) {
            const uint32_t k = sn < 16 ? sn : 16;
            rt::mem_copy(npid, sp, k);
            npid[k] = 0;
            if (np::npid_name_ok(npid)) np::npid_write(st + (f == 1 ? ST_OWNER : ST_AUTHOR), npid);
        } else if (f == 2) {
            has = v != 0;
        } else if (f == 3) {
            rt::put_be64(st + ST_DATE, v);
        } else if (f == 5 && sp) {
            const uint32_t k = sn < INFO_MAX ? sn : INFO_MAX;
            rt::put_be32(st + ST_INFO, k);
            rt::mem_copy(st + ST_INFO + 8, sp, k);
        }
    }
    rt::put_be32(st + ST_HAS_DATA, has ? 1 : 0);
    return has;
}

}  // namespace

namespace np {

// RPCN client thread: a reply to one of our requests (body nullptr: the session ended first)
void tus_on_reply(uint16_t, uint32_t cookie, const uint8_t *body, uint32_t len) {
    uint8_t *copy = nullptr;
    if (body && len) {
        copy = (uint8_t *)rt::alloc(len);
        if (copy) rt::mem_copy(copy, body, len);
    }
    rt::Guard l(g_lock);
    Trans *t = trans_get((int32_t)(cookie & 0xffff));
    if (!t || !t->waiting) {
        rt::release(copy);
        return;
    }
    t->reply = copy;
    t->reply_n = copy ? len : 0;
    t->done = true;
}

}  // namespace np

using namespace np;

// sceNpTusCreateTitleCtx(const SceNpCommunicationId *, const SceNpCommunicationPassphrase *, const SceNpId *self)
// SceNpCommunicationId {char data[9]; char term; u8 num; char dummy}
extern "C" int32_t np_tus_create_title_ctx(uint32_t com_id, uint32_t pass, uint32_t self) {
    if (!active()) return rt::orig(0x7caf58ee, com_id, pass, self);
    if (!com_id || !pass) return (int32_t)ERR_INVALID_ARGUMENT;
    const uint8_t *c = (const uint8_t *)rt::ptr(com_id);
    rt::Guard l(g_lock);
    for (uint32_t i = 0; i < MAX_TITLE; i++) {
        if (g_title[i].used) continue;
        Title &t = g_title[i];
        rt::mem_copy(t.com, c, 9);
        rt::snprintf(t.com + 9, 4, "_%02u", c[10] % 100);
        t.timeout_us = 0;
        t.used = true;
        rt::log("np: title user storage over RPCN for %s", t.com);
        return (int32_t)(i + 1);
    }
    return (int32_t)ERR_TOO_MANY_OBJECTS;
}
UCMR_HOOK(0x7caf58ee, np_tus_create_title_ctx)

// sceNpTusDestroyTitleCtx(s32 titleCtxId): its transactions end too
extern "C" int32_t np_tus_destroy_title_ctx(int32_t id) {
    if (!active()) return rt::orig(0x2e162a62, id);
    rt::Guard l(g_lock);
    if (!title_get(id)) return (int32_t)ERR_INVALID_ID;
    g_title[id - 1].used = false;
    for (Trans &t : g_trans)
        if (t.used && t.title == id && !t.waiting) {
            trans_clear(t);
            t.used = false;
        }
    return 0;
}
UCMR_HOOK(0x2e162a62, np_tus_destroy_title_ctx)

// sceNpTusCreateTransactionCtx(s32 titleCtxId)
extern "C" int32_t np_tus_create_transaction_ctx(int32_t title) {
    if (!active()) return rt::orig(0x1904435e, title);
    rt::Guard l(g_lock);
    Title *ti = title_get(title);
    if (!ti) return (int32_t)ERR_INVALID_ID;
    for (uint32_t i = 0; i < MAX_TRANS; i++) {
        if (g_trans[i].used) continue;
        Trans &t = g_trans[i];
        trans_clear(t);
        t.used = true;
        t.title = (uint8_t)title;
        t.timeout_us = ti->timeout_us;
        return (int32_t)(TRANS_BASE + i + 1);
    }
    return (int32_t)ERR_TOO_MANY_OBJECTS;
}
UCMR_HOOK(0x1904435e, np_tus_create_transaction_ctx)

// sceNpTusDestroyTransactionCtx(s32 transId)
extern "C" int32_t np_tus_destroy_transaction_ctx(int32_t id) {
    if (!active()) return rt::orig(0x44eca8b4, id);
    rt::Guard l(g_lock);
    Trans *t = trans_get(id);
    if (!t) return (int32_t)ERR_INVALID_ID;
    if (t->waiting) return (int32_t)ERR_INVALID_ID;   // still in use by a blocked call
    trans_clear(*t);
    t->used = false;
    return 0;
}
UCMR_HOOK(0x44eca8b4, np_tus_destroy_transaction_ctx)

// sceNpTusSetTimeout(s32 ctxId, u32 timeout): microseconds (at least 10 s), for a transaction or a title context
extern "C" int32_t np_tus_set_timeout(int32_t id, uint32_t timeout) {
    if (!active()) return rt::orig(0x59432970, id, timeout);
    if (timeout < MIN_TIMEOUT_US) return (int32_t)ERR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (Trans *t = trans_get(id)) t->timeout_us = timeout;
    else if (Title *ti = title_get(id)) ti->timeout_us = timeout;
    else return (int32_t)ERR_INVALID_ID;
    return 0;
}
UCMR_HOOK(0x59432970, np_tus_set_timeout)

// sceNpTusSetData(s32 transId, const SceNpId *target, s32 slotId, u32 totalSize, u32 sendSize, const void *data,
// const SceNpTusDataInfo *info, u32 infoStructSize, SceNpTusSetDataOptParam *option)
extern "C" int32_t np_tus_set_data(int32_t id, uint32_t target, int32_t slot, uint32_t total, uint32_t send, uint32_t data,
                                   uint32_t info, uint32_t info_size) {
    if (!active()) return rt::orig(0x7d5f0f0e, id, target, slot, total, send, data, info, info_size);
    if (slot < 0 || !data || !total || !target) return (int32_t)ERR_INSUFFICIENT_ARGUMENT;
    if (info && info_size != INFO_SIZE) return (int32_t)ERR_INVALID_ALIGNMENT;
    if (total > MAX_DATA || send > total) return (int32_t)ERR_INVALID_ARGUMENT;
    char npid[17];
    if (!npid_read((const uint8_t *)rt::ptr(target), npid)) return (int32_t)ERR_INVALID_ONLINE_ID;
    if (rpcn::state() != rpcn::ONLINE) return (int32_t)ERR_INVALID_ONLINE_ID;
    char com[13];
    {
        rt::Guard l(g_lock);
        Trans *t = trans_get(id);
        if (!t || t->waiting) return (int32_t)ERR_INVALID_ID;
        if (t->sent) return 0;   // this transaction already sent its data (as on the console: nothing more goes out)
        rt::str_copy(com, sizeof com, g_title[t->title - 1].com);
        if (!t->set_buf || t->set_total != total) {
            rt::release(t->set_buf);
            t->set_buf = (uint8_t *)rt::alloc(total);
            if (!t->set_buf) return (int32_t)ERR_OUT_OF_MEMORY;
            t->set_total = total;
            t->set_n = 0;
        }
        const uint32_t k = send < total - t->set_n ? send : total - t->set_n;
        rt::mem_copy(t->set_buf + t->set_n, rt::ptr(data), k);
        t->set_n += k;
        if (t->set_n < t->set_total) return 0;   // more to come
    }
    uint32_t info_n = 0;
    if (info) {
        info_n = rt::get_be32((const uint8_t *)rt::ptr(info));
        if (info_n > INFO_MAX) info_n = INFO_MAX;
    }
    const uint32_t cap = total + info_n + 64;
    uint8_t *pb = (uint8_t *)rt::alloc(cap);
    if (!pb) return (int32_t)ERR_OUT_OF_MEMORY;
    rpcn::PbOut o;
    o.init(pb, cap);
    put_user(o, npid);
    o.u(2, (uint32_t)slot);
    {
        rt::Guard l(g_lock);
        Trans *t = trans_get(id);
        if (t && t->set_buf) o.bytes(3, t->set_buf, t->set_n);
    }
    if (info_n) o.bytes(4, (const uint8_t *)rt::ptr(info) + 8, info_n);
    int32_t r = o.err ? (int32_t)ERR_INVALID_ARGUMENT : exchange(id, rpcn::C_TUS_SET_DATA, com, pb, o.n);
    rt::release(pb);
    {
        rt::Guard l(g_lock);
        if (Trans *t = trans_get(id)) {
            rt::release(t->set_buf);
            t->set_buf = nullptr;
            t->set_total = t->set_n = 0;
            t->sent = true;
            if (!r) r = t->reply_n && t->reply[0] != RPCN_OK ? server_error(t->reply[0]) : 0;
        }
    }
    rt::log("np: title user storage: set slot %d of %s, %u bytes -> %08x", slot, npid, total, (uint32_t)r);
    return r;
}
UCMR_HOOK(0x7d5f0f0e, np_tus_set_data)

// sceNpTusGetData(s32 transId, const SceNpId *target, s32 slotId, SceNpTusDataStatus *status, u32 statusSize,
// void *data, u32 recvSize, void *option): the bytes copied, or an error
extern "C" int32_t np_tus_get_data(int32_t id, uint32_t target, int32_t slot, uint32_t status, uint32_t status_size,
                                   uint32_t data, uint32_t recv, uint32_t option) {
    if (!active()) return rt::orig(0x8ddd0d85, id, target, slot, status, status_size, data, recv, option);
    if (!target) return (int32_t)ERR_INSUFFICIENT_ARGUMENT;
    if (option || slot < 0) return (int32_t)ERR_INVALID_ARGUMENT;
    if (status_size != STATUS_SIZE) return (int32_t)ERR_INVALID_ALIGNMENT;
    char npid[17];
    if (!npid_read((const uint8_t *)rt::ptr(target), npid)) return (int32_t)ERR_INVALID_ONLINE_ID;
    char com[13];
    {
        rt::Guard l(g_lock);
        Trans *t = trans_get(id);
        if (!t || t->waiting) return (int32_t)ERR_INVALID_ID;
        if (t->fetched) {   // the reply came already: what is left of its data (0 when nothing is)
            if (!t->rest) return 0;
            const uint32_t k = recv < t->rest_n - t->rest_at ? recv : t->rest_n - t->rest_at;
            if (data && k) rt::mem_copy(rt::ptr(data), t->rest + t->rest_at, k);
            t->rest_at += k;
            if (t->rest_at >= t->rest_n) {
                rt::release(t->rest);
                t->rest = nullptr;
                t->rest_n = t->rest_at = 0;
            }
            return (int32_t)k;
        }
        rt::str_copy(com, sizeof com, g_title[t->title - 1].com);
    }
    if (rpcn::state() != rpcn::ONLINE) return (int32_t)ERR_INVALID_ONLINE_ID;
    uint8_t pb[64];
    rpcn::PbOut o;
    o.init(pb, sizeof pb);
    put_user(o, npid);
    o.u(2, (uint32_t)slot);
    int32_t r = exchange(id, rpcn::C_TUS_GET_DATA, com, pb, o.n);
    rt::Guard l(g_lock);
    Trans *t = trans_get(id);
    if (t) t->fetched = true;
    if (!r && !t) r = (int32_t)ERR_ABORTED;
    if (!r) {
        const uint8_t *b = t->reply;
        const uint32_t n = t->reply_n;
        if (n < 1) r = (int32_t)ERR_BAD_RESPONSE;
        else if (b[0] != RPCN_OK) r = server_error(b[0]);
        else if (n < 5 || rt::get_le32(b + 1) > n - 5) r = (int32_t)ERR_BAD_RESPONSE;
        else {
            // TusData {1 status, 2 data}
            const uint8_t *st_p = nullptr, *d_p = nullptr;
            uint32_t st_n = 0, d_n = 0;
            rpcn::PbIn in;
            in.init(b + 5, rt::get_le32(b + 1));
            uint32_t f, sn;
            uint64_t v;
            const uint8_t *sp;
            while (in.next(&f, &v, &sp, &sn)) {
                if (f == 1 && sp) { st_p = sp; st_n = sn; }
                if (f == 2 && sp) { d_p = sp; d_n = sn; }
            }
            uint8_t *st = status ? (uint8_t *)rt::ptr(status) : nullptr;
            if (in.err || !st_p) r = (int32_t)ERR_BAD_RESPONSE;
            else if (st) {
                rt::mem_set(st, 0, STATUS_SIZE);
                if (!put_status(st, st_p, st_n)) r = (int32_t)SERVER_DATA_NOT_FOUND;
                else {
                    rt::put_be32(st + ST_DATA, data);
                    rt::put_be32(st + ST_DATA_SIZE, d_n);
                    const uint32_t k = data ? (d_n < recv ? d_n : recv) : 0;
                    if (k) rt::mem_copy(rt::ptr(data), d_p, k);
                    if (k < d_n && (t->rest = (uint8_t *)rt::alloc(d_n - k))) {
                        rt::mem_copy(t->rest, d_p + k, d_n - k);
                        t->rest_n = d_n - k;
                        t->rest_at = 0;
                    }
                    r = (int32_t)k;
                }
            } else r = (int32_t)ERR_INSUFFICIENT_ARGUMENT;
        }
    }
    if (t) {
        rt::release(t->reply);
        t->reply = nullptr;
        t->reply_n = 0;
    }
    rt::log("np: title user storage: get slot %d of %s -> %08x", slot, npid, (uint32_t)r);
    return r;
}
UCMR_HOOK(0x8ddd0d85, np_tus_get_data)
