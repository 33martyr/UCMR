// The Last of Us Remastered online: what its system calls (runtime_tlou_online.cpp) and its rooms and players
// (runtime_tlou_rooms.cpp) share. The game's own network code runs unchanged; the runtime answers its system calls the way
// RPCS3 does for PS3 games: sign-in, rooms and player addresses over RPCN, the game's packets directly between players.
#pragma once
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>

namespace tlou {

// The online library is there and the launcher is signed in to RPCN; otherwise the game stays offline as before.
bool online_enabled();
void online_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
// The game speaks the PS3 version's message numbers (runtime_tlou_fixes.cpp), so its rooms are shared with PS3s.
extern bool crossplay;

// Everything below is used with `online_lock` held; `online_changed` wakes waiting reads.
extern std::mutex online_lock;
extern std::condition_variable online_changed;

inline uint32_t be(const uint8_t *at, int bytes) {
    uint32_t value = 0;
    while (bytes--) value = value << 8 | *at++;
    return value;
}
inline void put_be(uint8_t *at, uint32_t value, int bytes) {
    while (bytes--) { at[bytes] = static_cast<uint8_t>(value); value >>= 8; }
}

// One TCP connection of the game; its other end is a service inside this process.
struct Connection {
    std::string from_game, to_game;
    bool ended = false; /* by the service: the game reads the rest, then the end */
};

// ---- sign-in ----
void online_start();                /* the thread that serves the link to RPCN; once */
bool signed_in();
const std::string &own_npid();      /* known before the sign-in */

// ---- the session server ----
void rooms_input(Connection &connection);  /* new bytes from the game */
void rooms_closed(Connection &connection); /* the game closed it */

// ---- other players ----
constexpr uint16_t kPeerPort = 3658;
struct SignalEvent { int32_t connection, event, error; };
int32_t peer_connection(const std::string &npid);                    /* 0: none */
int32_t peer_activate(const std::string &npid);
bool peer_terminate(int32_t connection);
bool peer_status(int32_t connection, std::string &npid, int32_t &status, uint32_t &address, uint32_t &rtt_us);
bool peers_linked();                                                 /* to at least one other player */
bool next_signal(SignalEvent &event);
uint32_t peer_address(const std::string &npid);                      /* a private one, host order: the game's name for it */
std::string peer_at(uint32_t address);                               /* "": nobody */

}  // namespace tlou
