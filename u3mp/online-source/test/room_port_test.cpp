// room_port_test.cpp - u2_online takes its UDP port with the first room, not with the link (no server needed):
//   room_port_test <u2_online library>
// The in-game menu's Friends list uses the link in every game. In Uncharted 3 the game's own link to the other players
// needs UDP 3658, and the RPCN server must get this account's address from that link only. This test is the launcher's
// relay and the RPCN server's address port in one:
// 1. the link is up: UDP 3658 is free and no address was sent;
// 2. a room is joined: the library holds UDP 3658, and its address came before the room request.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#else
#include "online_port.h"
#endif

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "online_link.h"

namespace L = u2mp::online_link;

static int checks = 0, failed = 0;
#define CHECK(x) (++checks, (x) ? (void)0 : (void)(++failed, std::printf("FAILED line %d: %s\n", __LINE__, #x)))

static SOCKET listener = INVALID_SOCKET, link_sock = INVALID_SOCKET, address_port = INVALID_SOCKET;

static sockaddr_in local(uint16_t port, bool any = false) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(any ? INADDR_ANY : INADDR_LOOPBACK);
    a.sin_port = htons(port);
    return a;
}

static bool readable(SOCKET s, int ms) {
    fd_set r;
    FD_ZERO(&r);
    FD_SET(s, &r);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    return select(int(s) + 1, &r, nullptr, nullptr, &tv) > 0;
}

static bool port_free(uint16_t port) {
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const sockaddr_in a = local(port, true);
    const bool ok = bind(s, reinterpret_cast<const sockaddr *>(&a), sizeof a) == 0;
    closesocket(s);
    return ok;
}

static bool read_all(uint8_t *b, size_t n) {
    while (n) {
        if (!readable(link_sock, 5000)) return false;
        const int k = int(recv(link_sock, reinterpret_cast<char *>(b), int(n), 0));
        if (k <= 0) return false;
        b += k;
        n -= size_t(k);
    }
    return true;
}

// one packet from the library: its command and id, the body dropped
static bool request(uint16_t &cmd, uint64_t &id) {
    uint8_t h[15];
    uint32_t size = 0;
    if (!read_all(h, sizeof h)) return false;
    std::memcpy(&cmd, h + 1, 2);
    std::memcpy(&size, h + 3, 4);
    std::memcpy(&id, h + 7, 8);
    if (size < sizeof h || size > 65536) return false;
    std::vector<uint8_t> body(size - sizeof h + 1);
    return read_all(body.data(), size - sizeof h);
}

static void answer(uint8_t type, uint16_t cmd, uint64_t id, const std::vector<uint8_t> &body) {
    std::vector<uint8_t> o(15 + body.size());
    const uint32_t size = uint32_t(o.size());
    o[0] = type;
    std::memcpy(&o[1], &cmd, 2);
    std::memcpy(&o[3], &size, 4);
    std::memcpy(&o[7], &id, 8);
    if (!body.empty()) std::memcpy(&o[15], body.data(), body.size());
    send(link_sock, reinterpret_cast<const char *>(o.data()), int(o.size()), 0);
}

int main(int argc, char **argv) {
    if (argc != 2) return std::printf("usage: room_port_test <u2_online library>\n"), 2;
#ifdef _WIN32
    _putenv_s("UNCHARTED_U2MP_RPCN_HOST", "127.0.0.1");
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
    std::wstring library;
    for (const char *c = argv[1]; *c; ++c) library += wchar_t(*c);
#else
    setenv("UNCHARTED_U2MP_RPCN_HOST", "127.0.0.1", 1);
    const std::string library(argv[1]);
#endif
    address_port = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in a = local(3657);
    if (!port_free(3658) || bind(address_port, reinterpret_cast<const sockaddr *>(&a), sizeof a) != 0) {
        std::printf("room port: not run, UDP 3657 or 3658 is in use on this computer\n");
        return 0;
    }
    listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    a = local(0);
    CHECK(bind(listener, reinterpret_cast<const sockaddr *>(&a), sizeof a) == 0 && listen(listener, 1) == 0);
    sockaddr_in got{};
    int size = sizeof got;
#ifdef _WIN32
    getsockname(listener, reinterpret_cast<sockaddr *>(&got), &size);
#else
    getsockname(listener, reinterpret_cast<sockaddr *>(&got), reinterpret_cast<socklen_t *>(&size));
#endif

    const std::string key(32, 'a');
    std::string why;
    CHECK(L::start(library, why));
    CHECK(L::open((std::to_string(ntohs(got.sin_port)) + ":" + key).c_str(), "NPWR00462_00") != 0);

    // the launcher's side of the link: the key, the server's version, the signed-in account
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (!readable(listener, 5000)) return std::printf("room port: the library did not connect\n"), 1;
    link_sock = accept(listener, nullptr, nullptr);
    std::vector<uint8_t> in(key.size());
    CHECK(read_all(in.data(), in.size()) && std::memcmp(in.data(), key.data(), key.size()) == 0);
    answer(3, 0, 0, std::vector<uint8_t>(4));
    uint16_t cmd = 1;
    uint64_t id = 0;
    CHECK(request(cmd, id) && cmd == 0);
    std::vector<uint8_t> account = {0, 'T', 'e', 's', 't', 'e', 'r', 0, 0, 7, 0, 0, 0, 0, 0, 0, 0};
    account.resize(account.size() + 64);   // no friends, no requests
    answer(1, 0, id, account);

    char text[128] = {};
    for (int i = 0; i < 100 && L::state(text, sizeof text) != U2O_READY; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(L::state(text, sizeof text) == U2O_READY);
    CHECK(!readable(address_port, 1500));   // the Friends list only: no address
    CHECK(port_free(3658));

    CHECK(L::join_room(5, nullptr, 0, 0) != 0);
    if (!readable(address_port, 1500)) return std::printf("room port: no address was sent for the room\n"), L::close(), 1;
    CHECK(!readable(link_sock, 0));   // the room waits until the address is known
    CHECK(!port_free(3658));
    uint8_t b[64];
    sockaddr_in from{};
    int from_size = sizeof from;
    const int n = int(recvfrom(address_port, reinterpret_cast<char *>(b), sizeof b, 0, reinterpret_cast<sockaddr *>(&from), &from_size));
    CHECK(n == 13 && b[0] == 1 && b[1] == 7 && ntohs(from.sin_port) == 3658);
    const uint8_t pong[9] = {0, 0, 0, 127, 0, 0, 1, 3658 >> 8, 3658 & 0xff};
    sendto(address_port, reinterpret_cast<const char *>(pong), sizeof pong, 0, reinterpret_cast<const sockaddr *>(&from), sizeof from);
    CHECK(request(cmd, id) && cmd == 15);

    L::close();
    closesocket(link_sock);
    closesocket(listener);
    closesocket(address_port);
    std::printf("room port: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
