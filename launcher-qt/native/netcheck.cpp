// netcheck.cpp (in uncharted_native.dll): OVERVIEW's "community server DNS" line. The games reach the community server
// through the DNS server the player enters on the Multiplayer tab; this asks that server one question (an A record
// of the name the PS3 and PS4 games look up first) and says whether any answer came back in time. Any answer counts,
// even "no such name": it shows the server is there and reachable from this PC. One small UDP datagram, nothing kept.
//
//   un_dns_probe(ipv4, timeout_ms): 1 = it answered, 0 = no answer in time, -1 = not an IPv4 address / no socket

#include "native.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

#ifdef _WIN32
using Socket = SOCKET;
const Socket NoSocket = INVALID_SOCKET;
void close_socket(Socket s) { closesocket(s); }
bool net_start() {
    static bool started = false;
    if (!started) {
        WSADATA data;
        started = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    return started;
}
// waits until the socket can be read, up to ms; true when it can
bool readable(Socket s, int ms) {
    WSAPOLLFD p{};
    p.fd = s;
    p.events = POLLRDNORM;
    return WSAPoll(&p, 1, ms) > 0;
}
#else
using Socket = int;
const Socket NoSocket = -1;
void close_socket(Socket s) { close(s); }
bool net_start() { return true; }
bool readable(Socket s, int ms) {
    pollfd p{};
    p.fd = s;
    p.events = POLLIN;
    return poll(&p, 1, ms) > 0;
}
#endif

// a standard DNS query (one question, recursion desired) for name's A record
std::string query(const char *name, uint16_t id) {
    std::string q;
    const unsigned char header[12] = {(unsigned char)(id >> 8), (unsigned char)id, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};
    q.append((const char *)header, sizeof header);
    const char *part = name;
    while (*part) {
        const char *dot = std::strchr(part, '.');
        const size_t n = dot ? (size_t)(dot - part) : std::strlen(part);
        q.push_back((char)n);
        q.append(part, n);
        part += n + (dot ? 1 : 0);
    }
    q.push_back('\0');
    const unsigned char tail[4] = {0, 1, 0, 1};   // type A, class IN
    q.append((const char *)tail, sizeof tail);
    return q;
}

}  // namespace

extern "C" {

UN_API int un_dns_probe(const char *ipv4, int timeout_ms) {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(53);
    if (!ipv4 || inet_pton(AF_INET, ipv4, &to.sin_addr) != 1 || !net_start()) return -1;
    const Socket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == NoSocket) return -1;
    const uint16_t id = (uint16_t)(std::chrono::steady_clock::now().time_since_epoch().count() & 0xffff);
    const std::string q = query("gs.playstation.net", id);
    int answered = 0;
    if (sendto(s, q.data(), (int)q.size(), 0, (const sockaddr *)&to, sizeof to) == (int)q.size()) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        char reply[512];
        while (!answered) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
            if (left <= 0 || !readable(s, (int)left)) break;
            const int n = (int)recvfrom(s, reply, sizeof reply, 0, nullptr, nullptr);
            // a reply to this question: the same id, and the "response" bit set
            if (n >= 12 && (unsigned char)reply[0] == (id >> 8) && (unsigned char)reply[1] == (id & 0xff) && (reply[2] & 0x80))
                answered = 1;
        }
    }
    close_socket(s);
    return answered;
}

}  // extern "C"
