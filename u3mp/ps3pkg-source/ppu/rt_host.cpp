// rt_host.cpp - the host (PC) implementation of rt.h, for the layer's unit tests: Windows (Winsock) or Linux / macOS
// (POSIX) sockets, std files and threads. "Game memory" is one block at PS3 addresses 0x10000000..0x14000000; our
// heap (rt::alloc) lives inside it too, so rt::addr() works for everything the layer hands to the game.
// Test controls: test/host_rt.h. Not part of the PS3 build (build_ppu.sh skips this file).
#include "rt.h"
#include "test/host_rt.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mstcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
typedef int socklen_t;
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

constexpr uint32_t BASE = 0x10000000, MEM_SIZE = 64u << 20, GAME_PART = 32u << 20;
uint8_t *g_mem;
std::mutex g_m;
uint32_t g_gnext = 16;   // bump pointer of the game part (0 stays unused)
std::map<uint32_t, rt_host::Fn> g_opds, g_imports, g_origs;
std::map<uint32_t, uint32_t> g_orig_calls;
std::vector<rt::FrameFn> g_frames;
rt::Config g_cfg;
std::string g_usrdir = ".";
bool g_quiet;
thread_local int t_errno;

// heap: first fit over blocks {u64 size, u64 used} in the second half of the block
struct Blk { uint64_t size, used; };
uint8_t *g_heap;
size_t g_in_use, g_peak;

void heap_init() {
    g_heap = g_mem + GAME_PART;
    Blk *b = (Blk *)g_heap;
    b->size = MEM_SIZE - GAME_PART - sizeof(Blk);
    b->used = 0;
}

int map_errno(int e) {
#ifdef _WIN32
    switch (e) {
    case WSAEWOULDBLOCK: return 35;
    case WSAEINPROGRESS: return 36;
    case WSAEALREADY: return 37;
    case WSAEMSGSIZE: return 40;
    case WSAEADDRINUSE: return 48;
    case WSAECONNRESET: return 54;
    case WSAEISCONN: return 56;
    case WSAENOTCONN: return 57;
    case WSAETIMEDOUT: return 60;
    case WSAECONNREFUSED: return 61;
    default: return e;
    }
#else
    if (e == EAGAIN || e == EWOULDBLOCK) return 35;
    switch (e) {
    case EINPROGRESS: return 36;
    case EALREADY: return 37;
    case EMSGSIZE: return 40;
    case EADDRINUSE: return 48;
    case ECONNRESET: return 54;
    case EISCONN: return 56;
    case ENOTCONN: return 57;
    case ETIMEDOUT: return 60;
    case ECONNREFUSED: return 61;
    default: return e;
    }
#endif
}
int sock_fail() {
#ifdef _WIN32
    t_errno = map_errno(WSAGetLastError());
#else
    t_errno = map_errno(errno);
#endif
    return -1;
}
void wsa() {
#ifdef _WIN32
    static std::once_flag f;
    std::call_once(f, [] { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); });
#endif
}
sockaddr_in to_sa(const rt::SockAddr &a) {
    sockaddr_in s{};
    s.sin_family = AF_INET;
    s.sin_addr.s_addr = htonl(a.ip);
    s.sin_port = htons(a.port);
    return s;
}

}  // namespace

// ============================================================================================ test controls
namespace rt_host {
void init(uint32_t game, const char *title_id, const char *usrdir) {
    g_mem = (uint8_t *)calloc(1, MEM_SIZE);
    heap_init();
    g_cfg.game = game;
    snprintf(g_cfg.title_id, sizeof g_cfg.title_id, "%s", title_id);
    snprintf(g_cfg.build, sizeof g_cfg.build, "%s", "000000000000");
    snprintf(g_cfg.layer_version, sizeof g_cfg.layer_version, "%s", "host-test");
    g_usrdir = usrdir;
    wsa();
}
uint32_t galloc(uint32_t n) {
    std::lock_guard<std::mutex> l(g_m);
    uint32_t a = (g_gnext + 15) & ~15u;
    g_gnext = a + n;
    if (g_gnext > GAME_PART) { fprintf(stderr, "host rt: game memory full\n"); abort(); }
    memset(g_mem + a, 0, n);
    return BASE + a;
}
uint8_t *gptr(uint32_t a) { return (uint8_t *)rt::ptr(a); }
uint32_t make_opd(Fn fn) {
    uint32_t a = galloc(8);
    std::lock_guard<std::mutex> l(g_m);
    g_opds[a] = fn;
    return a;
}
void set_import(uint32_t nid, Fn fn) { std::lock_guard<std::mutex> l(g_m); g_imports[nid] = fn; }
void set_orig(uint32_t nid, Fn fn) { std::lock_guard<std::mutex> l(g_m); g_origs[nid] = fn; }
uint32_t orig_calls(uint32_t nid) { std::lock_guard<std::mutex> l(g_m); return g_orig_calls[nid]; }
void run_frame() {
    std::vector<rt::FrameFn> f;
    { std::lock_guard<std::mutex> l(g_m); f = g_frames; }
    for (auto fn : f) fn();
}
size_t heap_in_use() { std::lock_guard<std::mutex> l(g_m); return g_in_use; }
size_t heap_peak() { std::lock_guard<std::mutex> l(g_m); return g_peak; }
void quiet(bool q) { g_quiet = q; }
}  // namespace rt_host

// ============================================================================================ rt
namespace rt {

uint32_t addr(const void *p) {
    const uint8_t *b = (const uint8_t *)p;
    if (!p) return 0;
    if (b < g_mem || b >= g_mem + MEM_SIZE) { fprintf(stderr, "host rt: addr() of a pointer outside test memory\n"); return 0; }
    return BASE + (uint32_t)(b - g_mem);
}
void *ptr(uint32_t a) {
    if (a < BASE || a >= BASE + MEM_SIZE) return nullptr;
    return g_mem + (a - BASE);
}

size_t str_len(const char *s) { return strlen(s); }
int str_cmp(const char *a, const char *b) { return strcmp(a, b); }
int str_ncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }
void str_copy(char *d, size_t cap, const char *s) {
    if (!cap) return;
    size_t n = strlen(s);
    if (n >= cap) n = cap - 1;
    memcpy(d, s, n);
    d[n] = 0;
}
void mem_copy(void *d, const void *s, size_t n) { memmove(d, s, n); }
void mem_set(void *d, int v, size_t n) { memset(d, v, n); }
int mem_cmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

int vsnprintf(char *out, size_t cap, const char *fmt, va_list ap) { return ::vsnprintf(out, cap, fmt, ap); }
int snprintf(char *out, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = ::vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    return r;
}
void log(const char *fmt, ...) {
    if (g_quiet) return;
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    ::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    printf("  [log] %s\n", b);
    fflush(stdout);
}

void *alloc(size_t n) {
    if (!n) n = 1;
    n = (n + 15) & ~(size_t)15;
    std::lock_guard<std::mutex> l(g_m);
    uint8_t *p = g_heap, *e = g_mem + MEM_SIZE;
    while (p < e) {
        Blk *b = (Blk *)p;
        if (!b->used) {   // join the free blocks that follow
            for (;;) {
                uint8_t *q = p + sizeof(Blk) + b->size;
                if (q >= e || ((Blk *)q)->used) break;
                b->size += sizeof(Blk) + ((Blk *)q)->size;
            }
            if (b->size >= n) {
                if (b->size >= n + sizeof(Blk) + 16) {
                    Blk *r = (Blk *)(p + sizeof(Blk) + n);
                    r->size = b->size - n - sizeof(Blk);
                    r->used = 0;
                    b->size = n;
                }
                b->used = 1;
                g_in_use += b->size;
                if (g_in_use > g_peak) g_peak = g_in_use;
                return p + sizeof(Blk);
            }
        }
        p += sizeof(Blk) + b->size;
    }
    return nullptr;
}
void *alloc_zero(size_t n) {
    void *p = alloc(n);
    if (p) memset(p, 0, n);
    return p;
}
void release(void *p) {
    if (!p) return;
    std::lock_guard<std::mutex> l(g_m);
    Blk *b = (Blk *)((uint8_t *)p - sizeof(Blk));
    b->used = 0;
    g_in_use -= b->size;
}

uint64_t now_us() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}
uint64_t unix_time_us() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}
void sleep_us(uint32_t us) { std::this_thread::sleep_for(std::chrono::microseconds(us)); }
bool random_bytes(void *out, size_t n) {
    std::random_device rd;   // the OS generator
    uint8_t *o = (uint8_t *)out;
    for (size_t i = 0; i < n; i++) o[i] = (uint8_t)rd();
    return true;
}

void Lock::lock() {
    while (__atomic_exchange_n(&word, 1u, __ATOMIC_ACQUIRE)) std::this_thread::yield();
}
void Lock::unlock() { __atomic_store_n(&word, 0u, __ATOMIC_RELEASE); }
bool Lock::try_lock() { return !__atomic_exchange_n(&word, 1u, __ATOMIC_ACQUIRE); }

bool thread_start(void (*fn)(void *), void *arg, const char *, uint32_t, int) {
    std::thread(fn, arg).detach();
    return true;
}

// ---- sockets
int net_socket(int type) {
    wsa();
    int st = type == NET_SOCK_STREAM ? SOCK_STREAM : SOCK_DGRAM;
#ifdef _WIN32
    SOCKET s = socket(AF_INET, st, 0);
    if (s == INVALID_SOCKET) return sock_fail();
    if (st == SOCK_DGRAM) {   // an ICMP "port unreachable" must not break recvfrom
        BOOL no = FALSE;
        DWORD r = 0;
        WSAIoctl(s, SIO_UDP_CONNRESET, &no, sizeof no, nullptr, 0, &r, nullptr, nullptr);
    }
    return (int)s;
#else
    int s = socket(AF_INET, st, 0);
    return s < 0 ? sock_fail() : s;
#endif
}
int net_nonblock(int s) {
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket((SOCKET)s, FIONBIO, &on) == 0 ? 0 : sock_fail();
#else
    int f = fcntl(s, F_GETFL, 0);
    return fcntl(s, F_SETFL, f | O_NONBLOCK) == 0 ? 0 : sock_fail();
#endif
}
int net_setopt_int(int s, int level, int opt, int value) {
    int lv = level == 0xffff ? SOL_SOCKET : level;
    int o = opt;
    if (level == 0xffff) {
        if (opt == 0x1100) return value ? net_nonblock(s) : 0;
        if (opt == 0x1002) o = SO_RCVBUF;
        else if (opt == 0x1001) o = SO_SNDBUF;
        else if (opt == 4) o = SO_REUSEADDR;
    }
    return setsockopt(s, lv, o, (const char *)&value, sizeof value) == 0 ? 0 : sock_fail();
}
int net_bind(int s, const SockAddr &a) {
    sockaddr_in sa = to_sa(a);
    return bind(s, (sockaddr *)&sa, sizeof sa) == 0 ? 0 : sock_fail();
}
int net_connect(int s, const SockAddr &a) {
    sockaddr_in sa = to_sa(a);
    if (connect(s, (sockaddr *)&sa, sizeof sa) == 0) return 0;
    sock_fail();
    if (t_errno == 35) t_errno = 36;   // Winsock's WSAEWOULDBLOCK for a connect in progress
    return -1;
}
int net_send(int s, const void *d, uint32_t n) {
    int r = (int)send(s, (const char *)d, (int)n, 0);
    return r < 0 ? sock_fail() : r;
}
int net_recv(int s, void *d, uint32_t n) {
    int r = (int)recv(s, (char *)d, (int)n, 0);
    return r < 0 ? sock_fail() : r;
}
int net_sendto(int s, const void *d, uint32_t n, const SockAddr &to) {
    sockaddr_in sa = to_sa(to);
    int r = (int)sendto(s, (const char *)d, (int)n, 0, (sockaddr *)&sa, sizeof sa);
    return r < 0 ? sock_fail() : r;
}
int net_recvfrom(int s, void *d, uint32_t n, SockAddr *from) {
    sockaddr_in sa{};
    socklen_t l = sizeof sa;
    int r = (int)recvfrom(s, (char *)d, (int)n, 0, (sockaddr *)&sa, &l);
    if (r < 0) return sock_fail();
    if (from) { from->ip = ntohl(sa.sin_addr.s_addr); from->port = ntohs(sa.sin_port); }
    return r;
}
int net_getsockname(int s, SockAddr *a) {
    sockaddr_in sa{};
    socklen_t l = sizeof sa;
    if (getsockname(s, (sockaddr *)&sa, &l) != 0) return sock_fail();
    a->ip = ntohl(sa.sin_addr.s_addr);
    a->port = ntohs(sa.sin_port);
    return 0;
}
int net_poll(PollFd *fds, int n, int timeout_ms) {
#ifdef _WIN32
    std::vector<WSAPOLLFD> p((size_t)n);
#else
    std::vector<pollfd> p((size_t)n);
#endif
    for (int i = 0; i < n; i++) {
        p[i].fd = fds[i].fd;
        p[i].events = (short)(((fds[i].events & 1) ? POLLRDNORM : 0) | ((fds[i].events & 4) ? POLLWRNORM : 0));
        p[i].revents = 0;
    }
#ifdef _WIN32
    int r = WSAPoll(p.data(), (ULONG)n, timeout_ms);
#else
    int r = poll(p.data(), (nfds_t)n, timeout_ms);
#endif
    if (r < 0) return sock_fail();
    for (int i = 0; i < n; i++) {
        short e = p[i].revents;
        fds[i].revents = (int16_t)(((e & (POLLRDNORM | POLLRDBAND | POLLIN)) ? 1 : 0) | ((e & POLLWRNORM) ? 4 : 0) |
                                   ((e & POLLERR) ? 8 : 0) | ((e & POLLHUP) ? 0x10 : 0));
    }
    return r;
}
int net_close(int s) {
#ifdef _WIN32
    return closesocket((SOCKET)s) == 0 ? 0 : sock_fail();
#else
    return close(s) == 0 ? 0 : sock_fail();
#endif
}
int net_errno() { return t_errno; }
bool net_resolve(const char *host, uint32_t *ip) {
    wsa();
    in_addr a{};
    if (inet_pton(AF_INET, host, &a) == 1) { *ip = ntohl(a.s_addr); return true; }
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) return false;
    *ip = ntohl(((sockaddr_in *)res->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(res);
    return true;
}
bool net_local_ip(uint32_t *ip) {
    int s = net_socket(NET_SOCK_DGRAM);
    *ip = 0x7f000001;
    if (s < 0) return false;
    SockAddr a;
    a.ip = 0xc0000201;   // 192.0.2.1 (TEST-NET-1): connect only picks the route, nothing is sent
    a.port = 9;
    SockAddr me;
    if (net_connect(s, a) == 0 && net_getsockname(s, &me) == 0 && me.ip) *ip = me.ip;
    net_close(s);
    return true;
}

// ---- files (the console's disk is a folder of the test's)
static std::string on_disk(const char *path) {
    return strncmp(path, "/dev_hdd0/", 10) ? path : g_usrdir + "/disk/" + (path + 10);
}
int32_t file_read(const char *path, void *buf, uint32_t cap) {
    std::ifstream f(on_disk(path), std::ios::binary);
    if (!f) return -1;
    f.read((char *)buf, cap);
    return (int32_t)f.gcount();
}
bool file_write(const char *path, const void *d, uint32_t n) {
    std::ofstream f(on_disk(path), std::ios::binary | std::ios::trunc);
    return f && f.write((const char *)d, n);
}
bool file_append(const char *path, const void *d, uint32_t n) {
    std::ofstream f(on_disk(path), std::ios::binary | std::ios::app);
    return f && f.write((const char *)d, n);
}
bool dir_make(const char *path) {
    std::error_code e;
    std::filesystem::create_directories(on_disk(path), e);
    return !e;
}
int32_t file_read_at(const char *path, uint64_t at, void *buf, uint32_t cap) {
    std::ifstream f(on_disk(path), std::ios::binary);
    if (!f) return -1;
    f.seekg((std::streamoff)at);
    f.read((char *)buf, cap);
    return (int32_t)f.gcount();
}
bool file_stat(const char *path, uint64_t *size, int64_t *changed) {
    std::error_code e;
    *size = std::filesystem::file_size(on_disk(path), e);
    if (e) return false;
    const auto age = std::filesystem::file_time_type::clock::now() - std::filesystem::last_write_time(on_disk(path), e);
    *changed = std::chrono::duration_cast<std::chrono::seconds>((std::chrono::system_clock::now() - age).time_since_epoch()).count();
    return !e;
}

const Config &config() { return g_cfg; }
const char *usrdir() { return g_usrdir.c_str(); }

// ---- calls
uint64_t call_opd(uint32_t opd, const uint64_t *args, int n) {
    rt_host::Fn fn = nullptr;
    { std::lock_guard<std::mutex> l(g_m); auto it = g_opds.find(opd); if (it != g_opds.end()) fn = it->second; }
    if (!fn) { fprintf(stderr, "host rt: call of unknown OPD 0x%08x\n", opd); return 0; }
    return fn(args, n);
}
uint64_t call_import_v(uint32_t nid, const uint64_t *args, int n) {
    rt_host::Fn fn = nullptr;
    { std::lock_guard<std::mutex> l(g_m); auto it = g_imports.find(nid); if (it != g_imports.end()) fn = it->second; }
    return fn ? fn(args, n) : 0x8001000Eull;
}
bool has_import(uint32_t nid) { std::lock_guard<std::mutex> l(g_m); return g_imports.count(nid) != 0; }
uint64_t syscall_v(uint32_t, const uint64_t *, int) { return (uint64_t)(int64_t)-1; }
uint64_t orig_v(uint32_t nid, const uint64_t *args, int n) {
    rt_host::Fn fn = nullptr;
    {
        std::lock_guard<std::mutex> l(g_m);
        g_orig_calls[nid]++;
        auto it = g_origs.find(nid);
        if (it != g_origs.end()) fn = it->second;
    }
    return fn ? fn(args, n) : 0x0ddba11u;
}
void on_frame(FrameFn fn) { std::lock_guard<std::mutex> l(g_m); g_frames.push_back(fn); }
void memory_note() {}   // the PS3's free memory: nothing to note on the PC

}  // namespace rt
