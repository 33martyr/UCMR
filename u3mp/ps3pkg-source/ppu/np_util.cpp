// np_util.cpp - the small NP services: sceNpLookup* (an online id is an RPCN account name, so the NP ID is built
// locally), the bandwidth test (a finished test with fixed good numbers; RPCN has no bandwidth service) and the
// profile dialog (no system UI: closed at once).
#include "np_common.h"

namespace {

rt::Lock g_lock;
uint32_t g_title_ctx, g_trans;   // bit sets of live ids 1..32
bool g_bw_started;
uint32_t g_profile_opd, g_profile_arg;
bool g_profile_due;

int32_t take_id(uint32_t *set) {
    for (int32_t i = 0; i < 32; i++)
        if (!(*set & (1u << i))) { *set |= 1u << i; return i + 1; }
    return -1;
}
bool drop_id(uint32_t *set, int32_t id) {
    if (id < 1 || id > 32 || !(*set & (1u << (id - 1)))) return false;
    *set &= ~(1u << (id - 1));
    return true;
}

void frame() {
    uint32_t opd, arg;
    {
        rt::Guard l(g_lock);
        if (!g_profile_due) return;
        g_profile_due = false;
        opd = g_profile_opd;
        arg = g_profile_arg;
    }
    if (opd) rt::call(opd, 0u, arg);   // SceNpProfileResultHandler(s32 result, void *arg): the dialog closed
}

}  // namespace

namespace np {
void util_init() { rt::on_frame(frame); }
}  // namespace np

using namespace np;

// ============================================================================================ sceNpLookup
extern "C" int32_t np_lookup_init() {
    if (!active()) return rt::orig(0x5f2d9257);
    return 0;
}
UCMR_HOOK(0x5f2d9257, np_lookup_init)

extern "C" int32_t np_lookup_term() {
    if (!active()) return rt::orig(0x8440537c);
    rt::Guard l(g_lock);
    g_title_ctx = g_trans = 0;
    return 0;
}
UCMR_HOOK(0x8440537c, np_lookup_term)

// sceNpLookupCreateTitleCtx(const SceNpCommunicationId *, const SceNpId *self): the context id (> 0)
extern "C" int32_t np_lookup_create_title_ctx(uint32_t com_id, uint32_t self) {
    if (!active()) return rt::orig(0xce81c7f0, com_id, self);
    if (!com_id || !self) return (int32_t)COMMUNITY_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    int32_t id = take_id(&g_title_ctx);
    return id > 0 ? id : (int32_t)COMMUNITY_ERROR_TOO_MANY_OBJECTS;
}
UCMR_HOOK(0xce81c7f0, np_lookup_create_title_ctx)

extern "C" int32_t np_lookup_destroy_title_ctx(int32_t id) {
    if (!active()) return rt::orig(0x5de61626, id);
    rt::Guard l(g_lock);
    return drop_id(&g_title_ctx, id) ? 0 : (int32_t)COMMUNITY_ERROR_INVALID_ID;
}
UCMR_HOOK(0x5de61626, np_lookup_destroy_title_ctx)

// sceNpLookupCreateTransactionCtx(s32 titleCtxId): the transaction id (> 0)
extern "C" int32_t np_lookup_create_transaction_ctx(int32_t title) {
    if (!active()) return rt::orig(0xea2e9ffc, title);
    rt::Guard l(g_lock);
    if (title < 1 || title > 32 || !(g_title_ctx & (1u << (title - 1)))) return (int32_t)COMMUNITY_ERROR_INVALID_ID;
    int32_t id = take_id(&g_trans);
    return id > 0 ? id : (int32_t)COMMUNITY_ERROR_TOO_MANY_OBJECTS;
}
UCMR_HOOK(0xea2e9ffc, np_lookup_create_transaction_ctx)

extern "C" int32_t np_lookup_destroy_transaction_ctx(int32_t id) {
    if (!active()) return rt::orig(0xfb87cf5e, id);
    rt::Guard l(g_lock);
    return drop_id(&g_trans, id) ? 0 : (int32_t)COMMUNITY_ERROR_INVALID_ID;
}
UCMR_HOOK(0xfb87cf5e, np_lookup_destroy_transaction_ctx)

// sceNpLookupNpId(s32 transId, const SceNpOnlineId *onlineId, SceNpId *npId, void *option)
// SceNpOnlineId {char data[16]; char term; char dummy[3]}
extern "C" int32_t np_lookup_np_id(int32_t trans, uint32_t online_id, uint32_t npid, uint32_t option) {
    if (!active()) return rt::orig(0x166dcc11, trans, online_id, npid, option);
    if (!online_id || !npid) return (int32_t)COMMUNITY_ERROR_INVALID_ARGUMENT;
    {
        rt::Guard l(g_lock);
        if (trans < 1 || trans > 32 || !(g_trans & (1u << (trans - 1)))) return (int32_t)COMMUNITY_ERROR_INVALID_ID;
    }
    const uint8_t *o = (const uint8_t *)rt::ptr(online_id);
    char name[17];
    uint32_t n = 0;
    for (; n < 16 && o[n]; n++) name[n] = (char)o[n];
    name[n] = 0;
    if (!npid_name_ok(name)) return (int32_t)COMMUNITY_ERROR_INVALID_ARGUMENT;
    npid_write((uint8_t *)rt::ptr(npid), name);
    return 0;
}
UCMR_HOOK(0x166dcc11, np_lookup_np_id)

// U2 only (U3 imports neither). RPCN's title small storage is not used: the request is refused at once, so the game
// takes its "no data" path without waiting; PollAsync on a lookup transaction reports "finished".
// sceNpLookupTitleSmallStorageAsync(s32 transId, void *data, size_t maxSize, size_t *contentLength, void *option)
extern "C" int32_t np_lookup_title_small_storage_async(int32_t trans, uint32_t data, uint32_t max, uint32_t len,
                                                        uint32_t option) {
    if (!active()) return rt::orig(0x860b1756, trans, data, max, len, option);
    {
        rt::Guard l(g_lock);
        if (trans < 1 || trans > 32 || !(g_trans & (1u << (trans - 1)))) return (int32_t)COMMUNITY_ERROR_INVALID_ID;
    }
    rt::log("np: title small storage asked: not available over RPCN");
    return (int32_t)COMMUNITY_ERROR_TOO_MANY_OBJECTS;
}
UCMR_HOOK(0x860b1756, np_lookup_title_small_storage_async)

// sceNpLookupPollAsync(s32 transId, s32 *result): 0 = finished (nothing runs on our transactions)
extern "C" int32_t np_lookup_poll_async(int32_t trans, uint32_t result) {
    if (!active()) return rt::orig(0x7508112e, trans, result);
    {
        rt::Guard l(g_lock);
        if (trans < 1 || trans > 32 || !(g_trans & (1u << (trans - 1)))) return (int32_t)COMMUNITY_ERROR_INVALID_ID;
    }
    if (result) rt::put_be32((uint8_t *)rt::ptr(result), 0);
    return 0;
}
UCMR_HOOK(0x7508112e, np_lookup_poll_async)

// ============================================================================================ sceNpScore
// Leaderboards are not available over RPCN here. The title context is refused, so the game never starts a request
// (several of those take more than 8 register arguments, which a hook cannot pass through); Init / Term and everything
// else stay the system's own (local) functions. Title user storage (sceNpTus) is np_tus.cpp.
// sceNpScoreCreateTitleCtx(const SceNpCommunicationId *, const SceNpCommunicationPassphrase *, const SceNpId *self)
extern "C" int32_t np_score_create_title_ctx(uint32_t com_id, uint32_t pass, uint32_t self) {
    if (!active()) return rt::orig(0xb9f93bbb, com_id, pass, self);
    rt::log("np: leaderboards (sceNpScore) not available over RPCN");
    return (int32_t)COMMUNITY_ERROR_TOO_MANY_OBJECTS;
}
UCMR_HOOK(0xb9f93bbb, np_score_create_title_ctx)

// ============================================================================================ bandwidth test
// SCE_NP_UTIL_BANDWIDTH_TEST_STATUS_*: NONE 0, RUNNING 1, FINISHED 2
extern "C" int32_t np_bw_init_start(uint32_t prio, uint32_t stack) {
    if (!active()) return rt::orig(0xc2ced2b7, prio, stack);
    g_bw_started = true;
    return 0;
}
UCMR_HOOK(0xc2ced2b7, np_bw_init_start)

extern "C" int32_t np_bw_get_status() {
    if (!active()) return rt::orig(0xc880f37d);
    return g_bw_started ? 2 : 0;
}
UCMR_HOOK(0xc880f37d, np_bw_get_status)

// sceNpUtilBandwidthTestShutdown(SceNpUtilBandwidthTestResult* {f64 upload_bps, f64 download_bps, s32 result, pad})
extern "C" int32_t np_bw_shutdown(uint32_t result) {
    if (!active()) return rt::orig(0x432b3cbf, result);
    g_bw_started = false;
    if (result) {
        uint8_t *o = (uint8_t *)rt::ptr(result);
        rt::put_be64(o, 0x417312D000000000ull);       // 2.0e7 bits/s up   (20 Mbit/s)
        rt::put_be64(o + 8, 0x4197D78400000000ull);   // 1.0e8 bits/s down (100 Mbit/s)
        rt::put_be32(o + 16, 0);
        rt::put_be32(o + 20, 0);
    }
    return 0;
}
UCMR_HOOK(0x432b3cbf, np_bw_shutdown)

// ============================================================================================ profile dialog
// sceNpProfileCallGui(const SceNpId *npid, SceNpProfileResultHandler handler, void *userArg, u64 options)
extern "C" int32_t np_profile_call_gui(uint32_t npid, uint32_t handler, uint32_t arg, uint32_t options) {
    if (!active()) return rt::orig(0xceeebc7a, npid, handler, arg, options);
    if (!npid) return (int32_t)NP_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    g_profile_opd = handler;
    g_profile_arg = arg;
    g_profile_due = handler != 0;
    return 0;
}
UCMR_HOOK(0xceeebc7a, np_profile_call_gui)
