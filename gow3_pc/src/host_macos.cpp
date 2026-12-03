// host_macos.cpp - the runtime's macOS-only platform function (host_linux.h): a heap below 1 TiB for every malloc of
// the process; and, on Apple silicon, Rosetta 2's AVX (host_macos_rosetta_avx at the end). Built on macOS only, next to
// host_linux.cpp (whose POSIX bodies macOS shares).
//
// Guest code packs pointers into 40-bit fields, and the runtime hands it host objects from malloc (thread handles,
// mutexes, TLS blocks). Linux keeps them low with one glibc arena on the brk heap of a fixed-address program, Windows
// with heaps that stay low without high-entropy ASLR. macOS's own allocator places its regions far above 1 TiB, so
// here the process gets a malloc zone of its own, made the default zone, whose memory comes from one reserved range
// below the guest's (GOW3 range [8 GiB, 32 GiB); the runtime's low maps follow at 32 GiB and the PS4 range at
// 64 GiB). Memory malloc handed out before (dyld, static constructors) stays in the system's zone and is freed there.
//
// The allocator: blocks with a 16-byte header; sizes up to 256 KiB in classes (16-byte steps to 256 bytes, then four
// classes per doubling), each with its own lock, free list and the slab it carves new blocks from; larger blocks are
// runs of 64 KiB pages from a free list kept in address order and merged with their neighbours, their pages given
// back to the system (MADV_FREE) while free. Everything comes from the same range, so the zone's size and
// claimed_address answer for exactly the pointers it gave out.
#include "host_linux.h"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <atomic>

#include <mach-o/dyld.h>   // _NSGetExecutablePath
#include <malloc/malloc.h>
#include <mach/mach.h>
#include <os/lock.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <unistd.h>

namespace {

constexpr uintptr_t heap_first = uintptr_t(8) << 30, heap_high = uintptr_t(32) << 30;
constexpr uintptr_t heap_min_bytes = uintptr_t(8) << 30;   // the least the heap may have (it starts later when something is there)
uintptr_t heap_low = heap_first;   // where the reserved range starts: 8 GiB, or the first free GiB after what is there
constexpr size_t page = 0x10000;               // the unit of runs and of the range made usable
constexpr size_t grow_step = size_t(64) << 20;  // the usable part grows by this much at a time
constexpr size_t header_bytes = 16;
constexpr size_t small_max = 256 * 1024;       // larger blocks (header included) are page runs
constexpr uint32_t magic = 0x6c6f7731u;        // "low1"
constexpr uint32_t kind_large = 0xffff, kind_aligned = 0xfffe;

struct Header {
    uint32_t magic, kind;  // kind: a size class, kind_large or kind_aligned
    uint64_t value;        // large: the run's bytes; aligned: the distance back to the block's own header
};
static_assert(sizeof(Header) == header_bytes);

struct FreeBlock { FreeBlock *next; };

struct Class {
    os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
    size_t size = 0;            // block bytes, header included
    FreeBlock *free = nullptr;  // freed blocks (the link is where the caller's data was)
    uintptr_t next = 0, end = 0;  // the slab new blocks come from
};

constexpr int max_classes = 64;
Class classes[max_classes];
int class_count;
uint8_t class_of_step[small_max / 16 + 1];  // block size in 16-byte steps -> class

struct Run { Run *next; size_t bytes; };       // a free run, kept in its own first page
os_unfair_lock range_lock = OS_UNFAIR_LOCK_INIT;
Run *free_runs;                                // in address order
uintptr_t range_next = heap_first, range_usable = heap_first;  // never handed out above range_next
bool installed;
malloc_zone_t zone;
malloc_introspection_t introspection;

inline size_t round_up(size_t n, size_t to) { return (n + to - 1) & ~(to - 1); }
inline bool ours(const void *p) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(p);
    return a >= heap_low && a < range_next;
}
inline Header *header_of(const void *p) {
    return reinterpret_cast<Header *>(reinterpret_cast<uintptr_t>(p) - header_bytes);
}

void make_classes() {
    size_t size = 32;  // the smallest block: 16 bytes for the caller
    while (size <= small_max && class_count < max_classes) {
        classes[class_count++].size = size;
        const size_t step = size < 256 ? 16 : round_up(size / 4, 16);
        size += step;
    }
    if (classes[class_count - 1].size < small_max) classes[class_count++].size = small_max;  // the largest small block
    // every block size in 16-byte steps maps to the first class that holds it
    int c = 0;
    for (size_t s = 0; s <= small_max / 16; ++s) {
        while (c < class_count && classes[c].size < s * 16) ++c;
        class_of_step[s] = static_cast<uint8_t>(c < class_count ? c : class_count - 1);
    }
}

// Pages from the range (range_lock held): the first free run that fits (split), else new pages at the top.
uintptr_t take_pages(size_t bytes) {
    for (Run **at = &free_runs; *at; at = &(*at)->next) {
        Run *run = *at;
        if (run->bytes < bytes) continue;
        const uintptr_t start = reinterpret_cast<uintptr_t>(run);
        if (run->bytes == bytes) {
            *at = run->next;
        } else {
            Run *rest = reinterpret_cast<Run *>(start + bytes);
            rest->next = run->next;
            rest->bytes = run->bytes - bytes;
            *at = rest;
        }
        return start;
    }
    if (range_next + bytes > heap_high) return 0;
    const uintptr_t start = range_next;
    if (start + bytes > range_usable) {
        const size_t more = round_up(start + bytes - range_usable, grow_step);
        const size_t usable = range_usable + more <= heap_high ? more : heap_high - range_usable;
        if (mprotect(reinterpret_cast<void *>(range_usable), usable, PROT_READ | PROT_WRITE) != 0) return 0;
        range_usable += usable;
    }
    range_next += bytes;
    return start;
}

// Gives pages back (range_lock held): kept in address order, merged with the runs next to them; the system may take
// the memory of all but each run's first page until it is used again.
void give_pages(uintptr_t start, size_t bytes) {
    if (bytes > page) madvise(reinterpret_cast<void *>(start + page), bytes - page, MADV_FREE);
    Run **at = &free_runs;
    Run *before = nullptr;
    while (*at && reinterpret_cast<uintptr_t>(*at) < start) {
        before = *at;
        at = &(*at)->next;
    }
    Run *after = *at;
    Run *run = reinterpret_cast<Run *>(start);
    run->bytes = bytes;
    run->next = after;
    if (after && start + bytes == reinterpret_cast<uintptr_t>(after)) {
        run->bytes += after->bytes;
        run->next = after->next;
    }
    if (before && reinterpret_cast<uintptr_t>(before) + before->bytes == start) {
        before->bytes += run->bytes;
        before->next = run->next;
    } else {
        *at = run;
    }
}

void *block(Header *h, uint32_t kind, uint64_t value) {
    h->magic = magic;
    h->kind = kind;
    h->value = value;
    return reinterpret_cast<unsigned char *>(h) + header_bytes;
}

void *allocate(size_t size) {
    if (size == 0) size = 1;
    if (size > heap_high - heap_low) return nullptr;
    const size_t need = round_up(size + header_bytes, 16);
    if (need <= small_max) {
        Class &c = classes[class_of_step[need / 16]];
        os_unfair_lock_lock(&c.lock);
        void *out = nullptr;
        if (FreeBlock *f = c.free) {
            c.free = f->next;
            out = block(reinterpret_cast<Header *>(f), static_cast<uint32_t>(&c - classes), 0);
        } else {
            if (c.next + c.size > c.end) {
                const size_t slab = round_up(c.size * 16 > 256 * 1024 ? c.size * 16 : 256 * 1024, page);
                os_unfair_lock_lock(&range_lock);
                const uintptr_t start = take_pages(slab);
                os_unfair_lock_unlock(&range_lock);
                if (start) {
                    c.next = start;
                    c.end = start + slab;
                }
            }
            if (c.next + c.size <= c.end) {
                out = block(reinterpret_cast<Header *>(c.next), static_cast<uint32_t>(&c - classes), 0);
                c.next += c.size;
            }
        }
        os_unfair_lock_unlock(&c.lock);
        if (!out) errno = ENOMEM;
        return out;
    }
    const size_t bytes = round_up(need, page);
    os_unfair_lock_lock(&range_lock);
    const uintptr_t start = take_pages(bytes);
    os_unfair_lock_unlock(&range_lock);
    if (!start) {
        errno = ENOMEM;
        return nullptr;
    }
    return block(reinterpret_cast<Header *>(start), kind_large, bytes);
}

// The block's own start (an aligned block points back to the one it lives in)
void *real_block(void *p) {
    Header *h = header_of(p);
    return h->kind == kind_aligned ? reinterpret_cast<unsigned char *>(p) - h->value : p;
}

size_t usable(const void *p) {
    if (!ours(p)) return 0;
    const Header *h = header_of(p);
    if (h->magic != magic) return 0;
    if (h->kind == kind_aligned) {
        const unsigned char *real = reinterpret_cast<const unsigned char *>(p) - h->value;
        return usable(real) - h->value;
    }
    if (h->kind == kind_large) return h->value - header_bytes;
    return h->kind < static_cast<uint32_t>(class_count) ? classes[h->kind].size - header_bytes : 0;
}

void release(void *p) {
    if (!p) return;
    p = real_block(p);
    Header *h = header_of(p);
    if (h->magic != magic) return;   // not a live block of ours (freed twice, or not ours): left alone
    if (h->kind == kind_large) {
        const uintptr_t start = reinterpret_cast<uintptr_t>(h);
        const size_t bytes = h->value;
        h->magic = 0;
        os_unfair_lock_lock(&range_lock);
        give_pages(start, bytes);
        os_unfair_lock_unlock(&range_lock);
        return;
    }
    Class &c = classes[h->kind];
    h->magic = 0;
    os_unfair_lock_lock(&c.lock);
    FreeBlock *f = reinterpret_cast<FreeBlock *>(h);
    f->next = c.free;
    c.free = f;
    os_unfair_lock_unlock(&c.lock);
}

void *allocate_aligned(size_t alignment, size_t size) {
    if (alignment <= 16) return allocate(size);
    if (alignment & (alignment - 1)) return nullptr;
    unsigned char *raw = static_cast<unsigned char *>(allocate(size + alignment + header_bytes));
    if (!raw) return nullptr;
    const uintptr_t base = reinterpret_cast<uintptr_t>(raw);
    const uintptr_t aligned = round_up(base + header_bytes, alignment);   // room for its own header before it
    return block(reinterpret_cast<Header *>(aligned - header_bytes), kind_aligned, aligned - base);
}

// ---- the zone's functions ----
size_t z_size(malloc_zone_t *, const void *p) { return usable(p); }
void *z_malloc(malloc_zone_t *, size_t size) { return allocate(size); }
void *z_calloc(malloc_zone_t *, size_t count, size_t size) {
    size_t bytes;
    if (__builtin_mul_overflow(count, size, &bytes)) return nullptr;
    void *p = allocate(bytes);
    if (p) std::memset(p, 0, bytes);
    return p;
}
void *z_valloc(malloc_zone_t *, size_t size) { return allocate_aligned(vm_page_size, size); }
// A block another zone gave out goes back to that zone: as the default zone this one is also handed the frees (and
// sized frees) of memory the system's zones gave out before it was installed (Cocoa and CoreFoundation, Apple
// silicon 2026-12-03: such a block read as ours took a lock at a wrong address)
std::atomic<uint64_t> foreign_frees{0};   // reported once by the runtime (host_macos_foreign_frees)
void give_back(malloc_zone_t *z, void *p) {
    if (!p) return;
    if (ours(p)) {
        release(p);
        return;
    }
    foreign_frees.fetch_add(1, std::memory_order_relaxed);
    malloc_zone_t *other = malloc_zone_from_ptr(p);
    if (other && other != z) malloc_zone_free(other, p);
}
void z_free(malloc_zone_t *z, void *p) { give_back(z, p); }
void *z_realloc(malloc_zone_t *z, void *p, size_t size) {
    if (!p) return allocate(size);
    const size_t have = usable(p);
    if (!have) {
        // not one of ours: the zone it came from resizes it
        malloc_zone_t *other = malloc_zone_from_ptr(p);
        return other && other != z ? malloc_zone_realloc(other, p, size) : nullptr;
    }
    if (size <= have && size > have / 2) return p;
    void *q = allocate(size);
    if (!q) return nullptr;
    std::memcpy(q, p, size < have ? size : have);
    release(p);
    return q;
}
void z_destroy(malloc_zone_t *) {}
unsigned z_batch_malloc(malloc_zone_t *, size_t size, void **results, unsigned count) {
    unsigned n = 0;
    while (n < count && (results[n] = allocate(size))) ++n;
    return n;
}
void z_batch_free(malloc_zone_t *z, void **pointers, unsigned count) {
    for (unsigned i = 0; i < count; ++i) give_back(z, pointers[i]);
}
void *z_memalign(malloc_zone_t *, size_t alignment, size_t size) { return allocate_aligned(alignment, size); }
void z_free_definite_size(malloc_zone_t *z, void *p, size_t) { give_back(z, p); }
size_t z_pressure_relief(malloc_zone_t *, size_t) { return 0; }
boolean_t z_claimed_address(malloc_zone_t *, void *p) { return ours(p); }

kern_return_t i_enumerator(task_t, void *, unsigned, vm_address_t, memory_reader_t, vm_range_recorder_t) {
    return KERN_SUCCESS;
}
size_t i_good_size(malloc_zone_t *, size_t size) {
    const size_t need = round_up((size ? size : 1) + header_bytes, 16);
    return need <= small_max ? classes[class_of_step[need / 16]].size - header_bytes : round_up(need, page) - header_bytes;
}
boolean_t i_check(malloc_zone_t *) { return true; }
void i_print(malloc_zone_t *, boolean_t) {}
void i_log(malloc_zone_t *, void *) {}
// fork: every lock held across it, so the child starts with consistent free lists
void i_force_lock(malloc_zone_t *) {
    for (int c = 0; c < class_count; ++c) os_unfair_lock_lock(&classes[c].lock);
    os_unfair_lock_lock(&range_lock);
}
void i_force_unlock(malloc_zone_t *) {
    os_unfair_lock_unlock(&range_lock);
    for (int c = class_count - 1; c >= 0; --c) os_unfair_lock_unlock(&classes[c].lock);
}
void i_reinit_lock(malloc_zone_t *) {
    for (int c = 0; c < class_count; ++c) classes[c].lock = OS_UNFAIR_LOCK_INIT;
    range_lock = OS_UNFAIR_LOCK_INIT;
}
void i_statistics(malloc_zone_t *, malloc_statistics_t *stats) {
    std::memset(stats, 0, sizeof *stats);
    stats->size_in_use = range_next - heap_low;
    stats->size_allocated = range_usable - heap_low;
}
boolean_t i_zone_locked(malloc_zone_t *) { return false; }

// The system's zone first in the zone list, until ours is (the order malloc() picks its default from)
malloc_zone_t *first_zone() {
    vm_address_t *zones = nullptr;
    unsigned count = 0;
    if (malloc_get_all_zones(mach_task_self(), nullptr, &zones, &count) != KERN_SUCCESS || !count) return nullptr;
    return reinterpret_cast<malloc_zone_t *>(zones[0]);
}

}  // namespace

extern "C" int host_macos_low_heap(void) {
    if (installed) return 1;
    // the range, reserved (no access until it is used): [8 GiB, 32 GiB), or from the first whole GiB after what is
    // mapped there already (under Rosetta 2 a thread stack can sit just above 8 GiB), as long as 8 GiB of it stay
    char what[96] = "nothing found";
    bool reserved = false;
    for (uintptr_t low = heap_first; heap_high - low >= heap_min_bytes;) {
        void *p = mmap(reinterpret_cast<void *>(low), heap_high - low, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == reinterpret_cast<void *>(low)) {
            heap_low = range_next = range_usable = low;
            reserved = true;
            break;
        }
        if (p != MAP_FAILED) munmap(p, heap_high - low);
        host_macos_first_mapping(low, heap_high, what, sizeof(what));
        const uintptr_t end = host_macos_mapping_end(low, heap_high);
        if (end <= low) break;
        low = round_up(end, uintptr_t(1) << 30);
    }
    if (!reserved) {
        std::fprintf(stderr, "Runtime: the low heap range (8-32 GiB) is taken (%s); host objects may not fit guest pointers\n",
                     what);
        return 0;
    }
    if (heap_low != heap_first)
        std::fprintf(stderr, "Runtime: the low heap starts at %llu GiB (below it: %s)\n",
                     static_cast<unsigned long long>(heap_low >> 30), what);
    make_classes();
    introspection.enumerator = i_enumerator;
    introspection.good_size = i_good_size;
    introspection.check = i_check;
    introspection.print = i_print;
    introspection.log = i_log;
    introspection.force_lock = i_force_lock;
    introspection.force_unlock = i_force_unlock;
    introspection.statistics = i_statistics;
    introspection.zone_locked = i_zone_locked;
    introspection.reinit_lock = i_reinit_lock;
    zone.size = z_size;
    zone.malloc = z_malloc;
    zone.calloc = z_calloc;
    zone.valloc = z_valloc;
    zone.free = z_free;
    zone.realloc = z_realloc;
    zone.destroy = z_destroy;
    zone.zone_name = "gow3-low-heap";
    zone.batch_malloc = z_batch_malloc;
    zone.batch_free = z_batch_free;
    zone.introspect = &introspection;
    zone.version = 10;
    zone.memalign = z_memalign;
    zone.free_definite_size = z_free_definite_size;
    zone.pressure_relief = z_pressure_relief;
    zone.claimed_address = z_claimed_address;
    malloc_zone_register(&zone);
    // make it the default: the zones before it are registered again, which moves them behind it
    for (int tries = 0; tries < 16; ++tries) {
        malloc_zone_t *first = first_zone();
        if (!first || first == &zone) break;
        malloc_zone_unregister(first);
        malloc_zone_register(first);
    }
    installed = first_zone() == &zone;
    void *probe = malloc(64);
    const bool low = ours(probe);
    free(probe);
    if (!installed || !low) {
        std::fprintf(stderr, "Runtime: the low heap could not become the default malloc zone\n");
        return 0;
    }
    return 1;
}

extern "C" void host_macos_rosetta_avx(char **argv) {
    int translated = 0;
    size_t size = sizeof translated;
    if (sysctlbyname("sysctl.proc_translated", &translated, &size, nullptr, 0) != 0 || translated != 1) return;
    if (std::getenv("ROSETTA_ADVERTISE_AVX")) return;   // set already (by us or the caller): what Rosetta reports stays
    setenv("ROSETTA_ADVERTISE_AVX", "1", 1);
    char self[PATH_MAX];
    uint32_t length = sizeof self;
    if (_NSGetExecutablePath(self, &length) != 0) return;
    execv(self, argv);
    // (it failed: the runtime goes on as it is, and the CPU check names AVX if it is still missing)
    std::fprintf(stderr, "Runtime: could not start again with ROSETTA_ADVERTISE_AVX=1 (errno %d)\n", errno);
}


extern "C" uint64_t host_macos_foreign_frees(void) { return foreign_frees.load(std::memory_order_relaxed); }
