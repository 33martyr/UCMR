// u2mp game transport bridge: carries the game's own net-event packets over net::Transport.
//
// Uncharted 2 PS4 1.02 keeps everything above the packet level (u2mp/docs/TRANSPORT-INTERFACE.md):
// gameplay queues events into per-peer message layers ("M", vtable 0x103fc80) of 32 connection
// records at 0x1152a18; the PS3 packet code (header, acks: 0x4652cc / 0x465138 / 0x465218 /
// 0x464cb8) and the per-frame update (0x43cdb8) are gone. This file is that code, in C++:
//   per frame (frame()):  for each peer, drop expired snapshots from the unreliable queue, then on
//                         the fixed 50 ms tick, if something is pending or the 2 s keepalive is due,
//                         pack (M vtable[2]) behind a PS3-style header and send it as one unreliable
//                         transport message (tag kGamePacket); rules: gamenet_rules.h;
//   on receive (receive()): header/acks (delivered / lost through M vtable[3]/[4]), then unpack and
//                         apply (M vtable[1]).
// Peers are attached by the session layer (session.cpp), which owns players and slots.
#pragma once
#include <cstdint>
#include <string>

#include "net.h"

namespace u2mp::gamenet {

// The transport the bridge uses (owned by the session layer); null = idle.
void set_transport(net::Transport *transport);

// A remote peer reached through transport slot `slot`: takes a free connection record, keyed
// `key` (non-zero, unique: the value the player tracker's +0x23c holds), resets its message layer.
// `direct`: we exchange packets with it (false: reached through the host). Returns the record
// index (0..31) or -1.
int attach(uint8_t slot, uint32_t key, bool direct);
void detach(uint8_t slot);
// The guest address of a record's message layer (for the session layer), or 0.
uint64_t message_layer(uint8_t slot);
// The PS3 talking level of each connection record (PS4 record +0x1c8, spec parity-j-voice-medals.md J1), which the
// game's readers (scoreboard voice column, overhead name tags, talk-time counter) find by key (= tracker +0x23c):
// a record in use keyed k gets level(k), every other record 0. Game thread, once per frame (voice.cpp). When voice.cpp
// redirected those readers to its own table (parity-n-remaining.md N6) nobody reads these levels; they stay written for
// a build where that redirect is not applied.
void set_talk_levels(float (*level)(uint32_t key));

// Checks this build's message layer and caches its functions. Returns false if it differs.
bool install();
// Once per frame (session layer, after receiving): expire stale snapshots of every peer, then pack
// and send each direct peer's queued events (spec parity-i-connection.md I1..I3).
void frame(double now);
// The game clock in seconds (frame counter / 300), the time base of the message layer.
double clock();
// First byte of every transport message: which layer it belongs to.
constexpr uint8_t kGamePacket = 0, kSessionMessage = 1, kVoice = 2;   // kVoice: voice.h

// One packet arrived from `slot` (called by the session layer's transport dispatch).
void receive(uint8_t slot, const uint8_t *data, size_t size);

// ---- PS3 peers (u2mp/docs/spec/crossplay-ps3.md section 9; rules: ps3_link.h) ----------------------------------
// A PS3 room / party member gets a connection record of its own, not tied to a transport slot: its packets are the
// bare PS3 bit stream (big-endian words, ceil(bits / 8) bytes, the voice bit 0), sent and received as datagrams of
// the online link, with the PS3's receive rules, kinds 2..5 (clock, ping) and timers on a link clock the net clock
// sync never moves. A peer is named by an opaque non-zero handle chosen by the caller (online.cpp: its peer index + 1).
// PC records are not affected by anything here.
struct Ps3Io {
    // One datagram to the peer (the online link, vport 1).
    void (*send)(uint32_t peer, const uint8_t *data, size_t size) = nullptr;
    // Our net clock (the clock object's +0xc, 300 ticks per second) and moving it by `ticks` (the clock sync).
    uint32_t (*net_clock)() = nullptr;
    void (*step_net_clock)(int32_t ticks) = nullptr;
    // Host in matchmaking: the PS3 silence rule kicks this peer (no kind-0 packet for more than 20 s).
    void (*silent)(uint32_t peer) = nullptr;
};
void set_ps3_io(const Ps3Io &io);
// A record for PS3 peer `peer`, keyed `key` (non-zero; the tracker key: 0x1000 + the session's number for the member,
// crossplay-ps3.md 10.2). The record's connection +0x160 gets the key too, so the PS3's type 46 messages land in the
// mailbox under it. Returns the record index or -1 (logged once per peer). Attaching an attached peer only sets its key.
int attach_ps3(uint32_t peer, uint32_t key);
// Hook for the identity work (crossplay-ps3.md 9.3): the key the peer's record answers to. The game finds a record by
// the tracker key (+0x23c) for direct sends and for the host's relay of a PS3's relay list, so the key must be the key
// of the tracker the PS3's net id belongs to. A key another record holds is refused (logged).
void set_ps3_key(uint32_t peer, uint32_t key);
void detach_ps3(uint32_t peer);
void detach_all_ps3();
bool ps3_attached(uint32_t peer);
// Any PS3 record attached (the cheap test every per-frame PS3 step makes first).
bool any_ps3();
// Called right after each unpack of a PS3 packet (session.cpp: takes the PS3-keyed mailbox entries the unpack filed,
// before any game reader runs; crossplay-ps3.md 10.1).
void set_ps3_unpacked(void (*after_unpack)());
// One datagram of the PS3 peer (any kind). False when the peer has no record (the caller decides); true otherwise,
// also when the datagram was refused (logged once per reason).
bool receive_ps3(uint32_t peer, const uint8_t *data, size_t size);
// Once per frame by the online layer: the peer that hosts our game session when it is a PS3 (0: we host, or the host
// is a PC); whether the room is a matchmaking room (the silence rule); whether this PC hosts. A new host restarts the
// clock sampling.
void set_ps3_context(uint32_t host_peer, bool matchmaking, bool hosting);
// The clock sampling with a PS3 host starts again (a client entering the match setup, crossplay-ps3.md section 9).
void restart_ps3_clock_sync(const char *why);
// The last pong's latency (ms, half the round trip) of a PS3 peer, -1 none yet.
int ps3_latency_ms(uint32_t peer);
// Session message (type 46 NetEventMessage, crossplay-ps3.md section 10) to one PS3 peer: queued
// reliable on its record only (no relay list), as a PS3's send helper does; the PS3 form writes code, size and the
// payload bytes as given (big-endian, built by ps3_session.h). False when the peer has no record or the payload is
// too big for a PS3 mailbox (> 0x1fb bytes). The payload stays ours until the record let go of the event.
bool send_ps3_message(uint32_t peer, uint32_t code, const uint8_t *data, size_t size);

}  // namespace u2mp::gamenet
