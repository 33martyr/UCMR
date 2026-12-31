// sig.h - NP signaling the way RPCS3 does it on the wire (our PC code: online-source/u2_online.cpp "SIGN" v3,
// helper pl01 / "v7.253 link", notes RPCN-MATCHING2.md 5.3), so a PS3 with this layer links with PCs, RPCS3 and
// other PS3s. Peers are kept by NP ID; each has one connection id for the whole session.
//
// Packet (after the 3-byte prefix {u16 LE vport 0, u8 subset 1} on the shared UDP socket), 72 bytes:
//   +0 "SIGN"   +4 u32 LE version 3   +8 u64 LE sender stamp   +16 u64 LE receiver stamp   +24 u32 LE command
//   +28 u8[4] address the packet was sent to (network order)   +32 u16 LE port it was sent to
//   +34 SceNpId of the sender (36 bytes)   +70 2 bytes padding
// Commands: 0 PING, 1 PONG, 2 CONNECT, 3 CONNECT_ACK, 4 CONFIRM, 5 FINISHED, 6 FINISHED_ACK, 7 INFO.
#pragma once
#include "rt.h"

namespace sig {

enum : uint32_t { PACKET = 72, VERSION = 3 };
enum : uint32_t { S_PING = 0, S_PONG = 1, S_CONNECT = 2, S_CONNECT_ACK = 3, S_CONFIRM = 4, S_FINISHED = 5,
                  S_FINISHED_ACK = 6, S_INFO = 7 };
// SDK values
enum : int32_t { CONN_INACTIVE = 0, CONN_PENDING = 1, CONN_ACTIVE = 2 };
enum : int32_t { EV_DEAD = 0, EV_ESTABLISHED = 1, EV_NETINFO_ERROR = 2, EV_NETINFO_RESULT = 3,
                 EV_EXT_PEER_ACTIVATED = 10, EV_EXT_PEER_DEACTIVATED = 11, EV_EXT_MUTUAL_ACTIVATED = 12 };
enum : int32_t { INFO_RTT = 1, INFO_BANDWIDTH = 2, INFO_PEER_NPID = 3, INFO_PEER_ADDRESS = 4,
                 INFO_MAPPED_ADDRESS = 5, INFO_PACKET_LOSS = 6 };

void init();
// ---- net thread (p2p.cpp) ----
void on_packet(const uint8_t *s, uint32_t n, uint32_t ip, uint16_t port, uint64_t now);   // s = after the prefix
void tick(uint64_t now);          // timers: CONNECT / CONNECT_ACK / PING / FINISHED / INFO resends, 60-s dead rule
void deliver();                   // calls the game's handlers for queued events (no lock held)
// ---- RPCN thread ----
void on_infos(const char *npid, bool ok, uint32_t ip, uint16_t port);   // RequestSignalingInfos reply
void on_helper(const char *npid, uint32_t ip, uint16_t port);            // notification 12: INFO x10 to it
// ---- where a player is (tlou_rooms.cpp; any thread) ----
bool peer_address(const char *npid, uint32_t *ip, uint16_t *port);       // false: not known
bool peer_at(uint32_t ip, uint16_t port, char npid[17]);
// ---- packets (tests) ----
// Builds {00 00 01} + the 72-byte packet into out (75 bytes).
void build(uint8_t out[75], uint32_t cmd, uint64_t ts_sender, uint64_t ts_receiver, uint32_t to_ip, uint16_t to_port,
           const char *my_npid);
// Parses a 72-byte packet; false if it is not a valid SIGN v3 packet.
bool parse(const uint8_t *s, uint32_t n, uint32_t *cmd, uint64_t *ts_sender, uint64_t *ts_receiver, char npid[17],
           uint32_t *sent_ip, uint16_t *sent_port);
// ---- the sceNpSignaling* API (np_signaling.cpp; game threads). Results are SDK codes (0 = OK). ----
int32_t create_ctx(uint32_t handler, uint32_t arg, uint32_t *ctx_id);
int32_t destroy_ctx(uint32_t ctx_id);
int32_t add_ext_handler(uint32_t ctx_id, uint32_t handler, uint32_t arg);
int32_t activate(uint32_t ctx_id, const char *npid, uint32_t *conn_id);
int32_t terminate(uint32_t ctx_id, uint32_t conn_id);
int32_t conn_from_npid(uint32_t ctx_id, const char *npid, uint32_t *conn_id);
struct Info {
    int32_t status;                 // CONN_*
    char npid[17];
    uint32_t ip, mapped_ip;         // host order
    uint16_t port, mapped_port;
    uint32_t rtt_us;
};
int32_t info(uint32_t ctx_id, uint32_t conn_id, Info *out);
// sceNpSignalingGetPeerNetInfo (U2): no NAT probe exists between RPCN peers, so the request finishes at once with a
// fixed answer (NAT type 2, the peer's known address); the context's handler gets NETINFO_RESULT with subject = the
// request id, and peer_netinfo_result hands the answer out once.
struct NetInfo {
    uint32_t ip;                    // host order (0 when the peer's address is not known yet)
    uint16_t port;
    int32_t nat_status;             // SCE_NP_SIGNALING_NETINFO_NAT_STATUS_TYPE2 = 2
};
int32_t peer_netinfo(uint32_t ctx_id, const char *npid, uint32_t *req_id);
int32_t peer_netinfo_result(uint32_t ctx_id, uint32_t req_id, NetInfo *out);

}  // namespace sig
