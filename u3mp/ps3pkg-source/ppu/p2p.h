// p2p.h - virtual P2P sockets (sys_net SOCK_DGRAM_P2P) over one plain UDP socket, framed like RPCS3, plus the net
// thread that owns that socket (signaling, the RPCN address ping, game datagrams).
//
// The UDP socket binds port 3658 (SCE_NP_PORT; 3659..3667 if taken) on every address. Each datagram on it is one of:
//   {u16 LE 0, u8 0} + ...            from the RPCN UDP server (port 3657): {00 00 00, u8[4] public IPv4, u16 BE port}
//   {u16 LE 0, u8 1} + 72 bytes        signaling (sig.h)
//   {u16 LE dst vport, u16 LE src vport, u16 LE flags} + data   a game datagram (flags 1; 2 = stream, not supported)
// and our ping to the RPCN host's UDP 3657 is raw: {u8 1, u64 LE user id, u8[4] LAN IPv4}.
// Byte order of the vport header: little-endian, as RPCS3 (x86) writes it and as our helper reads it (v7.245 pl2:
// "{u16 LE destination vport, u16 LE source vport, u16 LE flags}").
//
// Virtual socket descriptors are VFD_BASE..VFD_BASE+VFD_COUNT-1 (992..1007): inside FD_SETSIZE (1024) so they work
// with socketselect, far above what the system's sys_net hands out for a game's few real sockets.
#pragma once
#include "rt.h"

namespace p2p {

enum : int { VFD_BASE = 992, VFD_COUNT = 16 };
enum : uint16_t { NP_PORT = 3658, FLAG_DGRAM = 1, FLAG_STREAM = 2 };

bool start();                  // opens the UDP socket and starts the net thread
uint16_t port();               // the bound UDP port (0 before start / if no port was free)
bool send_raw(uint32_t ip, uint16_t port, const void *d, uint32_t n);   // on the shared socket (signaling)
bool public_address(uint32_t *ip, uint16_t *port);                      // as RPCN's UDP server saw us

// Header helpers (tests)
void put_header(uint8_t out[6], uint16_t dst, uint16_t src, uint16_t flags);
// Handles one datagram that arrived on the shared socket (net thread; tests call it directly).
void on_datagram(const uint8_t *b, uint32_t n, uint32_t ip, uint16_t port, uint64_t now);

}  // namespace p2p
