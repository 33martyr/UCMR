// rt.cpp - the PS3 side of rt.h: strings, printf, log, heap, time, locks, threads, sys_net sockets, cellFs files,
// calls into game / system code, rt::orig and the per-frame hook (cellSysutilCheckCallback).
// Everything that reaches the system goes through the game's own imports (the slots the maker wrote into our import
// table) or an lv2 system call; see glue.cpp for the assembly.
#include "rt.h"

extern "C" {
void *memmove(void *d, const void *s, size_t n);   // crt.cpp
void *memset(void *d, int v, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
uint64_t ucmr_call8(uint32_t opd, const uint64_t *regs9);   // r3..r10 and the ninth (stack) argument
uint64_t ucmr_sc8(uint32_t num, const uint64_t *regs8);
extern char ucmr_thread_code[];
extern rt::Config ucmr_config;
extern const rt::hook_detail::Rec __ucmr_hooks_start[], __ucmr_hooks_end[];
struct UcmrImportTable {
    uint32_t count, pad;
    struct { uint32_t nid, slot; } e[1];
};
extern UcmrImportTable ucmr_imports;
}

namespace rt {
namespace glue {
const uint64_t *hook_regs(uint32_t nid);
uint64_t hook_arg9(const uint64_t *regs);
}

namespace {
// NIDs of the imports rt itself calls (both games import them unless noted)
enum : uint32_t {
    NID_socket = 0x9c056962, NID_bind = 0xb0a59804, NID_connect = 0x64f66d35, NID_send = 0xdc751b40,
    NID_recv = 0xfba04f37, NID_sendto = 0x9647570b, NID_recvfrom = 0x1f953b9f,
    NID_getsockname = 0x13efe7f5,   // not in U2: system call 704 instead
    NID_setsockopt = 0x88f03575,
    NID_socketpoll = 0x051ee3ee,    // not in U2: system call 715 instead
    NID_socketclose = 0x6db6e8cd, NID_gethostbyname = 0x71f4c717, NID_errno_loc = 0x6005cde1,
    NID_cellNetCtlGetInfo = 0x1e585b5d,
    NID_cellFsOpen = 0x718bf5f8, NID_cellFsRead = 0x4d5ff8e2, NID_cellFsWrite = 0xecdcf2ab, NID_cellFsClose = 0x2cb51f0d,
    NID_cellFsMkdir = 0xba901fe6, NID_cellFsLseek = 0xa397d042, NID_cellFsStat = 0x7de6dced,
    NID_sys_ppu_thread_create = 0x24a1ea07, NID_sys_ppu_thread_exit = 0xaff080a4,
    NID_sys_time_get_system_time = 0x8461e528,
    NID_cellSysutilCheckCallback = 0x189a74da,
};
// lv2 system calls
enum : uint32_t {
    SC_ppu_thread_exit = 41, SC_timer_usleep = 141, SC_time_get_current_time = 145, SC_time_get_system_time = 147,
    SC_net_getsockname = 704, SC_net_poll = 715, SC_tty_write = 403, SC_ss_random_number_generator = 871,
    SC_memory_get_user_memory_size = 352,
};
const uint64_t NOT_IMPORTED = 0x8001000E;

uint32_t slot_of(uint32_t nid) {
    uint32_t lo = 0, hi = ucmr_imports.count;
    if (hi > 1024) hi = 1024;
    while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2;
        const uint32_t n = ucmr_imports.e[mid].nid;
        if (n == nid) return ucmr_imports.e[mid].slot;
        if (n < nid) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

// the function descriptor the game's loader resolved into the stub-table slot (0 when the import is missing or
// its module did not resolve)
uint32_t opd_of(uint32_t nid) {
    const uint32_t slot = slot_of(nid);
    return slot ? *(volatile const uint32_t *)ptr(slot) : 0;
}
}  // namespace

// ---------------------------------------------------------------------------------------------- addresses
uint32_t addr(const void *p) { return (uint32_t)(uintptr_t)p; }
void *ptr(uint32_t a) { return (void *)(uintptr_t)a; }

// ---------------------------------------------------------------------------------------------- strings / memory
size_t str_len(const char *s) { return strlen(s); }
int str_cmp(const char *a, const char *b) {
    while (*a && *a == *b) ++a, ++b;
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}
int str_ncmp(const char *a, const char *b, size_t n) {
    for (; n; --n, ++a, ++b) {
        if (*a != *b) return (int)(uint8_t)*a - (int)(uint8_t)*b;
        if (!*a) return 0;
    }
    return 0;
}
void str_copy(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    size_t i = 0;
    for (; i + 1 < cap && src[i]; ++i) dst[i] = src[i];
    dst[i] = 0;
}
void mem_copy(void *d, const void *s, size_t n) { memmove(d, s, n); }
void mem_set(void *d, int v, size_t n) { memset(d, v, n); }
int mem_cmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

// ---------------------------------------------------------------------------------------------- printf subset
namespace {
struct Out {
    char *p;
    size_t cap, n;
    void put(char c) {
        if (n + 1 < cap) p[n] = c;
        ++n;
    }
};

void put_num(Out &o, uint64_t v, unsigned base, bool upper, bool neg, int width, bool zero, bool left, const char *prefix) {
    char digits[24];
    int nd = 0;
    const char *set = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do {
        digits[nd++] = set[v % base];
        v /= base;
    } while (v);
    int plen = 0;
    while (prefix && prefix[plen]) ++plen;
    int len = nd + (neg ? 1 : 0) + plen;
    if (!left && !zero)
        for (; len < width; ++len) o.put(' ');
    if (neg) o.put('-');
    for (int i = 0; i < plen; ++i) o.put(prefix[i]);
    if (!left && zero)
        for (; len < width; ++len) o.put('0');
    while (nd) o.put(digits[--nd]);
    if (left)
        for (; len < width; ++len) o.put(' ');
}
}  // namespace

int vsnprintf(char *out, size_t cap, const char *f, va_list ap) {
    Out o{out, cap, 0};
    while (*f) {
        if (*f != '%') {
            o.put(*f++);
            continue;
        }
        ++f;
        bool left = false, zero = false;
        for (;; ++f) {
            if (*f == '-') left = true;
            else if (*f == '0') zero = true;
            else break;
        }
        int width = 0, prec = -1;
        if (*f == '*') width = va_arg(ap, int), ++f;
        else
            while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == '.') {
            ++f;
            prec = 0;
            if (*f == '*') prec = va_arg(ap, int), ++f;
            else
                while (*f >= '0' && *f <= '9') prec = prec * 10 + (*f++ - '0');
        }
        int lng = 0;   // -2 hh, -1 h, 0 int, 1 long, 2 long long, 3 size_t
        if (*f == 'h') {
            lng = -1, ++f;
            if (*f == 'h') lng = -2, ++f;
        } else if (*f == 'l') {
            lng = 1, ++f;
            if (*f == 'l') lng = 2, ++f;
        } else if (*f == 'z') lng = 3, ++f;
        const char c = *f ? *f++ : 0;
        switch (c) {
        case 'd':
        case 'i': {
            int64_t v;
            if (lng == 1) v = va_arg(ap, long);
            else if (lng == 2) v = va_arg(ap, long long);
            else if (lng == 3) v = (int64_t)va_arg(ap, size_t);
            else v = va_arg(ap, int);
            if (lng == -1) v = (int16_t)v;
            if (lng == -2) v = (int8_t)v;
            put_num(o, v < 0 ? 0 - (uint64_t)v : (uint64_t)v, 10, false, v < 0, width, zero, left, nullptr);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'o': {
            uint64_t v;
            if (lng == 1) v = va_arg(ap, unsigned long);
            else if (lng == 2) v = va_arg(ap, unsigned long long);
            else if (lng == 3) v = va_arg(ap, size_t);
            else v = va_arg(ap, unsigned);
            if (lng == -1) v = (uint16_t)v;
            if (lng == -2) v = (uint8_t)v;
            put_num(o, v, c == 'u' ? 10 : c == 'o' ? 8 : 16, c == 'X', false, width, zero, left, nullptr);
            break;
        }
        case 'p':
            put_num(o, (uint64_t)(uintptr_t)va_arg(ap, void *), 16, false, false, width, zero, left, "0x");
            break;
        case 'c': {
            const char ch = (char)va_arg(ap, int);
            for (int i = 1; !left && i < width; ++i) o.put(' ');
            o.put(ch);
            for (int i = 1; left && i < width; ++i) o.put(' ');
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int len = 0;
            while (s[len] && (prec < 0 || len < prec)) ++len;
            for (int i = len; !left && i < width; ++i) o.put(' ');
            for (int i = 0; i < len; ++i) o.put(s[i]);
            for (int i = len; left && i < width; ++i) o.put(' ');
            break;
        }
        case '%':
            o.put('%');
            break;
        case 0:
            break;
        default:
            o.put('%');
            o.put(c);
        }
    }
    if (cap) out[o.n < cap ? o.n : cap - 1] = 0;
    return (int)o.n;
}

int snprintf(char *out, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    return n;
}

// ---------------------------------------------------------------------------------------------- log
namespace {
Lock g_log_lock;
}

void log(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n';
    line[n] = 0;
    uint32_t written = 0;
    const uint64_t tty[4] = {0, addr(line), (uint64_t)n, addr(&written)};
    syscall_v(SC_tty_write, tty, 4);
    char path[96];
    snprintf(path, sizeof path, "%s/ucmr/ps3net.log", usrdir());
    Guard g(g_log_lock);
    file_append(path, line, (uint32_t)n);
}

// ---------------------------------------------------------------------------------------------- heap
// First fit over a 512 KiB arena in our bss. Every block starts with a 16-byte header {size incl. header, next};
// free blocks form an address-ordered list and merge with their neighbours when released.
namespace {
struct Block {
    uint64_t size;
    Block *next;
};
const uint64_t ARENA = 512 * 1024, USED = 0x55534544;   // "USED" in `next` of an allocated block
alignas(16) uint8_t g_arena[ARENA];
Block *g_free = nullptr;
bool g_heap_ready = false;
Lock g_heap_lock;
}  // namespace

void *alloc(size_t n) {
    if (n > ARENA) return nullptr;
    const uint64_t need = ((uint64_t)n + 15) / 16 * 16 + sizeof(Block);
    Guard g(g_heap_lock);
    if (!g_heap_ready) {
        g_free = (Block *)g_arena;
        g_free->size = ARENA;
        g_free->next = nullptr;
        g_heap_ready = true;
    }
    for (Block **link = &g_free; *link; link = &(*link)->next) {
        Block *b = *link;
        if (b->size < need) continue;
        if (b->size - need >= 2 * sizeof(Block)) {   // split: the tail stays free
            Block *rest = (Block *)((uint8_t *)b + need);
            rest->size = b->size - need;
            rest->next = b->next;
            *link = rest;
            b->size = need;
        } else {
            *link = b->next;
        }
        b->next = (Block *)(uintptr_t)USED;
        return b + 1;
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
    Block *b = (Block *)p - 1;
    if ((uint8_t *)b < g_arena || (uint8_t *)b >= g_arena + ARENA || b->next != (Block *)(uintptr_t)USED) {
        log("ps3net: release of a pointer that is not ours: %p", p);
        return;
    }
    Guard g(g_heap_lock);
    Block *prev = nullptr, *cur = g_free;
    while (cur && cur < b) prev = cur, cur = cur->next;
    b->next = cur;
    if (cur && (uint8_t *)b + b->size == (uint8_t *)cur) {   // merge with the following free block
        b->size += cur->size;
        b->next = cur->next;
    }
    if (prev && (uint8_t *)prev + prev->size == (uint8_t *)b) {   // and with the preceding one
        prev->size += b->size;
        prev->next = b->next;
    } else if (prev) {
        prev->next = b;
    } else {
        g_free = b;
    }
}

// ---------------------------------------------------------------------------------------------- time
uint64_t now_us() {
    if (has_import(NID_sys_time_get_system_time)) return import(NID_sys_time_get_system_time);
    return syscall_v(SC_time_get_system_time, nullptr, 0);
}

uint64_t unix_time_us() {
    int64_t sec = 0, nsec = 0;
    const uint64_t a[2] = {addr(&sec), addr(&nsec)};
    syscall_v(SC_time_get_current_time, a, 2);
    return (uint64_t)sec * 1000000u + (uint64_t)nsec / 1000u;
}

void sleep_us(uint32_t us) {
    const uint64_t a[1] = {us};
    syscall_v(SC_timer_usleep, a, 1);
}

// lv2 syscall 871 sys_ss_random_number_generator(u64 pkg_id, void *buf, u64 size): the hypervisor-backed generator
// that sysPrxForUser's sys_get_random_number also uses (pkg_id 2 = the game / user source; at most 0x1000 bytes per
// call; 0 = CELL_OK, else an error such as CELL_EINVAL). Public lv2 syscall table knowledge; RPCS3 implements the
// same call. false when the system refused, so the caller mixes in its own entropy.
bool random_bytes(void *out, size_t n) {
    uint8_t *o = (uint8_t *)out;
    while (n) {
        const size_t k = n > 0x1000 ? 0x1000 : n;
        const uint64_t a[3] = {2, addr(o), k};
        if ((int32_t)syscall_v(SC_ss_random_number_generator, a, 3) != 0) return false;
        o += k;
        n -= k;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------- locks
bool Lock::try_lock() {
    uint32_t old;
    asm volatile("1: lwarx %0,0,%2\n"
                 "   cmpwi %0,0\n"
                 "   bne- 2f\n"
                 "   stwcx. %1,0,%2\n"
                 "   bne- 1b\n"
                 "   isync\n"
                 "2:"
                 : "=&r"(old)
                 : "r"(1), "r"(&word)
                 : "cr0", "memory");
    return old == 0;
}
void Lock::lock() {
    for (int spin = 0; !try_lock(); ++spin)
        if (spin >= 16) sleep_us(50);
}
void Lock::unlock() {
    asm volatile("lwsync" ::: "memory");
    word = 0;
}

// ---------------------------------------------------------------------------------------------- threads
namespace {
struct ThreadStart {
    void (*fn)(void *);
    void *arg;
};
uint32_t g_thread_opd[2];   // the 8-byte descriptor sys_ppu_thread_create needs: {ucmr_thread_code, our TOC}
}  // namespace

bool thread_start(void (*fn)(void *), void *arg, const char *name, uint32_t stack_bytes, int prio) {
    ThreadStart *t = (ThreadStart *)alloc(sizeof(ThreadStart));
    if (!t) return false;
    t->fn = fn;
    t->arg = arg;
    uint64_t toc;
    asm volatile("mr %0,2" : "=r"(toc));
    g_thread_opd[0] = addr(ucmr_thread_code);
    g_thread_opd[1] = (uint32_t)toc;
    uint64_t tid = 0;
    stack_bytes = (stack_bytes + 0xfff) & ~0xfffu;
    const int32_t r = (int32_t)import(NID_sys_ppu_thread_create, addr(&tid), addr(g_thread_opd), (uint64_t)addr(t),
                                      (int64_t)prio, (uint64_t)stack_bytes, (uint64_t)0, addr(name));
    if (r != 0) {
        log("ps3net: sys_ppu_thread_create(%s) failed 0x%08x", name, (uint32_t)r);
        release(t);
        return false;
    }
    return true;
}
}  // namespace rt

extern "C" [[noreturn]] void ucmr_thread_main(uint64_t arg) {
    rt::ThreadStart t = *(rt::ThreadStart *)rt::ptr((uint32_t)arg);
    rt::release(rt::ptr((uint32_t)arg));
    t.fn(t.arg);
    rt::import(rt::NID_sys_ppu_thread_exit, (uint64_t)0);   // returns only if the game lacks the import
    const uint64_t a[1] = {0};
    rt::syscall_v(rt::SC_ppu_thread_exit, a, 1);
    for (;;) rt::sleep_us(1000000);
}

namespace rt {
// ---------------------------------------------------------------------------------------------- sockets
namespace {
struct PsSockaddrIn {   // PS3 sockaddr_in (big-endian, our native order on the PPU)
    uint8_t len, family;
    uint16_t port;
    uint32_t ip;
    uint8_t zero[8];
};
static_assert(sizeof(PsSockaddrIn) == 16, "sockaddr_in");

PsSockaddrIn to_ps(const SockAddr &a) {
    PsSockaddrIn s = {};
    s.len = 16;
    s.family = NET_AF_INET;
    s.port = a.port;
    s.ip = a.ip;
    return s;
}
void from_ps(const PsSockaddrIn &s, SockAddr *a) {
    if (!a) return;
    a->ip = s.ip;
    a->port = s.port;
}
int32_t s32(uint64_t v) { return (int32_t)v; }

// result of a raw sys_net system call (negative errno) as the library would give it: -1 and errno set
int net_sc_result(int64_t r) {
    if (r >= 0) return (int)r;
    if (has_import(NID_errno_loc)) {
        const uint32_t loc = (uint32_t)import(NID_errno_loc);
        if (loc) *(volatile int32_t *)ptr(loc) = (int32_t)-r;
    }
    return -1;
}
Lock g_resolve_lock;
}  // namespace

int net_socket(int type) { return s32(import(NID_socket, (int64_t)NET_AF_INET, (int64_t)type, (int64_t)0)); }

int net_setopt_int(int s, int level, int opt, int value) {
    int32_t v = value;
    return s32(import(NID_setsockopt, (int64_t)s, (int64_t)level, (int64_t)opt, addr(&v), (uint64_t)4));
}
int net_nonblock(int s) { return net_setopt_int(s, 0xffff, 0x1100, 1); }

int net_bind(int s, const SockAddr &a) {
    PsSockaddrIn sa = to_ps(a);
    return s32(import(NID_bind, (int64_t)s, addr(&sa), (uint64_t)16));
}
int net_connect(int s, const SockAddr &a) {
    PsSockaddrIn sa = to_ps(a);
    return s32(import(NID_connect, (int64_t)s, addr(&sa), (uint64_t)16));
}
int net_send(int s, const void *d, uint32_t n) { return s32(import(NID_send, (int64_t)s, addr(d), (uint64_t)n, (int64_t)0)); }
int net_recv(int s, void *d, uint32_t n) { return s32(import(NID_recv, (int64_t)s, addr(d), (uint64_t)n, (int64_t)0)); }
int net_sendto(int s, const void *d, uint32_t n, const SockAddr &to) {
    PsSockaddrIn sa = to_ps(to);
    return s32(import(NID_sendto, (int64_t)s, addr(d), (uint64_t)n, (int64_t)0, addr(&sa), (uint64_t)16));
}
int net_recvfrom(int s, void *d, uint32_t n, SockAddr *from) {
    PsSockaddrIn sa = {};
    uint32_t len = 16;
    const int r = s32(import(NID_recvfrom, (int64_t)s, addr(d), (uint64_t)n, (int64_t)0, addr(&sa), addr(&len)));
    if (r >= 0) from_ps(sa, from);
    return r;
}
int net_getsockname(int s, SockAddr *a) {
    PsSockaddrIn sa = {};
    uint32_t len = 16;
    int r;
    if (has_import(NID_getsockname)) {
        r = s32(import(NID_getsockname, (int64_t)s, addr(&sa), addr(&len)));
    } else {
        const uint64_t v[3] = {(uint64_t)(int64_t)s, addr(&sa), addr(&len)};
        r = net_sc_result(s32(syscall_v(SC_net_getsockname, v, 3)));
    }
    if (r >= 0) from_ps(sa, a);
    return r;
}
int net_poll(PollFd *fds, int n, int timeout_ms) {
    static_assert(sizeof(PollFd) == 8, "PS3 pollfd");
    if (has_import(NID_socketpoll)) return s32(import(NID_socketpoll, addr(fds), (int64_t)n, (int64_t)timeout_ms));
    const uint64_t v[3] = {addr(fds), (uint64_t)(int64_t)n, (uint64_t)(int64_t)timeout_ms};
    return net_sc_result(s32(syscall_v(SC_net_poll, v, 3)));
}
int net_close(int s) { return s32(import(NID_socketclose, (int64_t)s)); }
int net_errno() {
    const uint32_t loc = has_import(NID_errno_loc) ? (uint32_t)import(NID_errno_loc) : 0;
    return loc ? *(volatile int32_t *)ptr(loc) : 0;
}

namespace {
bool parse_ipv4(const char *s, uint32_t *ip) {
    uint32_t v = 0;
    for (int part = 0; part < 4; ++part) {
        if (*s < '0' || *s > '9') return false;
        uint32_t x = 0;
        for (int d = 0; *s >= '0' && *s <= '9'; ++d, ++s) {
            if (d == 3) return false;
            x = x * 10 + (uint32_t)(*s - '0');
        }
        if (x > 255) return false;
        v = v << 8 | x;
        if (part < 3 && *s++ != '.') return false;
    }
    if (*s) return false;
    *ip = v;
    return true;
}
}  // namespace

bool net_resolve(const char *host, uint32_t *ip) {
    if (parse_ipv4(host, ip)) return true;
    Guard g(g_resolve_lock);   // gethostbyname returns a shared buffer
    const uint32_t h = (uint32_t)import(NID_gethostbyname, addr(host));
    if (!h || h == NOT_IMPORTED) return false;
    // PS3 hostent: u32 h_name, u32 h_aliases, s32 h_addrtype, s32 h_length, u32 h_addr_list
    const uint8_t *he = (const uint8_t *)ptr(h);
    const uint32_t list = get_be32(he + 16);
    if (get_be32(he + 12) != 4 || !list) return false;
    const uint32_t first = get_be32((const uint8_t *)ptr(list));
    if (!first) return false;
    *ip = get_be32((const uint8_t *)ptr(first));
    return true;
}

bool net_local_ip(uint32_t *ip) {
    alignas(8) char info[512] = {};   // CellNetCtlInfo (a union; the IP address is a char[16] at its start)
    if (s32(import(NID_cellNetCtlGetInfo, (int64_t)16, addr(info))) != 0) return false;
    info[15] = 0;
    return parse_ipv4(info, ip);
}

// ---------------------------------------------------------------------------------------------- files
namespace {
enum : int32_t { FS_RDONLY = 0, FS_WRONLY = 1, FS_CREAT = 0100, FS_TRUNC = 01000, FS_APPEND = 02000 };
const uint32_t FS_EEXIST = 0x80010014;

int32_t fs_open(const char *path, int32_t flags) {
    int32_t fd = -1;
    const int32_t r = s32(import(NID_cellFsOpen, addr(path), (int64_t)flags, addr(&fd), (uint64_t)0, (uint64_t)0));
    return r == 0 ? fd : -1;
}
bool fs_write_all(int32_t fd, const void *d, uint32_t n) {
    uint64_t done = 0;
    return s32(import(NID_cellFsWrite, (int64_t)fd, addr(d), (uint64_t)n, addr(&done))) == 0 && done == n;
}
}  // namespace

int32_t file_read(const char *path, void *buf, uint32_t cap) {
    const int32_t fd = fs_open(path, FS_RDONLY);
    if (fd < 0) return -1;
    uint64_t got = 0;
    const int32_t r = s32(import(NID_cellFsRead, (int64_t)fd, addr(buf), (uint64_t)cap, addr(&got)));
    import(NID_cellFsClose, (int64_t)fd);
    return r == 0 ? (int32_t)got : -1;
}
bool file_write(const char *path, const void *d, uint32_t n) {
    const int32_t fd = fs_open(path, FS_WRONLY | FS_CREAT | FS_TRUNC);
    if (fd < 0) return false;
    const bool ok = fs_write_all(fd, d, n);
    import(NID_cellFsClose, (int64_t)fd);
    return ok;
}
bool file_append(const char *path, const void *d, uint32_t n) {
    const int32_t fd = fs_open(path, FS_WRONLY | FS_CREAT | FS_APPEND);
    if (fd < 0) return false;
    const bool ok = fs_write_all(fd, d, n);
    import(NID_cellFsClose, (int64_t)fd);
    return ok;
}
bool dir_make(const char *path) {
    const uint32_t r = (uint32_t)import(NID_cellFsMkdir, addr(path), (uint64_t)0777);
    return r == 0 || r == FS_EEXIST;
}

int32_t file_read_at(const char *path, uint64_t at, void *buf, uint32_t cap) {
    const int32_t fd = fs_open(path, FS_RDONLY);
    if (fd < 0) return -1;
    uint64_t got = 0, where = 0;
    int32_t r = s32(import(NID_cellFsLseek, (int64_t)fd, at, (int64_t)0, addr(&where)));
    if (r == 0) r = s32(import(NID_cellFsRead, (int64_t)fd, addr(buf), (uint64_t)cap, addr(&got)));
    import(NID_cellFsClose, (int64_t)fd);
    return r == 0 ? (int32_t)got : -1;
}
bool file_stat(const char *path, uint64_t *size, int64_t *changed) {
    // CellFsStat: s32 mode, uid, gid, then s64 read, changed, status-changed times, u64 size, block size (packed to 4)
    alignas(8) uint8_t st[56] = {};
    if (s32(import(NID_cellFsStat, addr(path), addr(st))) != 0) return false;
    *changed = (int64_t)get_be64(st + 0x14);
    *size = get_be64(st + 0x24);
    return true;
}

// ---------------------------------------------------------------------------------------------- config
const Config &config() { return ucmr_config; }

const char *usrdir() {
    static char dir[48];
    static volatile bool ready = false;
    if (!ready) {
        char t[sizeof ucmr_config.title_id + 1];
        mem_copy(t, ucmr_config.title_id, sizeof ucmr_config.title_id);
        t[sizeof ucmr_config.title_id] = 0;
        snprintf(dir, sizeof dir, "/dev_hdd0/game/%s/USRDIR", t);
        ready = true;
    }
    return dir;
}

// ---------------------------------------------------------------------------------------------- calls
uint64_t call_opd(uint32_t opd, const uint64_t *args, int n) {
    if (!opd) return NOT_IMPORTED;
    uint64_t r[9] = {};
    for (int i = 0; i < n && i < 9; ++i) r[i] = args[i];
    return ucmr_call8(opd, r);
}

bool has_import(uint32_t nid) { return opd_of(nid) != 0; }

uint64_t call_import_v(uint32_t nid, const uint64_t *args, int n) {
    const uint32_t opd = opd_of(nid);
    return opd ? call_opd(opd, args, n) : NOT_IMPORTED;
}

uint64_t syscall_v(uint32_t num, const uint64_t *args, int n) {
    uint64_t r[8] = {};
    for (int i = 0; i < n && i < 8; ++i) r[i] = args[i];
    return ucmr_sc8(num, r);
}

uint64_t orig_v(uint32_t nid, const uint64_t *args, int n) {
    const uint32_t opd = opd_of(nid);
    if (!opd) return NOT_IMPORTED;
    uint64_t r[9] = {};
    const uint64_t *game = glue::hook_regs(nid);
    if (game) {
        for (int i = 0; i < 8; ++i) r[i] = game[i];
        r[8] = glue::hook_arg9(game);   // a ninth argument the game passed on its stack goes on unchanged
    }
    for (int i = 0; i < n && i < 8; ++i) {
        const bool same = game && (args[i] >> 32) == 0 && (uint32_t)args[i] == (uint32_t)game[i];
        if (!same) r[i] = args[i];
    }
    return ucmr_call8(opd, r);
}

// ---------------------------------------------------------------------------------------------- frames
namespace {
FrameFn g_frame_fns[8];
volatile uint32_t g_frame_count = 0;
}  // namespace

void on_frame(FrameFn fn) {
    const uint32_t i = __atomic_fetch_add(&g_frame_count, 1u, __ATOMIC_ACQ_REL);
    if (i < 8) {
        g_frame_fns[i] = fn;
    } else {
        __atomic_fetch_sub(&g_frame_count, 1u, __ATOMIC_ACQ_REL);
        log("ps3net: on_frame table full");
    }
}

// The console's free memory, in ps3net.log. A PS3 gives a game 213 MiB and Uncharted 3 plans all of it at start (the
// maker moves the layer's share between the game's budgets: ps3elf.h, MemoryBudget), so little is free while it runs.
// One line at the first call, then one each time free memory is 128 KiB or more below the last line. lv2 syscall 352,
// sys_memory_get_user_memory_size, fills {u32 total, u32 available}. Called on the game's main thread only.
void memory_note() {
    static uint32_t low = 0xffffffff;
    alignas(8) uint32_t info[2] = {0, 0};
    const uint64_t a[1] = {addr(info)};
    if ((int32_t)syscall_v(SC_memory_get_user_memory_size, a, 1) != 0) return;
    const uint32_t free_kib = info[1] >> 10;
    if (low != 0xffffffff && free_kib + 128 > low) return;
    low = free_kib;
    log("ps3net: free memory %u KiB of %u KiB", free_kib, info[0] >> 10);
}
}  // namespace rt

// cellSysutilCheckCallback(void): the game calls it every frame on its main thread. Our frame functions run first,
// then the original (which delivers the system's own callbacks).
extern "C" int32_t ucmr_sysutil_check_callback() {
    rt::memory_note();
    uint32_t n = __atomic_load_n(&rt::g_frame_count, __ATOMIC_ACQUIRE);
    if (n > 8) n = 8;
    for (uint32_t i = 0; i < n; ++i)
        if (rt::g_frame_fns[i]) rt::g_frame_fns[i]();
    return rt::orig(rt::NID_cellSysutilCheckCallback);
}
UCMR_HOOK(0x189a74da, ucmr_sysutil_check_callback)
