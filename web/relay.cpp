// relay.cpp: lets the website's account page reach RPCN servers.
//
// A web page cannot open a plain TCP connection. The page opens a WebSocket here, names the RPCN server in its first
// message ("host:port"), and from then on this program only passes bytes both ways. The page ends the TLS connection
// itself (rpcn_client.cpp), so no name, password or email address can be read here, and nothing about them is logged.
//
// It must not become an open proxy, so it takes connections from the website only, reaches public IPv4 addresses and
// ports from 1024 up only, passes TLS only, and limits bytes, time and connections per visitor.
//
//   ucmr-relay [--listen 127.0.0.1:8031] [--origin https://uc-resurrected.github.io]... [--visitor-header <name>]
//              [--allow-private]
//
// It speaks plain WebSocket: a hosting service or a web server with a certificate stands in front of it (README.md).
// --visitor-header: the header in which that server names the visitor's address, for the limit per visitor (the last
// address, if it holds several).
// --allow-private: local servers are reachable too (tests only).
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// ---- the system's sockets ----
#ifdef _WIN32
using Handle = SOCKET;
constexpr Handle NO_SOCKET = INVALID_SOCKET;
static void close_handle(Handle s) { closesocket(s); }
static int wait_for(pollfd *p, size_t n, int ms) { return WSAPoll(p, ULONG(n), ms); }
static bool start_sockets() { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }
static void never_block(Handle s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
#else
using Handle = int;
constexpr Handle NO_SOCKET = -1;
static void close_handle(Handle s) { close(s); }
static int wait_for(pollfd *p, size_t n, int ms) { return poll(p, nfds_t(n), ms); }
static bool start_sockets() { signal(SIGPIPE, SIG_IGN); return true; }
static void never_block(Handle s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#endif

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::seconds;
constexpr size_t MAX_BYTES = 64 * 1024, MAX_FRAME = 32 * 1024, MAX_REQUEST = 8 * 1024;
constexpr int MAX_LINKS = 64, LINKS_PER_VISITOR = 12;
constexpr seconds VISITOR_WINDOW{600}, LINK_TIME{45}, GREETING_TIME{8};

std::vector<std::string> g_origins;
std::string g_visitor_header;
bool g_allow_private;
std::atomic<int> g_links{0};
std::mutex g_visitors_lock;
std::map<std::string, std::deque<Clock::time_point>> g_visitors;

class Socket {
public:
    explicit Socket(Handle h = NO_SOCKET) : h_(h) {}
    Socket(Socket &&o) noexcept : h_(o.h_) { o.h_ = NO_SOCKET; }
    Socket &operator=(Socket &&o) noexcept { std::swap(h_, o.h_); return *this; }
    ~Socket() { if (h_ != NO_SOCKET) close_handle(h_); }
    Handle get() const { return h_; }
    explicit operator bool() const { return h_ != NO_SOCKET; }

    // More than 0: bytes read. 0: closed, failed or too late.
    int read(void *to, size_t size, Clock::time_point until) const {
        if (!ready(POLLIN, until)) return 0;
        const int n = int(recv(h_, static_cast<char *>(to), int(size), 0));
        return n > 0 ? n : 0;
    }
    bool write(const void *from, size_t size, Clock::time_point until) const {
        const char *p = static_cast<const char *>(from);
        while (size) {
            if (!ready(POLLOUT, until)) return false;
            const int n = int(send(h_, p, int(size), 0));
            if (n <= 0) return false;
            p += n;
            size -= size_t(n);
        }
        return true;
    }
    bool ready(short what, Clock::time_point until) const {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count();
        if (left <= 0) return false;
        pollfd p{h_, what, 0};
        return wait_for(&p, 1, int(left)) > 0;
    }

private:
    Handle h_;
};

// ---- where a visitor may go ----
bool is_public(uint32_t a) {   // IPv4 address, host byte order
    static constexpr struct { uint32_t net; int bits; } closed[] = {
        {0x00000000, 8},  {0x0a000000, 8},  {0x64400000, 10}, {0x7f000000, 8},  {0xa9fe0000, 16},
        {0xac100000, 12}, {0xc0000000, 24}, {0xc0000200, 24}, {0xc0586300, 24}, {0xc0a80000, 16},
        {0xc6120000, 15}, {0xc6336400, 24}, {0xcb007100, 24}, {0xe0000000, 3}};
    for (const auto &c : closed)
        if ((a ^ c.net) >> (32 - c.bits) == 0) return false;
    return true;
}

// Connects to "host:port". On a failure the socket is empty and `why` says what to tell the visitor.
Socket link_to(const std::string &target, Clock::time_point until, std::string &why) {
    why = "That is not a server address this page can use.";
    const size_t colon = target.find(':');
    if (colon == std::string::npos || colon == 0 || target.size() > 210) return Socket();
    const std::string host = target.substr(0, colon), port = target.substr(colon + 1);
    if (host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::string::npos ||
        port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos)
        return Socket();
    const int number = std::stoi(port);
    if (number < 1024 || number > 65535) return Socket();

    addrinfo want{}, *found = nullptr;
    want.ai_family = AF_INET;
    want.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &want, &found) != 0 || !found) {
        why = "No server has that name. Check the address.";
        return Socket();
    }
    sockaddr_in address;   // the checked address is the one connected to, so the name cannot change in between
    std::memcpy(&address, found->ai_addr, sizeof address);
    freeaddrinfo(found);
    if (!g_allow_private && !is_public(ntohl(address.sin_addr.s_addr))) return Socket();

    why = "The server does not answer. Check its address, or try again later.";
    Socket s(socket(AF_INET, SOCK_STREAM, 0));
    if (!s) return Socket();
    never_block(s.get());
    connect(s.get(), reinterpret_cast<sockaddr *>(&address), sizeof address);
    const auto limit = std::min(until, Clock::now() + seconds(10));
    int error = 0;
    socklen_t size = sizeof error;
    if (!s.ready(POLLOUT, limit) ||
        getsockopt(s.get(), SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &size) != 0 || error)
        return Socket();
    return s;
}

// ---- HTTP and WebSocket ----
std::string header(const std::string &request, std::string_view name) {   // the last header of that name
    std::string value;
    for (size_t line = request.find("\r\n"); line != std::string::npos; line = request.find("\r\n", line + 2)) {
        const size_t start = line + 2, colon = request.find(':', start), end = request.find("\r\n", start);
        if (colon == std::string::npos || end == std::string::npos || colon > end || colon - start != name.size()) continue;
        bool same = true;
        for (size_t i = 0; i < name.size() && same; i++) same = std::tolower(uint8_t(request[start + i])) == name[i];
        if (!same) continue;
        const size_t from = request.find_first_not_of(' ', colon + 1);
        value = from < end ? request.substr(from, end - from) : "";
    }
    return value;
}

std::array<uint8_t, 21> sha1(std::string text) {   // (WebSocket's handshake asks for it; nothing is kept secret by it)
    uint32_t h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    const uint64_t bits = text.size() * 8;
    text += char(0x80);
    while (text.size() % 64 != 56) text += char(0);
    for (int shift = 56; shift >= 0; shift -= 8) text += char(bits >> shift);
    for (size_t block = 0; block < text.size(); block += 64) {
        uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            const uint8_t *p = reinterpret_cast<const uint8_t *>(text.data()) + block + i * 4;
            w[i] = i < 16 ? uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]
                          : std::rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
            const uint32_t f = i < 20   ? (b & c | ~b & d) + 0x5a827999
                               : i < 40 ? (b ^ c ^ d) + 0x6ed9eba1
                               : i < 60 ? (b & c | b & d | c & d) + 0x8f1bbcdc
                                        : (b ^ c ^ d) + 0xca62c1d6;
            const uint32_t next = std::rotl(a, 5) + f + e + w[i];
            e = d;
            d = c;
            c = std::rotl(b, 30);
            b = a;
            a = next;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
    }
    std::array<uint8_t, 21> out{};   // 20 bytes, and a zero that rounds them up for base64
    for (int i = 0; i < 20; i++) out[size_t(i)] = uint8_t(h[i / 4] >> (24 - i % 4 * 8));
    return out;
}

std::string accept_key(const std::string &key) {   // RFC 6455, 4.2.2
    const auto h = sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < 21; i += 3) {
        const uint32_t v = uint32_t(h[i]) << 16 | uint32_t(h[i + 1]) << 8 | h[i + 2];
        for (int shift = 18; shift >= 0; shift -= 6) out += digits[v >> shift & 63];
    }
    out.back() = '=';   // 20 bytes: the last three hold two
    return out;
}

enum : uint8_t { CONTINUED = 0, TEXT = 1, BINARY = 2, CLOSE = 8, PING = 9, PONG = 10 };

class WebSocket {
public:
    WebSocket(const Socket &s, Clock::time_point until) : s_(s), until_(until) {}

    bool send(uint8_t kind, const void *data, size_t size) const {
        std::string f;
        f += char(0x80 | kind);
        if (size < 126) {
            f += char(size);
        } else {
            f += char(126);
            f += char(size >> 8);
            f += char(size);
        }
        f.append(static_cast<const char *>(data), size);
        return s_.write(f.data(), f.size(), until_);
    }
    // One frame with data in it; pings are answered on the way. False: the visitor left or broke the protocol.
    bool receive(std::string &data) const {
        for (;;) {
            uint8_t h[8];
            if (!exactly(h, 2)) return false;
            const uint8_t kind = h[0] & 15;
            size_t size = h[1] & 127;
            if (!(h[1] & 128) || size == 127) return false;   // a browser masks its frames; none here is that long
            if (size == 126) {
                if (!exactly(h, 2)) return false;
                size = size_t(h[0]) << 8 | h[1];
            }
            uint8_t mask[4];
            if (size > MAX_FRAME || !exactly(mask, 4)) return false;
            data.resize(size);
            if (size && !exactly(data.data(), size)) return false;
            for (size_t i = 0; i < size; i++) data[i] = char(uint8_t(data[i]) ^ mask[i & 3]);
            if (kind == CLOSE) return false;
            if (kind == PING && (size > 125 || !send(PONG, data.data(), size))) return false;
            if (kind <= BINARY && size) return true;
        }
    }

private:
    bool exactly(void *to, size_t size) const {
        for (size_t at = 0; at < size;) {
            const int n = s_.read(static_cast<char *>(to) + at, size - at, until_);
            if (!n) return false;
            at += size_t(n);
        }
        return true;
    }
    const Socket &s_;
    Clock::time_point until_;
};

// ---- visitors ----
std::string visitor_of(const std::string &request, const std::string &peer) {
    std::string who = peer;
    if (!g_visitor_header.empty()) {
        const std::string list = header(request, g_visitor_header);
        if (!list.empty()) who = list.substr(list.find_last_of(", ") + 1);
        static std::once_flag once;   // without the header all visitors share one limit: the log tells
        std::call_once(once, [&] {
            std::printf("ucmr-relay: %s %s\n", g_visitor_header.c_str(), list.empty() ? "is missing" : "names the visitors");
            std::fflush(stdout);
        });
    }
    in6_addr a;
    if (who.find(':') != std::string::npos && inet_pton(AF_INET6, who.c_str(), &a) == 1)
        who.assign(reinterpret_cast<const char *>(&a), 8);   // one household has a whole /64
    return who;
}
bool may_link(const std::string &who) {
    const auto now = Clock::now();
    std::lock_guard<std::mutex> l(g_visitors_lock);
    for (auto it = g_visitors.begin(); it != g_visitors.end();) {
        auto &times = it->second;
        while (!times.empty() && now - times.front() > VISITOR_WINDOW) times.pop_front();
        it = times.empty() ? g_visitors.erase(it) : std::next(it);
    }
    auto &times = g_visitors[who];
    if (times.size() >= LINKS_PER_VISITOR) return false;
    times.push_back(now);
    return true;
}

// Bytes both ways, until one side ends or a limit is reached. Only a TLS connection gets through.
void pass(const Socket &visitor, const WebSocket &page, const Socket &server, Clock::time_point until) {
    size_t to_server = 0, to_page = 0;
    std::string data;
    std::vector<char> buffer(16 * 1024);
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count();
        pollfd p[2] = {{visitor.get(), POLLIN, 0}, {server.get(), POLLIN, 0}};
        if (left <= 0 || wait_for(p, 2, int(left)) <= 0) return;
        if (p[0].revents) {
            if (!page.receive(data)) return;
            if (!to_server && data[0] != 0x16) return;   // a TLS handshake starts with 22
            if ((to_server += data.size()) > MAX_BYTES || !server.write(data.data(), data.size(), until)) return;
        }
        if (p[1].revents) {
            const int n = server.read(buffer.data(), buffer.size(), until);
            if (!n || (!to_page && buffer[0] != 0x16 && buffer[0] != 0x15)) return;   // (21: a TLS alert)
            if ((to_page += size_t(n)) > MAX_BYTES || !page.send(BINARY, buffer.data(), size_t(n))) return;
        }
    }
}

void serve(const Socket &visitor, const std::string &peer) {
    never_block(visitor.get());   // every wait below has an end
    const auto greeting = Clock::now() + GREETING_TIME;
    std::string request;
    char part[1024];
    while (request.find("\r\n\r\n") == std::string::npos) {   // the page sends nothing more before the answer
        const int n = visitor.read(part, sizeof part, greeting);
        if (!n || request.size() + size_t(n) > MAX_REQUEST) return;
        request.append(part, size_t(n));
    }
    auto answer = [&](const char *status, const char *text) {
        const std::string a = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: text/plain\r\nContent-Length: " +
                              std::to_string(std::strlen(text)) + "\r\nConnection: close\r\n\r\n" + text;
        visitor.write(a.data(), a.size(), greeting);
    };
    const std::string key = header(request, "sec-websocket-key"), origin = header(request, "origin");
    if (key.empty()) return answer("200 OK", "UCMR relay: running\n");
    bool known = false;
    for (const auto &o : g_origins) known = known || o == origin;
    if (!known) return answer("403 Forbidden", "This relay serves the UCMR website only.\n");
    const std::string hello = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                              "Sec-WebSocket-Accept: " + accept_key(key) + "\r\n\r\n";
    if (!visitor.write(hello.data(), hello.size(), greeting)) return;

    const auto until = Clock::now() + LINK_TIME;
    const WebSocket page(visitor, until);
    std::string target, why;
    if (!page.receive(target)) return;
    Socket server;
    if (!may_link(visitor_of(request, peer))) why = "Too many tries. Wait ten minutes, then try again.";
    else server = link_to(target, until, why);
    if (server) {
        if (page.send(TEXT, "ok", 2)) pass(visitor, page, server, until);
    } else {
        page.send(TEXT, why.data(), why.size());
    }
    page.send(CLOSE, "\x03\xe8", 2);   // 1000: done
}

}  // namespace

int main(int argc, char **argv) {
    std::string listen_at = "127.0.0.1:8031";
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--listen" && i + 1 < argc) listen_at = argv[++i];
        else if (a == "--origin" && i + 1 < argc) g_origins.push_back(argv[++i]);
        else if (a == "--visitor-header" && i + 1 < argc) {
            for (const char c : std::string(argv[++i])) g_visitor_header += char(std::tolower(uint8_t(c)));
        }
        else if (a == "--allow-private") g_allow_private = true;
        else {
            std::fprintf(stderr, "usage: ucmr-relay [--listen 127.0.0.1:8031] [--origin https://...]... [--visitor-header <name>]\n");
            return 2;
        }
    }
    if (g_origins.empty()) g_origins.push_back("https://uc-resurrected.github.io");
    const size_t colon = listen_at.rfind(':');
    sockaddr_in here{};
    here.sin_family = AF_INET;
    if (!start_sockets() || colon == std::string::npos ||
        inet_pton(AF_INET, listen_at.substr(0, colon).c_str(), &here.sin_addr) != 1) {
        std::fprintf(stderr, "ucmr-relay: cannot use the address %s\n", listen_at.c_str());
        return 2;
    }
    here.sin_port = htons(uint16_t(std::strtoul(listen_at.c_str() + colon + 1, nullptr, 10)));
    Socket door(socket(AF_INET, SOCK_STREAM, 0));
#ifndef _WIN32   // (on Windows this option would let a second program take the same port)
    const int on = 1;
    setsockopt(door.get(), SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#endif
    if (bind(door.get(), reinterpret_cast<sockaddr *>(&here), sizeof here) != 0 || listen(door.get(), 64) != 0) {
        std::fprintf(stderr, "ucmr-relay: %s is in use\n", listen_at.c_str());
        return 1;
    }
    std::printf("ucmr-relay: listening on %s\n", listen_at.c_str());
    std::fflush(stdout);
    for (;;) {
        sockaddr_in from{};
        socklen_t size = sizeof from;
        Socket visitor(accept(door.get(), reinterpret_cast<sockaddr *>(&from), &size));
        if (!visitor) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        if (g_links >= MAX_LINKS) continue;   // full: this one is closed
        char peer[INET_ADDRSTRLEN] = "";
        inet_ntop(AF_INET, &from.sin_addr, peer, sizeof peer);
        g_links++;
        try {
            std::thread([v = std::move(visitor), who = std::string(peer)] {
                try { serve(v, who); } catch (const std::exception &) {}
                g_links--;
            }).detach();
        } catch (const std::exception &) {
            g_links--;
        }
    }
}
