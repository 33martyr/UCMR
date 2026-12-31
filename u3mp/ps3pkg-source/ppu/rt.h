// rt.h - runtime of the PS3 network layer ("ps3net").
//
// Our code is 64-bit PowerPC (clang --target=powerpc64-unknown-none-elf -mabi=elfv2, freestanding; see glue.cpp for
// why not 32-bit: the PPU always runs in 64-bit mode) running inside a 64-bit PS3 game. Pointers and size_t are 64-bit
// in our code, as in the host build; game / system addresses are 32-bit values (uint32_t + rt::ptr / rt::addr). Everything that touches the game or the system goes through this header: the glue that enters our code from
// a hooked import, calls into game code (OPDs) and imports, the real sys_net sockets, files, time, memory, threads.
// Freestanding: only <stdint.h>, <stddef.h>, <stdarg.h>. No exceptions, no RTTI, no static constructors that need
// a runtime (plain constant initialisers only), no floating point in the runtime itself.
//
// The same header has a host implementation (rt_host.cpp, Windows / Linux sockets and files) so protocol code can be
// unit-tested on a PC. Code above rt never assumes the host byte order: wire formats use the explicit helpers below.
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

namespace rt {

// ---------------------------------------------------------------- bytes
inline uint16_t get_be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
inline uint32_t get_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
inline uint64_t get_be64(const uint8_t *p) { return (uint64_t)get_be32(p) << 32 | get_be32(p + 4); }
inline uint16_t get_le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
inline uint32_t get_le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
inline uint64_t get_le64(const uint8_t *p) { return get_le32(p) | (uint64_t)get_le32(p + 4) << 32; }
inline void put_be16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = (uint8_t)v; }
inline void put_be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }
inline void put_be64(uint8_t *p, uint64_t v) { put_be32(p, (uint32_t)(v >> 32)); put_be32(p + 4, (uint32_t)v); }
inline void put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = v >> 8; }
inline void put_le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
inline void put_le64(uint8_t *p, uint64_t v) { put_le32(p, (uint32_t)v); put_le32(p + 4, (uint32_t)(v >> 32)); }

// Game memory is big-endian. On the PS3 these are plain loads / stores; on the host test build they swap.
// Use them for every field of a game / system structure (SceNpId, event data, sockaddr...).
uint32_t addr(const void *p);     // our pointer as a 32-bit PS3 address (identity on the PS3)
void *ptr(uint32_t a);            // a PS3 address as our pointer (identity on the PS3; host: test memory)

// ---------------------------------------------------------------- strings / memory (also provided as the C symbols
// memcpy, memmove, memset, memcmp, strlen that clang emits calls to)
size_t str_len(const char *s);
int str_cmp(const char *a, const char *b);
int str_ncmp(const char *a, const char *b, size_t n);
void str_copy(char *dst, size_t cap, const char *src);   // always terminates
void mem_copy(void *d, const void *s, size_t n);
void mem_set(void *d, int v, size_t n);
int mem_cmp(const void *a, const void *b, size_t n);

// ---------------------------------------------------------------- log
// printf subset: %d %i %u %x %X %o %s %c %p %% with flags '-' '0', width, precision for %s, lengths hh h l ll z.
int vsnprintf(char *out, size_t cap, const char *fmt, va_list ap);
int snprintf(char *out, size_t cap, const char *fmt, ...);
// One line to the TTY (RPCS3 TTY.log, a debug console) and appended to USRDIR/ucmr/ps3net.log (a newline is added).
void log(const char *fmt, ...);

// ---------------------------------------------------------------- memory: our own heap inside our bss, thread-safe
void *alloc(size_t n);            // 16-byte aligned; nullptr when full (never aborts)
void *alloc_zero(size_t n);
void release(void *p);            // nullptr is fine

// ---------------------------------------------------------------- time
uint64_t now_us();                // monotonic microseconds (sys_time_get_system_time)
uint64_t unix_time_us();          // UTC wall clock, microseconds since 1970 (for tickets / network time)
void sleep_us(uint32_t us);       // sys_timer_usleep
// Random bytes from the system (lv2 sys_ss_random_number_generator; the host build: the OS generator). false when
// the system refused (the caller then relies on its own entropy).
bool random_bytes(void *out, size_t n);

// ---------------------------------------------------------------- locks and threads
struct Lock {                     // spin lock (lwarx / stwcx.), yields while waiting; not recursive
    volatile uint32_t word = 0;
    void lock();
    void unlock();
    bool try_lock();
};
struct Guard {
    Lock &l;
    explicit Guard(Lock &x) : l(x) { l.lock(); }
    ~Guard() { l.unlock(); }
    Guard(const Guard &) = delete;
    Guard &operator=(const Guard &) = delete;
};
// A PPU thread (sys_ppu_thread_create through the game's import) that runs fn(arg) and exits when it returns.
bool thread_start(void (*fn)(void *), void *arg, const char *name, uint32_t stack_bytes = 64 * 1024, int prio = 1500);

// ---------------------------------------------------------------- sockets: ALWAYS the game's real sys_net imports
// (never our own P2P hooks). Values as on the PS3: AF_INET 2; SOCK_STREAM 1, SOCK_DGRAM 2, SOCK_DGRAM_P2P 6,
// SOCK_STREAM_P2P 10; SOL_SOCKET 0xffff; SO_NBIO 0x1100 (non-blocking), SO_REUSEADDR 4, SO_RCVBUF 0x1002,
// SO_SNDBUF 0x1001; IPPROTO_TCP 6, TCP_NODELAY 1; MSG_DONTWAIT 0x80. Errors return -1 and set net_errno():
// EWOULDBLOCK / EAGAIN 35, EINPROGRESS 36, EALREADY 37, EISCONN 56, ECONNRESET 54, ENOTCONN 57, ETIMEDOUT 60.
enum : int { NET_AF_INET = 2, NET_SOCK_STREAM = 1, NET_SOCK_DGRAM = 2, NET_SOCK_DGRAM_P2P = 6, NET_SOCK_STREAM_P2P = 10 };
enum : int { NET_EWOULDBLOCK = 35, NET_EINPROGRESS = 36, NET_EALREADY = 37, NET_EISCONN = 56 };
struct SockAddr {                 // our host-order view; the runtime converts to / from the PS3 sockaddr_in
    uint32_t ip = 0;              // host order, e.g. 0x7f000001
    uint16_t port = 0;            // host order
};
struct PollFd { int fd; int16_t events; int16_t revents; };   // POLLIN 1, POLLOUT 4, POLLERR 8, POLLHUP 0x10
int net_socket(int type);                                     // AF_INET; returns fd or -1
int net_nonblock(int s);                                      // SO_NBIO = 1
int net_setopt_int(int s, int level, int opt, int value);
int net_bind(int s, const SockAddr &a);
int net_connect(int s, const SockAddr &a);
int net_send(int s, const void *d, uint32_t n);
int net_recv(int s, void *d, uint32_t n);
int net_sendto(int s, const void *d, uint32_t n, const SockAddr &to);
int net_recvfrom(int s, void *d, uint32_t n, SockAddr *from);
int net_getsockname(int s, SockAddr *a);
int net_poll(PollFd *fds, int n, int timeout_ms);
int net_close(int s);
int net_errno();
bool net_resolve(const char *host, uint32_t *ip);             // dotted quad or DNS name; ip in host order
bool net_local_ip(uint32_t *ip);                              // the console's LAN IPv4 (cellNetCtlGetInfo), host order

// ---------------------------------------------------------------- files (cellFs through the game's imports)
int32_t file_read(const char *path, void *buf, uint32_t cap); // bytes read, -1 if missing
bool file_write(const char *path, const void *d, uint32_t n); // create / truncate
bool file_append(const char *path, const void *d, uint32_t n);
bool dir_make(const char *path);
int32_t file_read_at(const char *path, uint64_t at, void *buf, uint32_t cap);   // from an offset on; -1 if missing
bool file_stat(const char *path, uint64_t *size, int64_t *changed);             // changed: seconds since 1970

// ---------------------------------------------------------------- the package's settings (written by the maker into
// our data segment before the ELF is saved; read-only at run time)
// What ppu/page.cpp needs of Uncharted 3's menu: the list source table entry it answers through, the game's TOC, the
// menu object, the code of "show page", the allocator, "page object", "page takes its record", "widget from a widget
// record", "page takes a widget", enter / leave the memory context, that context's number, and the plain title
// object's method table.
struct MenuPage {
    uint32_t entry, toc, menu, show_page, alloc, page_init, page_record, widget_make, page_add, mem_push, mem_pop,
        mem_context, title_vt;
};
struct Config {
    uint32_t game;                // 2 or 3 (Uncharted), 4 (The Last of Us)
    char title_id[10];            // "BCES01670"
    char build[16];               // "YYYYMMDDHHMM" of the MAKE
    char layer_version[16];       // the launcher version that shipped this layer
    uint32_t prompt_table;        // the main menu prompt bar's method table (maker: find_prompt_table), 0 = none
    MenuPage page;                // the game's menu for the RPCN page (maker: find_menu_page), all 0 = none
    uint32_t help_bar;            // U2: the main menu panel's method table (maker: find_help_bar), 0 = none
};
const Config &config();
const char *usrdir();             // "/dev_hdd0/game/<title id>/USRDIR"

// ---------------------------------------------------------------- calling game / system code
// opd: the 32-bit address of a function descriptor {u32 code, u32 toc} (game callbacks are passed as these).
// Up to 8 arguments, passed in r3..r10 zero-extended unless given as uint64_t. Returns the callee's r3 (64-bit).
uint64_t call_opd(uint32_t opd, const uint64_t *args, int n);
template <typename... A> inline uint64_t call(uint32_t opd, A... a) {
    const uint64_t v[sizeof...(A) + 1] = {(uint64_t)a..., 0};
    return call_opd(opd, v, (int)sizeof...(A));
}
// The game's import with this NID (through its resolved stub slot). Returns 0x8001000E (ESRCH-like) when the game
// does not import it. Our hooks are not involved: this always reaches the real function.
uint64_t call_import_v(uint32_t nid, const uint64_t *args, int n);
template <typename... A> inline uint64_t import(uint32_t nid, A... a) {
    const uint64_t v[sizeof...(A) + 1] = {(uint64_t)a..., 0};
    return call_import_v(nid, v, (int)sizeof...(A));
}
bool has_import(uint32_t nid);
// An lv2 system call (sc) with up to 8 arguments.
uint64_t syscall_v(uint32_t num, const uint64_t *args, int n);

// ---------------------------------------------------------------- hooks
// A hooked import is a plain extern "C" function with only 32-bit parameters (r3..r10 low words) and an int32_t
// result, registered with UCMR_HOOK(nid, fn) in any .cpp. The maker points the game's stub for that NID at the glue.
// rt::orig() calls the original import with the same registers the game passed (full 64-bit values).
// A hook runs on the caller's thread; it must not block for long (the game calls most NP functions every frame).
uint64_t orig_v(uint32_t nid, const uint64_t *args, int n);
template <typename... A> inline int32_t orig(uint32_t nid, A... a) {
    const uint64_t v[sizeof...(A) + 1] = {(uint64_t)a..., 0};
    return (int32_t)orig_v(nid, v, (int)sizeof...(A));
}
// Called once per game frame on the game's main thread (from the cellSysutilCheckCallback hook, before the
// original runs): the place to deliver callbacks the PS3 delivers through sysutil (manager, basic, matching2).
typedef void (*FrameFn)();
void on_frame(FrameFn fn);        // register at init; up to 8
void memory_note();              // a line in the log when free memory reaches a new low (main thread)

}  // namespace rt

// Registers a hook. Usage (file scope): UCMR_HOOK(0xa7bff757, np_manager_get_status)
// with  extern "C" int32_t np_manager_get_status(uint32_t status_ptr) { ... }
// The macro emits a table entry in section .ucmr_hooks that the maker and the glue read. Defined in rt_hook.h.
#include "rt_hook.h"

// Layer start: called once, on the first hooked call or frame (whichever comes first), on that thread.
// Defined by the layer (np_init.cpp), not by rt.
extern "C" void ps3net_start();
