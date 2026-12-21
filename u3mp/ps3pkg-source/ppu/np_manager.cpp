// np_manager.cpp - sceNpManager* replacements: sign-in state from the RPCN session, NP ID, tickets (RPCN
// RequestTicket), region / languages / rating / chat flags, network time, the manager callback.
// Behaviour from the SDK's documented interface; callbacks run on the game's main thread (rt::on_frame), as the
// system delivers them through sysutil. While the layer is inactive every hook calls the original import.
#include "np_common.h"
#include "rpcn.h"

namespace {

// SCE_NP_MANAGER_STATUS_* and SCE_NP_MANAGER_EVENT_GOT_TICKET
enum : int32_t { ST_OFFLINE = -1, ST_GETTING_TICKET = 0, ST_GETTING_PROFILE = 1, ST_LOGGING_IN = 2, ST_ONLINE = 3,
                 EV_GOT_TICKET = 255 };
enum : int32_t { LANG_ENGLISH = 1 };

struct Ev { int32_t event, result; };
rt::Lock g_lock;
uint32_t g_cb_opd, g_cb_arg;
int32_t g_status = ST_LOGGING_IN;
Ev g_ev[16];
uint32_t g_eh, g_et;
uint8_t *g_ticket;
uint32_t g_ticket_len;

void push(int32_t event, int32_t result) {   // g_lock held
    if (g_eh - g_et >= 16) g_et++;   // full: the oldest goes
    g_ev[g_eh % 16] = Ev{event, result};
    g_eh++;
}

void frame() {
    for (;;) {
        Ev e;
        uint32_t opd, arg;
        {
            rt::Guard l(g_lock);
            if (g_et == g_eh) return;
            e = g_ev[g_et % 16];
            g_et++;
            opd = g_cb_opd;
            arg = g_cb_arg;
        }
        if (opd) rt::call(opd, np::sx(e.event), np::sx(e.result), arg);
    }
}

int32_t status() { rt::Guard l(g_lock); return g_status; }

// The n-th item of the ticket's body section: {be16 type, be16 length, data}. Types: 0 empty, 1 u32, 2 u64,
// 4 string, 7 time (u64), 8 binary; sections 0x30xx hold items.
bool ticket_item(const uint8_t *t, uint32_t n, uint32_t index, uint16_t *type, const uint8_t **data, uint16_t *len) {
    if (n < 12) return false;
    uint32_t total = rt::get_be32(t + 4) + 8;
    if (total < n) n = total;
    const uint8_t *p = t + 8, *e = t + n;
    uint16_t st = rt::get_be16(p), sl = rt::get_be16(p + 2);
    if ((st >> 8) != 0x30 || sl > e - p - 4) return false;
    p += 4;
    e = p + sl;
    for (uint32_t k = 0; p + 4 <= e; k++) {
        uint16_t it = rt::get_be16(p), il = rt::get_be16(p + 2);
        if (il > e - p - 4) return false;
        if (k == index) { *type = it; *data = p + 4; *len = il; return true; }
        p += 4 + il;
    }
    return false;
}

}  // namespace

namespace np {

void mgr_init() { rt::on_frame(frame); }

void mgr_on_rpcn_state(int state, int error) {
    rt::Guard l(g_lock);
    int32_t old = g_status;
    if (state == rpcn::ONLINE) g_status = ST_ONLINE;
    else if (state == rpcn::FAILED) g_status = ST_OFFLINE;
    else if (state == rpcn::OFF) g_status = ST_OFFLINE;   // no account yet: a console that is not signed in
    else g_status = ST_LOGGING_IN;   // connecting (first time or again after a lost session)
    if (g_status == ST_ONLINE && old != ST_ONLINE) push(ST_ONLINE, 0);
    // a lost session or a refused login: the game sees PSN go offline, as on a console
    if (old == ST_ONLINE && g_status != ST_ONLINE) push(ST_OFFLINE, 0);
    else if (g_status == ST_OFFLINE && old != ST_OFFLINE) push(ST_OFFLINE, (int32_t)NP_ERROR_OFFLINE);
    (void)error;
}

void mgr_on_ticket(int error, const uint8_t *t, uint32_t len) {
    uint8_t *copy = nullptr;
    if (!error && len) {
        copy = (uint8_t *)rt::alloc(len);
        if (copy) rt::mem_copy(copy, t, len);
    }
    rt::Guard l(g_lock);
    if (copy) {
        if (g_ticket) rt::release(g_ticket);
        g_ticket = copy;
        g_ticket_len = len;
        push(EV_GOT_TICKET, (int32_t)len);
    } else {
        rt::log("np: ticket request failed (RPCN error %d)", error);
        push(EV_GOT_TICKET, (int32_t)NP_ERROR_ABORTED);
    }
}

}  // namespace np

using namespace np;

// ============================================================================================ hooks
extern "C" int32_t np_mgr_get_status(uint32_t status_ptr) {
    if (!active()) return rt::orig(0xa7bff757, status_ptr);
    if (!status_ptr) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    rt::put_be32((uint8_t *)rt::ptr(status_ptr), (uint32_t)status());
    return 0;
}
UCMR_HOOK(0xa7bff757, np_mgr_get_status)

extern "C" int32_t np_mgr_register_callback(uint32_t opd, uint32_t arg) {
    if (!active()) return rt::orig(0xe7dcd3b4, opd, arg);
    if (!opd) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    g_cb_opd = opd;
    g_cb_arg = arg;
    return 0;
}
UCMR_HOOK(0xe7dcd3b4, np_mgr_register_callback)

extern "C" int32_t np_mgr_get_np_id(uint32_t npid) {
    if (!active()) return rt::orig(0xfe37a7f4, npid);
    if (!npid) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    if (status() == ST_OFFLINE) return (int32_t)NP_ERROR_INVALID_STATE;
    npid_write((uint8_t *)rt::ptr(npid), cfg().user);
    return 0;
}
UCMR_HOOK(0xfe37a7f4, np_mgr_get_np_id)

// sceNpManagerGetAvatarUrl(SceNpAvatarUrl *url) (U2): the avatar URL of the RPCN account (Login reply), "" if none
extern "C" int32_t np_mgr_get_avatar_url(uint32_t url) {
    if (!active()) return rt::orig(0x36d0c2c5, url);
    if (!url) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    if (status() == ST_OFFLINE) return (int32_t)NP_ERROR_INVALID_STATE;
    char u[128];
    rpcn::avatar_url(u);
    str_put((uint8_t *)rt::ptr(url), AVATAR_URL_SIZE, u);
    return 0;
}
UCMR_HOOK(0x36d0c2c5, np_mgr_get_avatar_url)

// sceNpManagerRequestTicket2(npId, version, serviceId, cookie, cookieSize, entitlementId, consumedCount)
extern "C" int32_t np_mgr_request_ticket2(uint32_t npid, uint32_t version, uint32_t service_id, uint32_t cookie,
                                          uint32_t cookie_size, uint32_t entitlement, uint32_t consumed) {
    if (!active()) return rt::orig(0x8297f1ec, npid, version, service_id, cookie, cookie_size, entitlement, consumed);
    if (!service_id || (cookie_size && !cookie) || cookie_size > 1024) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    if (status() != ST_ONLINE) return (int32_t)NP_ERROR_INVALID_STATE;
    char sid[65];
    str_get(sid, sizeof sid, service_id);
    // the cookie is passed straight from game memory (hooks run on the game's stack: no big local buffers)
    const uint8_t *c = cookie_size ? (const uint8_t *)rt::ptr(cookie) : nullptr;
    if (!rpcn::request_ticket(sid, c, cookie_size)) return (int32_t)NP_ERROR_INVALID_STATE;
    rt::log("np: ticket requested for service %s", sid);
    return 0;
}
UCMR_HOOK(0x8297f1ec, np_mgr_request_ticket2)

// sceNpManagerGetTicket(buffer, bufferSize*): a NULL buffer asks for the size.
extern "C" int32_t np_mgr_get_ticket(uint32_t buffer, uint32_t size_ptr) {
    if (!active()) return rt::orig(0x0968aa36, buffer, size_ptr);
    if (!size_ptr) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (!g_ticket) return (int32_t)NP_ERROR_INVALID_STATE;
    uint8_t *sz = (uint8_t *)rt::ptr(size_ptr);
    if (!buffer) { rt::put_be32(sz, g_ticket_len); return 0; }
    if (rt::get_be32(sz) < g_ticket_len) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    to_game(buffer, g_ticket, g_ticket_len);
    rt::put_be32(sz, g_ticket_len);
    return 0;
}
UCMR_HOOK(0x0968aa36, np_mgr_get_ticket)

// sceNpManagerGetTicketParam(paramId, SceNpTicketParam* (256-byte union))
extern "C" int32_t np_mgr_get_ticket_param(int32_t param_id, uint32_t param) {
    if (!active()) return rt::orig(0x58fa4fcd, param_id, param);
    if (!param || param_id < 0 || param_id > 11) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (!g_ticket) return (int32_t)NP_ERROR_INVALID_STATE;
    uint16_t type, len;
    const uint8_t *d;
    if (!ticket_item(g_ticket, g_ticket_len, (uint32_t)param_id, &type, &d, &len) || type == 0)
        return (int32_t)NP_ERROR_TICKET_PARAM_NOT_FOUND;
    uint8_t *o = (uint8_t *)rt::ptr(param);
    rt::mem_set(o, 0, 256);
    if (type == 1 && len >= 4) rt::put_be32(o, rt::get_be32(d));
    else if ((type == 2 || type == 7) && len >= 8) rt::put_be64(o, rt::get_be64(d));
    else rt::mem_copy(o, d, len > 256 ? 256 : len);   // string / binary
    return 0;
}
UCMR_HOOK(0x58fa4fcd, np_mgr_get_ticket_param)

// sceNpManagerGetAccountRegion(SceNpCountryCode* {char data[2]; char term; char pad}, s32* language)
extern "C" int32_t np_mgr_get_account_region(uint32_t country, uint32_t language) {
    if (!active()) return rt::orig(0xb1e0718b, country, language);
    if (!country || !language) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    char r[3];
    region_code(r);
    uint8_t *c = (uint8_t *)rt::ptr(country);
    c[0] = (uint8_t)r[0]; c[1] = (uint8_t)r[1]; c[2] = 0; c[3] = 0;
    rt::put_be32((uint8_t *)rt::ptr(language), LANG_ENGLISH);
    return 0;
}
UCMR_HOOK(0xb1e0718b, np_mgr_get_account_region)

// sceNpManagerGetMyLanguages(SceNpMyLanguages* {s32 language1, language2, language3; u8 padding[4]})
extern "C" int32_t np_mgr_get_my_languages(uint32_t langs) {
    if (!active()) return rt::orig(0x32200389, langs);
    if (!langs) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    uint8_t *o = (uint8_t *)rt::ptr(langs);
    rt::put_be32(o, LANG_ENGLISH);
    rt::put_be32(o + 4, 0xffffffffu);   // -1: none
    rt::put_be32(o + 8, 0xffffffffu);
    return 0;
}
UCMR_HOOK(0x32200389, np_mgr_get_my_languages)

// sceNpManagerGetContentRatingFlag(s32* isRestricted, s32* age)
extern "C" int32_t np_mgr_get_content_rating_flag(uint32_t restricted, uint32_t age) {
    if (!active()) return rt::orig(0x6ee62ed2, restricted, age);
    if (!restricted || !age) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    rt::put_be32((uint8_t *)rt::ptr(restricted), 0);
    rt::put_be32((uint8_t *)rt::ptr(age), 18);
    return 0;
}
UCMR_HOOK(0x6ee62ed2, np_mgr_get_content_rating_flag)

// sceNpManagerGetChatRestrictionFlag(s32* isRestricted)
extern "C" int32_t np_mgr_get_chat_restriction_flag(uint32_t restricted) {
    if (!active()) return rt::orig(0xeb7a3d84, restricted);
    if (!restricted) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    rt::put_be32((uint8_t *)rt::ptr(restricted), 0);
    return 0;
}
UCMR_HOOK(0xeb7a3d84, np_mgr_get_chat_restriction_flag)

// sceNpManagerGetNetworkTime(CellRtcTick*): microseconds since 0001-01-01 (the server's clock when it answered)
extern "C" int32_t np_mgr_get_network_time(uint32_t tick) {
    if (!active()) return rt::orig(0xbdc07fd5, tick);
    if (!tick) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    if (status() != ST_ONLINE) return (int32_t)NP_ERROR_INVALID_STATE;
    uint64_t t;
    if (!rpcn::network_tick(&t)) t = rt::unix_time_us() + 62135596800000000ull;
    rt::put_be64((uint8_t *)rt::ptr(tick), t);
    return 0;
}
UCMR_HOOK(0xbdc07fd5, np_mgr_get_network_time)

// Sub sign-in (a second user on the console) has no RPCN equivalent: refused.
extern "C" int32_t np_mgr_sub_signin(uint32_t user, uint32_t cb, uint32_t arg, uint32_t flag) {
    if (!active()) return rt::orig(0x442381f7, user, cb, arg, flag);
    return (int32_t)NP_ERROR_INVALID_STATE;
}
UCMR_HOOK(0x442381f7, np_mgr_sub_signin)

extern "C" int32_t np_mgr_sub_signout(uint32_t npid) {
    if (!active()) return rt::orig(0x000e53cc, npid);
    return (int32_t)NP_ERROR_INVALID_STATE;
}
UCMR_HOOK(0x000e53cc, np_mgr_sub_signout)
