// Uncharted 3 1.02, 10 Dec 2026: the server's level registry goes into the running game's level table, so Play Online
// goes on into multiplayer after the first sync of the server's data, as PS3 does, instead of asking for a restart.
//
// The game reads its level registry (pak23_ps4.txt) once at boot into the level manager's table of level entries
// (level manager 0x1afcf10: entry count u32 at +0x170, the entries of 0xd0 bytes at +0x178 (0x320 in the 1.02 image,
// 0x44c in the multiplayer image the helper links, read from the loader), the entries' pointers sorted by name hash at
// +0x180). PS3 1.19 adds the level texts of the server's packs when it mounts them
// after the download; on PC the in-game sync (runtime_level_sync.cpp) converts the server's data into the registry
// file instead, and the first sync after an import without server data changes it (a Lab map's actor list). The
// runtime compares the registry the game read with the new one and, on the game's thread that asks for the sync's
// result (the Connecting page), hands this updater the entries that differ:
//   a changed entry   is set back to what the boot loader's entry set-up leaves (its counts and lists empty) and read
//                     again by the game's own entry reader (0x1294bb0) from its new text
//   a new entry       is set up as the boot loader does (name into the game's name cache, its name hash, the
//                     initialised flag) at the end of the table, read the same way; the sorted pointers are sorted
//                     again with the loader's own sort and order
// The reader takes its lists from a heap allocator object of the game's own kind (0xd9abf0 set-up, 0xd9b1b0 memory),
// as the boot loader hands it one: here its memory is a block of the runtime that is never given back, so the lists
// live as long as the game. Nothing is freed (the old lists stay where they are). An entry whose level is loaded now is
// not touched; the name cache and the table must have room, and the caller must be a game thread (the reader uses its
// allocator stack); any of these not met: nothing is changed and the sync asks for a restart as before. A read that
// does not take all of an entry's text also asks for a restart. Found by the exact bytes at each address (the 1.02
// image only).
// The runtime registers it with the level sync (probe.cpp). UNCHARTED_U3_LEVEL_TABLE_UPDATE=0 leaves the table alone (a
// restart reads the new registry).
#include "u3fix.h"
#include "u3fix_hook.h"

#include "../runtime_level_sync.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <new>
#include <set>
#include <string>

namespace u3fix {

namespace {

constexpr uint64_t kLevelManager = 0x1afcf10;
constexpr uint64_t kEntryCount = 0x170, kEntries = 0x178, kSorted = 0x180;   // level manager fields
constexpr uint64_t kEntrySize = 0xd0;
// the table's capacity: 0x320 entries in the 1.02 image, more where the multiplayer image raises it (the helper's image
// holds 0x44c); read from the boot loader's pointer fill, which must agree with its "table full" check and with the
// sizes of the two arrays it allocates (entries: capacity * 0xd0; sorted pointers: at least capacity * 8)
constexpr uint32_t kBaseEntries = 0x320, kMostEntries = 0x2000;
constexpr uint64_t kFillCapacity = 0x10e9d41, kFullCapacity = 0x10ea0b4, kEntriesBytes = 0x10eb00c, kSortedBytes = 0x10eb090;
constexpr size_t kMaxNameLength = 0x40;   // a level name is shorter (the entry set-up checks it)
constexpr uint64_t kReadEntry = 0x1294bb0;   // (entry, text, unused, allocator) -> bytes read
constexpr uint64_t kHeapSetUp = 0xd9abf0;    // (heap object, 0)
constexpr uint64_t kHeapMemory = 0xd9b1b0;   // (heap object, memory, size)
constexpr uint64_t kFindLevel = 0x10eb1d0;   // (level manager, level id) -> the level object or null
constexpr uint64_t kCacheName = 0x10e95b0;   // (name) -> its copy in the name cache
constexpr uint64_t kNameHashSlot = 0x1702720;   // pointer to the name hash: (0, name, 1) -> u32
constexpr uint64_t kSort = 0x139d080;        // (pointers, count, 8, order)
constexpr uint64_t kOrder = 0x10f0530;       // the sorted pointers' order
constexpr uint64_t kCacheUsed = 0x1d6115c;   // u32: bytes of the name cache in use
constexpr uint64_t kSettings = 0x1b24b80;    // pointer; u32 at +0x4c74: the name cache's size
constexpr uint64_t kCacheSize = 0x4c74;
constexpr size_t kHeapObject = 0x200;        // the boot loader keeps it in at most 0x100 bytes of its frame
// the reader pushes its heap object on the thread's allocator stack: the stack's place (a thread-local variable at
// this offset from the guest TCB, the offset in the image at 0x16e2f28) and its depth (u32 +0x730, at most 0x2e)
constexpr uint64_t kAllocStackOffset = 0x16e2f28;
constexpr uint64_t kAllocDepth = 0x730;
constexpr uint32_t kAllocMaxDepth = 0x2e;

using ReadEntry = __attribute__((sysv_abi)) int (*)(void *, const char *, uint64_t, void *);
using HeapSetUp = __attribute__((sysv_abi)) void (*)(void *, uint64_t);
using HeapMemory = __attribute__((sysv_abi)) void (*)(void *, void *, uint64_t);
using FindLevel = __attribute__((sysv_abi)) void *(*)(void *, uint32_t);
using CacheName = __attribute__((sysv_abi)) const char *(*)(const char *);
using NameHash = __attribute__((sysv_abi)) uint32_t (*)(uint64_t, const char *, uint64_t);
using Order = __attribute__((sysv_abi)) int (*)(const void *, const void *);
using Sort = __attribute__((sysv_abi)) void (*)(void *, uint64_t, uint64_t, Order);

// The bytes each address must hold (Uncharted 3 1.02): the functions' first bytes, and in the boot loader
// (0x10e9bd0) the places that show the table's layout, the entry set-up and how it calls the reader and the sort.
struct Site {
    uint64_t at;
    const unsigned char *bytes;
    size_t length;
};
// the pointer fill: [+0x180][i] = [+0x178] + i * 0xd0, for i below the capacity (cmp rcx, capacity at 0x10e9d41)
constexpr unsigned char kFill[] = {0x49, 0x8b, 0x97, 0x80, 0x01, 0x00, 0x00, 0x49, 0x8b, 0xb7, 0x78, 0x01, 0x00, 0x00,
                                   0x48, 0x01, 0xc6, 0x48, 0x89, 0x34, 0xca, 0x48, 0xff, 0xc1, 0x48, 0x05, 0xd0, 0x00,
                                   0x00, 0x00, 0x48, 0x81, 0xf9};
constexpr unsigned char kFillLoop[] = {0x75, 0xd9};
// the entry reader's "table full" check: eax = [+0x170]; cmp eax, capacity (at 0x10ea0b4)
constexpr unsigned char kFull[] = {0x41, 0x8b, 0x87, 0x70, 0x01, 0x00, 0x00, 0x48, 0x89, 0x4c, 0x24, 0x28, 0x3d};
// the two arrays' allocations: mov esi, bytes (entries at 0x10eb00c, sorted pointers at 0x10eb090); mov edx, 4
constexpr unsigned char kEntriesAlloc[] = {0x48, 0x8d, 0x0d, 0xb0, 0x26, 0x39, 0x00, 0xbe};
constexpr unsigned char kSortedAlloc[] = {0x48, 0x8d, 0x0d, 0x2c, 0x26, 0x39, 0x00, 0xbe};
constexpr unsigned char kAllocAlign[] = {0xba, 0x04, 0x00, 0x00, 0x00};
// the four numbers as the 1.02 image holds them (the stand-in image test writes these; the capacity is read, not checked)
constexpr unsigned char kBaseFillCapacity[] = {0x20, 0x03, 0x00, 0x00};
constexpr unsigned char kBaseFullCapacity[] = {0x20, 0x03, 0x00, 0x00};
constexpr unsigned char kBaseEntriesBytes[] = {0x00, 0x8a, 0x02, 0x00};
constexpr unsigned char kBaseSortedBytes[] = {0x20, 0x50, 0x00, 0x00};
// the count: n = [+0x170]; [+0x170] = n + 1
constexpr unsigned char kCount[] = {0x41, 0x8b, 0x8f, 0x70, 0x01, 0x00, 0x00, 0x8d, 0x41, 0x01, 0x41, 0x89, 0x87, 0x70, 0x01, 0x00, 0x00};
// the entry set-up: name into the cache, its hash at +8 (name hash (0, name, 1))
constexpr unsigned char kSetUpName[] = {0x49, 0x89, 0xd7, 0xe8, 0xf2, 0xf5, 0xff, 0xff, 0x48, 0x89, 0xc3, 0x49, 0x89,
                                        0x1f, 0x31, 0xff, 0xba, 0x01, 0x00, 0x00, 0x00, 0x48, 0x89, 0xde, 0x48, 0x8d,
                                        0x05, 0x4b, 0x87, 0x61, 0x00, 0xff, 0x10};
// ... then: u32 +8 = hash, u16 +0xc = 1, u32 +0x16 = 0, u64 +0xe = 0, u64 +0xa8, +0xa0, +0xc8, +0xc0 (and +0xb8) = 0
constexpr unsigned char kSetUpFields[] = {
    0x43, 0x89, 0x44, 0x34, 0x08, 0x66, 0x43, 0xc7, 0x44, 0x34, 0x0c, 0x01, 0x00, 0x43, 0xc7, 0x44, 0x34, 0x16, 0x00, 0x00,
    0x00, 0x00, 0x4b, 0xc7, 0x44, 0x34, 0x0e, 0x00, 0x00, 0x00, 0x00, 0x4b, 0xc7, 0x84, 0x34, 0xa8, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x4b, 0xc7, 0x84, 0x34, 0xa0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4b, 0xc7, 0x84, 0x34, 0xc8,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4b, 0xc7, 0x84, 0x34, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
// the heap object set-up and its memory (object in the frame at +0x220)
constexpr unsigned char kHeapCalls1[] = {0x31, 0xdb, 0x48, 0x8d, 0xbc, 0x24, 0x20, 0x02, 0x00, 0x00, 0x31, 0xf6, 0xe8, 0x98, 0x0e, 0xcb, 0xff};
constexpr unsigned char kHeapCalls2[] = {0x48, 0x8d, 0xbc, 0x24, 0x20, 0x02, 0x00, 0x00, 0x4c, 0x89, 0xf6, 0x48, 0x89, 0xda, 0xe8, 0x10, 0x14, 0xcb, 0xff};
// the reader's call: (entry, text after the level-name line, -, 0)
constexpr unsigned char kReadCall[] = {0x31, 0xc9, 0x48, 0x8b, 0x7c, 0x24, 0x28, 0x4c, 0x89, 0xee, 0xe8, 0x8c, 0xa9, 0x1a, 0x00};
// the sort: (pointers [+0x180], count [+0x170], 8, order 0x10f0530)
constexpr unsigned char kSortCall[] = {0x49, 0x8b, 0xbf, 0x80, 0x01, 0x00, 0x00, 0x41, 0x8b, 0xb7, 0x70, 0x01, 0x00, 0x00, 0x48, 0x8d,
                                       0x0d, 0xe8, 0x61, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x2e, 0x2d, 0x2b, 0x00};
// the name cache's room check: size = [[0x1b24b80] + 0x4c74], in use = [0x1d6115c], length + in use + 1 < size
constexpr unsigned char kCacheRoom[] = {0x48, 0x8d, 0x05, 0x12, 0xb5, 0xa3, 0x00, 0x48, 0x8b, 0x00, 0x44, 0x8b, 0xa8, 0x74, 0x4c,
                                        0x00, 0x00, 0x4c, 0x89, 0xf7, 0xe8, 0xd0, 0x30, 0x2b, 0x00, 0x49, 0x89, 0xc7, 0x8b, 0x05,
                                        0xd3, 0x7a, 0xc7, 0x00, 0x41, 0x8d, 0x4c, 0x07, 0x01, 0x44, 0x39, 0xe9, 0x72, 0x5e};
// the reader's push: stack = [TCB + [0x16e2f28]], depth [stack + 0x730] below 0x2e
constexpr unsigned char kPushStack[] = {0x48, 0x03, 0x05, 0xf7, 0xe2, 0x44, 0x00, 0x48, 0x8b, 0x18};
constexpr unsigned char kPushDepth[] = {0x8b, 0x83, 0x30, 0x07, 0x00, 0x00, 0x83, 0xf8, 0x2e};
// first bytes of the functions called
constexpr unsigned char kReadEntryStart[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                             0x53, 0x48, 0x81, 0xec, 0xe8, 0x14, 0x00, 0x00, 0x49, 0x89, 0xce, 0x49};
constexpr unsigned char kHeapSetUpStart[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                             0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18, 0x49, 0x89, 0xff};
constexpr unsigned char kHeapMemoryStart[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                              0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18, 0x48, 0x89, 0xd3};
constexpr unsigned char kFindLevelStart[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                             0x41, 0x54, 0x53, 0x50, 0x41, 0x89, 0xf6, 0x48, 0x89, 0xfb};
constexpr unsigned char kCacheNameStart[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                             0x53, 0x48, 0x83, 0xec, 0x18, 0x49, 0x89, 0xfe, 0x4c, 0x8d, 0x25, 0x5d};
const Site kSites[] = {
    {0x10e9d20, kFill, sizeof kFill},
    {0x10e9d45, kFillLoop, sizeof kFillLoop},
    {0x10ea0a7, kFull, sizeof kFull},
    {0x10eb004, kEntriesAlloc, sizeof kEntriesAlloc},
    {0x10eb010, kAllocAlign, sizeof kAllocAlign},
    {0x10eb088, kSortedAlloc, sizeof kSortedAlloc},
    {0x10eb094, kAllocAlign, sizeof kAllocAlign},
    {0x10e9f7e, kCount, sizeof kCount},
    {0x10e9fb6, kSetUpName, sizeof kSetUpName},
    {0x10e9fd7, kSetUpFields, sizeof kSetUpFields},
    {0x10e9d47, kHeapCalls1, sizeof kHeapCalls1},
    {0x10e9d8d, kHeapCalls2, sizeof kHeapCalls2},
    {0x10ea215, kReadCall, sizeof kReadCall},
    {0x10ea333, kSortCall, sizeof kSortCall},
    {0x10e9667, kCacheRoom, sizeof kCacheRoom},
    {0x1294c2a, kPushStack, sizeof kPushStack},
    {0x1294c6e, kPushDepth, sizeof kPushDepth},
    {kReadEntry, kReadEntryStart, sizeof kReadEntryStart},
    {kHeapSetUp, kHeapSetUpStart, sizeof kHeapSetUpStart},
    {kHeapMemory, kHeapMemoryStart, sizeof kHeapMemoryStart},
    {kFindLevel, kFindLevelStart, sizeof kFindLevelStart},
    {kCacheName, kCacheNameStart, sizeof kCacheNameStart},
};

// the numbers read from the image, with their 1.02 values (for the stand-in image test)
const Site kNumbers[] = {
    {kFillCapacity, kBaseFillCapacity, sizeof kBaseFillCapacity},
    {kFullCapacity, kBaseFullCapacity, sizeof kBaseFullCapacity},
    {kEntriesBytes, kBaseEntriesBytes, sizeof kBaseEntriesBytes},
    {kSortedBytes, kBaseSortedBytes, sizeof kBaseSortedBytes},
};

unsigned char *g_image = nullptr;
uint32_t g_capacity = 0;
std::string g_unavailable = "not installed";   // why there is no updater (for the level sync's log line)
GuestTcb g_tcb = nullptr;

template <typename T> T &at(uint64_t offset) { return *reinterpret_cast<T *>(g_image + offset); }
template <typename F> F fn(uint64_t offset) { return reinterpret_cast<F>(g_image + offset); }

// the level id the level manager finds a level by (0x10eb1d0 compares it with a level object's +0x74): CRC-32 of the
// name, MSB first, polynomial 0x04c11db7, no initial or final xor (the helper finds the "net" level as 0x4240ef2e)
uint32_t level_id(const std::string &name) {
    uint32_t crc = 0;
    for (unsigned char c : name) {
        crc ^= uint32_t(c) << 24;
        for (int i = 0; i < 8; ++i) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04c11db7u : crc << 1;
    }
    return crc;
}

// the entry of this name in the table, or null
unsigned char *find_entry(unsigned char *manager, const std::string &name) {
    const uint32_t count = *reinterpret_cast<uint32_t *>(manager + kEntryCount);
    unsigned char *entries = *reinterpret_cast<unsigned char **>(manager + kEntries);
    if (!entries || count > g_capacity) return nullptr;
    for (uint32_t i = 0; i < count; ++i) {
        unsigned char *e = entries + uint64_t(i) * kEntrySize;
        const char *n = *reinterpret_cast<const char **>(e);
        if (n && name == n) return e;
    }
    return nullptr;
}

// what the boot loader's entry set-up leaves: no lists, no counts, only the initialised flag (the reader adds its
// "read" flag 2); name and hash stay
void clear_entry(unsigned char *e) {
    *reinterpret_cast<uint16_t *>(e + 0xc) = 1;
    std::memset(e + 0xe, 0, 8);
    std::memset(e + 0x16, 0, 4);
    for (uint64_t off : {0xa0, 0xa8, 0xb8, 0xc0, 0xc8}) std::memset(e + off, 0, 8);
}

// The updater (runtime_level_sync.h): every check first, then the changes.
bool update(int game, const level_sync::RegistryChange &change, std::string &why) {
    if (game != 3 || !g_image) {
        why = "not Uncharted 3";
        return false;
    }
    unsigned char *manager = g_image + kLevelManager;
    const uint32_t count = *reinterpret_cast<uint32_t *>(manager + kEntryCount);
    unsigned char *entries = *reinterpret_cast<unsigned char **>(manager + kEntries);
    unsigned char **sorted = *reinterpret_cast<unsigned char ***>(manager + kSorted);
    if (!entries || !sorted || count == 0 || count > g_capacity) {
        why = "no level table";
        return false;
    }
    if (count + change.added.size() > g_capacity) {
        why = "the level table is full";
        return false;
    }
    // the reader runs on this thread: it must be a game thread with room on its allocator stack
    const uint64_t *tcb = g_tcb ? g_tcb() : nullptr;
    const int64_t stack_offset = at<int64_t>(kAllocStackOffset);
    const unsigned char *alloc_stack =
        tcb && stack_offset > -0x100000 && stack_offset < 0x100000
            ? *reinterpret_cast<const unsigned char *const *>(reinterpret_cast<const unsigned char *>(tcb) + stack_offset)
            : nullptr;
    if (!alloc_stack || *reinterpret_cast<const uint32_t *>(alloc_stack + kAllocDepth) + 1 >= kAllocMaxDepth) {
        why = "not on a game thread";
        return false;
    }
    const auto find_level = fn<FindLevel>(kFindLevel);
    // room in the name cache (each new name takes its length + 1): at most every distinct word of the entries is new
    size_t lines = 0;
    std::set<std::string> words;
    auto count_text = [&](const level_sync::LevelEntry &e) {
        words.insert(e.name);
        for (char c : e.body) lines += c == '\n';
        lines += 1;
        size_t i = 0;
        while (i < e.body.size()) {
            while (i < e.body.size() && std::isspace(static_cast<unsigned char>(e.body[i]))) ++i;
            size_t j = i;
            while (j < e.body.size() && !std::isspace(static_cast<unsigned char>(e.body[j]))) ++j;
            if (j > i) words.insert(e.body.substr(i, j - i));
            i = j;
        }
    };
    for (const auto &e : change.changed) {
        count_text(e);
        if (!find_entry(manager, e.name)) {
            why = "level entry " + e.name + " is not in the table";
            return false;
        }
        if (find_level(manager, level_id(e.name))) {
            why = "level " + e.name + " is loaded";
            return false;
        }
    }
    for (const auto &e : change.added) {
        count_text(e);
        if (e.name.size() >= kMaxNameLength) {
            why = "level name " + e.name + " is too long";
            return false;
        }
        if (find_entry(manager, e.name) || find_level(manager, level_id(e.name))) {
            why = "level " + e.name + " is known already";
            return false;
        }
    }
    const unsigned char *settings = at<const unsigned char *>(kSettings);
    if (!settings) {
        why = "no name cache";
        return false;
    }
    const uint64_t cache_size = *reinterpret_cast<const uint32_t *>(settings + kCacheSize);
    const uint64_t cache_used = at<uint32_t>(kCacheUsed);
    size_t bytes = 0;
    for (const std::string &w : words) bytes += w.size() + 1;
    if (cache_used + bytes >= cache_size) {
        why = "the name cache is too full";
        return false;
    }
    if (!at<NameHash>(kNameHashSlot)) {
        why = "no name hash";
        return false;
    }

    // the lists' memory: a heap object of the game's kind over a block that is never given back. Per entry at most
    // seven lists; per line at most 12 bytes of them; generous room for the heap's own records
    const uint64_t heap_bytes = 0x10000 + 64 * lines + 1024 * (change.changed.size() + change.added.size());
    void *object = ::operator new(kHeapObject, std::align_val_t(64), std::nothrow);
    void *memory = ::operator new(heap_bytes, std::align_val_t(64), std::nothrow);
    if (!object || !memory) {
        why = "out of memory";
        return false;
    }
    std::memset(object, 0, kHeapObject);
    std::memset(memory, 0, heap_bytes);
    fn<HeapSetUp>(kHeapSetUp)(object, 0);
    fn<HeapMemory>(kHeapMemory)(object, memory, heap_bytes);

    const auto read_entry = fn<ReadEntry>(kReadEntry);
    // the texts the reader reads stay too (the reader keeps names in the cache, but nothing it keeps may point into a
    // text that goes away)
    auto keep_text = [](const std::string &body) {
        char *t = static_cast<char *>(::operator new(body.size() + 1, std::nothrow));
        if (t) std::memcpy(t, body.c_str(), body.size() + 1);
        return t;
    };
    // the reader reads up to the next entry or the end: all of the entry's text, else something is not as expected
    auto read_whole = [&](unsigned char *entry, const char *text, const level_sync::LevelEntry &e) {
        const int read = read_entry(entry, text, 0, object);
        if (read >= 0 && size_t(read) == e.body.size() && (*reinterpret_cast<uint16_t *>(entry + 0xc) & 2)) return true;
        why = "level entry " + e.name + " read " + std::to_string(read) + " of " + std::to_string(e.body.size()) + " bytes";
        return false;
    };
    for (const auto &e : change.changed) {
        char *text = keep_text(e.body);
        if (!text) {
            why = "out of memory";
            return false;
        }
        unsigned char *entry = find_entry(manager, e.name);
        clear_entry(entry);
        if (!read_whole(entry, text, e)) return false;
    }
    bool ok = true;
    if (!change.added.empty()) {
        // a new entry stays in the table even when its read goes wrong: the pointers are sorted again either way
        for (const auto &e : change.added) {
            char *text = keep_text(e.body);
            if (!text) {
                why = "out of memory";
                ok = false;
                break;
            }
            uint32_t &n = *reinterpret_cast<uint32_t *>(manager + kEntryCount);
            unsigned char *entry = entries + uint64_t(n) * kEntrySize;
            const char *name = fn<CacheName>(kCacheName)(e.name.c_str());
            *reinterpret_cast<const char **>(entry) = name;
            *reinterpret_cast<uint32_t *>(entry + 8) = at<NameHash>(kNameHashSlot)(0, name, 1);
            *reinterpret_cast<uint16_t *>(entry + 0xc) = 1;
            clear_entry(entry);
            sorted[n] = entry;
            ++n;
            if (!read_whole(entry, text, e)) {
                ok = false;
                break;
            }
        }
        fn<Sort>(kSort)(sorted, *reinterpret_cast<uint32_t *>(manager + kEntryCount), 8, fn<Order>(kOrder));
    }
    return ok;
}

}  // namespace

bool install_level_defs(unsigned char *image, uint64_t size) {
    g_image = nullptr;
    g_capacity = 0;
    auto refuse = [](const std::string &why) {
        g_unavailable = why;
        std::printf("Uncharted 3: the level sync's level table updater is off: %s\n", why.c_str());
        std::fflush(stdout);
        return false;
    };
    g_unavailable = "not the Uncharted 3 1.02 image";
    if (!image || size < kSortedBytes + 4) return false;
    uint64_t differ = kNotFound;
    unsigned same = 0;
    for (const Site &s : kSites) {
        if (s.at + s.length <= size && std::memcmp(image + s.at, s.bytes, s.length) == 0) ++same;
        else if (differ == kNotFound) differ = s.at;
    }
    if (!same) return false;   // another game's image: no line
    if (differ != kNotFound) {
        char at[24];
        std::snprintf(at, sizeof at, "%#llx", static_cast<unsigned long long>(differ));
        return refuse(std::string("the game's bytes at ") + at + " differ from the expected ones");
    }
    auto u32 = [&](uint64_t at) {
        uint32_t v;
        std::memcpy(&v, image + at, 4);
        return v;
    };
    const uint32_t capacity = u32(kFillCapacity);
    if (capacity < kBaseEntries || capacity > kMostEntries || u32(kFullCapacity) != capacity ||
        u32(kEntriesBytes) != capacity * kEntrySize || u32(kSortedBytes) < capacity * 8 || u32(kSortedBytes) > kMostEntries * 8) {
        char text[160];
        std::snprintf(text, sizeof text, "the level table's sizes do not agree (capacity %#x and %#x, arrays %#x and %#x bytes)",
                      capacity, u32(kFullCapacity), u32(kEntriesBytes), u32(kSortedBytes));
        return refuse(text);
    }
    if (switched_off("UNCHARTED_U3_LEVEL_TABLE_UPDATE")) return refuse("UNCHARTED_U3_LEVEL_TABLE_UPDATE=0");
    g_image = image;
    g_capacity = capacity;
    g_unavailable.clear();
    std::printf("Uncharted 3: the server's level registry goes into the running game's level table after the multiplayer "
                "sync (%u entries at most)\n",
                capacity);
    std::fflush(stdout);
    return true;
}

LevelTableUpdater level_table_updater() { return g_image ? update : nullptr; }
const char *level_table_unavailable() { return g_unavailable.c_str(); }
void set_guest_tcb(GuestTcb tcb) { g_tcb = tcb; }

void level_defs_sites(void (*each)(uint64_t at, const unsigned char *bytes, size_t length)) {
    for (const Site &site : kSites) each(site.at, site.bytes, site.length);
    for (const Site &site : kNumbers) each(site.at, site.bytes, site.length);
}

}  // namespace u3fix
