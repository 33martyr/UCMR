// np_signaling.cpp - sceNpSignaling* replacements on top of sig.cpp (the wire side). Handlers are called on the
// layer's net thread (the system calls them on its signaling thread). Addresses in game structures are network
// order (in_addr / in_port_t), i.e. big-endian.
#include "np_common.h"
#include "sig.h"

using namespace np;

namespace {
bool read_npid(uint32_t a, char out[17]) {
    return a && npid_read((const uint8_t *)rt::ptr(a), out) && npid_name_ok(out);
}
}  // namespace

// sceNpSignalingCreateCtx(SceNpId *npId, SceNpSignalingHandler handler, void *arg, u32 *ctx_id)
extern "C" int32_t np_sig_create_ctx(uint32_t npid, uint32_t handler, uint32_t arg, uint32_t ctx_ptr) {
    if (!active()) return rt::orig(0x6356082e, npid, handler, arg, ctx_ptr);
    if (!npid || !ctx_ptr) return (int32_t)SIG_ERROR_INVALID_ARGUMENT;
    uint32_t id = 0;
    int32_t r = sig::create_ctx(handler, arg, &id);
    if (r == 0) rt::put_be32((uint8_t *)rt::ptr(ctx_ptr), id);
    return r;
}
UCMR_HOOK(0x6356082e, np_sig_create_ctx)

extern "C" int32_t np_sig_destroy_ctx(uint32_t ctx) {
    if (!active()) return rt::orig(0xa8cf8451, ctx);
    return sig::destroy_ctx(ctx);
}
UCMR_HOOK(0xa8cf8451, np_sig_destroy_ctx)

// sceNpSignalingAddExtendedHandler(u32 ctx_id, SceNpSignalingHandler handler, void *arg)
extern "C" int32_t np_sig_add_extended_handler(uint32_t ctx, uint32_t handler, uint32_t arg) {
    if (!active()) return rt::orig(0x50b86d94, ctx, handler, arg);
    return sig::add_ext_handler(ctx, handler, arg);
}
UCMR_HOOK(0x50b86d94, np_sig_add_extended_handler)

// sceNpSignalingActivateConnection(u32 ctx_id, SceNpId *npId, u32 *conn_id)
extern "C" int32_t np_sig_activate_connection(uint32_t ctx, uint32_t npid, uint32_t conn_ptr) {
    if (!active()) return rt::orig(0x60897c38, ctx, npid, conn_ptr);
    char name[17];
    if (!conn_ptr || !read_npid(npid, name)) return (int32_t)SIG_ERROR_INVALID_ARGUMENT;
    uint32_t conn = 0;
    int32_t r = sig::activate(ctx, name, &conn);
    if (r == 0) rt::put_be32((uint8_t *)rt::ptr(conn_ptr), conn);
    return r;
}
UCMR_HOOK(0x60897c38, np_sig_activate_connection)

extern "C" int32_t np_sig_terminate_connection(uint32_t ctx, uint32_t conn) {
    if (!active()) return rt::orig(0x95c7bba3, ctx, conn);
    return sig::terminate(ctx, conn);
}
UCMR_HOOK(0x95c7bba3, np_sig_terminate_connection)

// sceNpSignalingGetConnectionStatus(u32 ctx_id, u32 conn_id, s32 *conn_status, in_addr *peer_addr,
//                                   in_port_t *peer_port)
extern "C" int32_t np_sig_get_connection_status(uint32_t ctx, uint32_t conn, uint32_t status, uint32_t addr,
                                                uint32_t port) {
    if (!active()) return rt::orig(0xca0a2d04, ctx, conn, status, addr, port);
    if (!status) return (int32_t)SIG_ERROR_INVALID_ARGUMENT;
    sig::Info in;
    int32_t r = sig::info(ctx, conn, &in);
    if (r) return r;
    rt::put_be32((uint8_t *)rt::ptr(status), (uint32_t)in.status);
    bool show = in.status == sig::CONN_ACTIVE;
    if (addr) rt::put_be32((uint8_t *)rt::ptr(addr), show ? in.ip : 0);
    if (port) rt::put_be16((uint8_t *)rt::ptr(port), show ? in.port : 0);
    return 0;
}
UCMR_HOOK(0xca0a2d04, np_sig_get_connection_status)

// sceNpSignalingGetConnectionInfo(u32 ctx_id, u32 conn_id, s32 code, SceNpSignalingConnectionInfo *info)
// union: u32 rtt / u32 bandwidth / SceNpId npId / {in_addr addr; in_port_t port} address / u32 packet_loss
extern "C" int32_t np_sig_get_connection_info(uint32_t ctx, uint32_t conn, int32_t code, uint32_t out) {
    if (!active()) return rt::orig(0x155de760, ctx, conn, code, out);
    if (!out || code < sig::INFO_RTT || code > sig::INFO_PACKET_LOSS) return (int32_t)SIG_ERROR_INVALID_ARGUMENT;
    sig::Info in;
    int32_t r = sig::info(ctx, conn, &in);
    if (r) return r;
    uint8_t *o = (uint8_t *)rt::ptr(out);
    switch (code) {
    case sig::INFO_RTT: rt::put_be32(o, in.rtt_us); break;
    case sig::INFO_BANDWIDTH: rt::put_be32(o, 10000000); break;   // no measurement: a fixed good value
    case sig::INFO_PEER_NPID: npid_write(o, in.npid); break;
    case sig::INFO_PEER_ADDRESS: rt::put_be32(o, in.ip); rt::put_be16(o + 4, in.port); break;
    case sig::INFO_MAPPED_ADDRESS: rt::put_be32(o, in.mapped_ip); rt::put_be16(o + 4, in.mapped_port); break;
    default: rt::put_be32(o, 0); break;   // packet loss
    }
    return 0;
}
UCMR_HOOK(0x155de760, np_sig_get_connection_info)

// sceNpSignalingGetConnectionFromNpId(u32 ctx_id, SceNpId *npId, u32 *conn_id)
extern "C" int32_t np_sig_get_connection_from_npid(uint32_t ctx, uint32_t npid, uint32_t conn_ptr) {
    if (!active()) return rt::orig(0xe853d388, ctx, npid, conn_ptr);
    char name[17];
    if (!conn_ptr || !read_npid(npid, name)) return (int32_t)SIG_ERROR_INVALID_ARGUMENT;
    uint32_t conn = 0;
    int32_t r = sig::conn_from_npid(ctx, name, &conn);
    if (r == 0) rt::put_be32((uint8_t *)rt::ptr(conn_ptr), conn);
    return r;
}
UCMR_HOOK(0xe853d388, np_sig_get_connection_from_npid)

// sceNpSignalingGetPeerNetInfo(u32 ctx_id, SceNpId *peer, u32 *req_id) (U2; U3 does not import it): finishes at once,
// the handler gets NETINFO_RESULT (3) with subject = req_id from the net thread.
extern "C" int32_t np_sig_get_peer_net_info(uint32_t ctx, uint32_t npid, uint32_t req_ptr) {
    if (!active()) return rt::orig(0x75eb50cb, ctx, npid, req_ptr);
    char name[17];
    if (!req_ptr || !read_npid(npid, name)) return (int32_t)SIG_ERROR_INVALID_ARGUMENT;
    uint32_t req = 0;
    int32_t r = sig::peer_netinfo(ctx, name, &req);
    if (r == 0) rt::put_be32((uint8_t *)rt::ptr(req_ptr), req);
    return r;
}
UCMR_HOOK(0x75eb50cb, np_sig_get_peer_net_info)

// sceNpSignalingGetPeerNetInfoResult(u32 ctx_id, u32 req_id, SceNpSignalingNetInfo *info)
// SceNpSignalingNetInfo (28): +0 u32 size, +4 in_addr local_addr, +8 in_addr mapped_addr, +12 s32 nat_status,
// +16 s32 upnp_status, +20 s32 npport_status, +24 u16 npport
extern "C" int32_t np_sig_get_peer_net_info_result(uint32_t ctx, uint32_t req, uint32_t out) {
    if (!active()) return rt::orig(0xd0958814, ctx, req, out);
    if (!out) return (int32_t)SIG_ERROR_INVALID_ARGUMENT;
    sig::NetInfo ni;
    int32_t r = sig::peer_netinfo_result(ctx, req, &ni);
    if (r) return r;
    uint8_t *o = (uint8_t *)rt::ptr(out);
    rt::put_be32(o, 28);
    rt::put_be32(o + 4, ni.ip);
    rt::put_be32(o + 8, ni.ip);
    rt::put_be32(o + 12, (uint32_t)ni.nat_status);
    rt::put_be32(o + 16, 0);   // UPnP: unknown
    rt::put_be32(o + 20, 1);   // NP port open
    rt::put_be16(o + 24, ni.port);
    rt::put_be16(o + 26, 0);
    return 0;
}
UCMR_HOOK(0xd0958814, np_sig_get_peer_net_info_result)
