// tlou.h - The Last of Us (game number 4): its own servers, answered inside the console.
//
// The game does not use Sony's room servers. It opens connections (TCP) to its maker's servers: small services (sign-in,
// reports, leaderboards), a session server (matchmaking) and web servers (online settings, the player's profile). None
// of them is asked: every connection the game opens ends here. tlou_net.cpp has the sockets, the services, the web
// answers and the names; tlou_rooms.cpp answers the session server's messages through RPCN's rooms, as our PC version
// does (gow3_pc/src/runtime_tlou_online.cpp, runtime_tlou_rooms.cpp), so both meet in the same rooms.
// The sockets between players (SOCK_DGRAM_P2P) and the links to them are p2p.cpp's and sig.cpp's, as in every game.
//
// One lock for all of it. Order: p2p's lock, then this one, then rpcn's and sig's.
#pragma once
#include "rt.h"

namespace tlou {

inline bool on() { return rt::config().game == 4; }

extern rt::Lock lock;

// A growing block of bytes. add() is false when there is no memory (nothing was added).
struct Bytes {
    uint8_t *data = nullptr;
    uint32_t size = 0, room = 0;
    bool add(const void *d, uint32_t n);
    void drop(uint32_t n);   // the first n
    void clear();            // gives the memory back
};
struct Connection {
    Bytes in, out;           // from the game, to the game
    bool ended = false;      // our side has closed it
};

// ---- sockets (tlou_net.cpp), called by p2p.cpp's hooks. Every TCP and UDP socket of the game is one of these. A result
// below 0 is a negative sys_net error number. ----
enum : int32_t { FIRST_FD = 960, FDS = 32 };   // right below p2p's virtual sockets, inside an fd_set
inline bool is_fd(int32_t fd) { return on() && fd >= FIRST_FD && fd < FIRST_FD + FDS; }
int32_t net_open(int32_t type);
int32_t net_close(int32_t fd);
int32_t net_connect(int32_t fd, uint32_t ip, uint16_t port);
int32_t net_accept(int32_t fd);
int32_t net_send(int32_t fd, const uint8_t *d, uint32_t n, uint32_t ip, uint16_t port);   // ip 0: where it is connected to
int32_t net_recv(int32_t fd, uint8_t *d, uint32_t n, bool peek, bool wait, uint32_t *ip, uint16_t *port);
int32_t net_shutdown(int32_t fd);
int32_t net_option(int32_t fd, bool non_blocking, uint64_t receive_us, bool set_wait, bool set_time);
int32_t net_type(int32_t fd, bool *non_blocking);
bool net_peer(int32_t fd, uint32_t *ip, uint16_t *port);   // false: not connected
enum : uint32_t { CAN_READ = 1, CAN_WRITE = 2, NO_SOCKET = 4 };
uint32_t net_events(int32_t fd);
uint32_t server_address();                                 // every name of a server has this one (host order)
void key_area(const uint8_t *first, uint32_t size);        // (tests) where the services' key is looked for

// ---- the session server (tlou_rooms.cpp), with `lock` held ----
void rooms_input(Connection &c);    // new bytes in c.in
void rooms_closed(Connection &c);   // the game closed it
// ---- without it ----
void rooms_reply(uint16_t cmd, uint32_t cookie, const uint8_t *b, uint32_t n);   // RPCN thread, as np::m2_on_reply
void rooms_news(uint16_t type, const uint8_t *b, uint32_t n);                      // RPCN thread, as np::m2_on_notify
constexpr uint16_t CONTROL_PORT = 2;                                                 // (the virtual port it comes to)
void rooms_control(const uint8_t *d, uint32_t n, uint32_t ip, uint16_t port);       // net thread: from another player
void rooms_tick(uint64_t now);                                                       // net thread, every few ms

}  // namespace tlou
