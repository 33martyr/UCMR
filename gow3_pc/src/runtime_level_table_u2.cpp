// runtime_level_table_u2.cpp - Uncharted 2 multiplayer: the server's new level entries go into the running game's
// level table after the Multiplayer entry's sync (runtime_level_sync.cpp), so the game goes on into multiplayer as PS3
// does instead of asking for a restart.
//
// The game reads its level registry (pak22_ps4.txt) once at boot into the level manager's table (level manager
// 0x1130390: entry count u32 at +0x5bd0, the 0x200 entries of 0x120 bytes at +0x5bd8; the entries' pointers, sorted
// for lookups, in the array at 0x14c39d0). The first sync after an import without server data adds the server's
// map entries ("level-name <map>-multi-pak" with a "package <map>-multi-pak-ingame" line and "package-ts" texture
// lines) and changes one (stage-multi-pak: its actor lines replaced by package-ts lines). This updater puts each new
// entry where the boot reader puts a new one and reads a changed one again in its place (as the boot reader does with
// a level-name it meets twice), with what the boot reader does with those lines:
//   level-name   the name in the game's name cache (0x568090), its name hash ([0x10666c8](0, name, 1)) at +8, the
//                initialised flag 1 (u16 +0xc); the counts at +0xe..+0x17 and the lists at +0x98, +0xa0, +0x118 empty
//   package      the first word after the key; a name of at least 7 characters ending in "ingame" gets "10" added
//                (127 characters at most); a name starting with "main/pak" loses its first 11 characters; the result,
//                from the name cache, joins the package list (u16 count +0xe, 8-byte slots from +0x18, 16 at most)
//   package-ts   only while the game's texture-streaming switch (byte 0x1059640 + 0x39b7) is on: as package, and the
//                name joins the level manager's texture dictionary list (+0x5c08, 16-byte records of hash and name,
//                count s32 +0x5cf8, 15 at most) unless its hash is there already
//   actor        unless the switch pair at 0x1059640 + 0x488d/0x488e is (on, off), when the boot reader skips them: the
//                first word after the key as it is, from the name cache, joins the actor list (u16 count +0x10, 128 at
//                most; names +0x98, their name hashes +0xa0, in lists of their own)
//   other lines  ignored, as the boot reader does with level-id and comments
// then sorts the pointers again with the game's own sort (0xde6e80) and order (0x56e600). A changed entry's old lists
// are left where they are. An entry with cache, module or sound-bank lines, a removed entry, a changed entry
// whose level or one of whose packages the level manager has loaded (its package table), a new name already known,
// or a full table, name cache (0xb400 bytes, in use u32 0x14b8558), name map (free nodes from 0x14c3968) or
// dictionary list: nothing is changed and the sync asks for a restart as before. Found by the exact bytes at each address (PS4 1.02 only).
// UNCHARTED_U2_LEVEL_TABLE_UPDATE=0 leaves the table alone (a restart reads the new registry).
//
// u2_level_caps_install gives the boot reader more room before the game starts. The game's table holds 0x200 entries
// (its reader stops with an assert at the 0x200th; past it the entries run beyond the block) and its name cache 0xb400
// bytes (every distinct level, package, actor, cache and sound-bank name of the registry, with its 0 byte; past it the
// names run over the name map after it). A server's levels on top of the base import's 470 pass the table's room
// (one server: 529 levels; their names, 44,533 bytes, come close to the cache's). The raise changes, each found by its
// exact bytes:
//   0x5691e3  the table block: the reader's allocation (0x24000 bytes, heap 5) becomes our own zeroed block of 0x400
//             entries (rax holds it as the call's result did; the rest of the replaced call jumped over)
//   0x56923b  the loop that puts every entry's address in the sorted pointer array (room for 0x800) ends after 0x400
//   0x569832  the reader's "table full" check: 0x400
//   0x5683a9, 0x5683d3  the name cache's start (a found name, a new name) moves to our 0x20000-byte cache
//   0x5683fe  the cache's "full" check: 0x20000
// Nothing else reads the table block's size or the cache's start (the names are kept as offsets into it).
// UNCHARTED_U2_LEVEL_CAPS=0 leaves the game's room as it is.
#include "runtime_level_sync.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace level_sync {

namespace {

constexpr uint64_t kLevelManager = 0x1130390;
constexpr uint64_t kEntryCount = 0x5bd0, kEntries = 0x5bd8;   // level manager fields
constexpr uint64_t kDictRecords = 0x5c08, kDictCount = 0x5cf8;
constexpr uint64_t kEntrySize = 0x120;
constexpr int32_t kMaxDictionaries = 15;
constexpr unsigned kMaxPackages = 16;
constexpr size_t kTokenBuffer = 0x80;
constexpr unsigned kMaxActors = 128;
constexpr uint64_t kActorsOff = 0x1059640 + 0x488d;   // with +0x488e off: the boot reader skips actor lines
constexpr uint64_t kSorted = 0x14c39d0;
constexpr uint64_t kTextureStreaming = 0x1059640 + 0x39b7;
constexpr uint64_t kCacheName = 0x568090;
constexpr uint64_t kNameHashSlot = 0x10666c8;
constexpr uint64_t kCacheUsed = 0x14b8558;
constexpr uint64_t kNameMapReady = 0x14c39a0;   // the name map is set up (non-zero)
constexpr uint64_t kNameMapFree = 0x14c3968;    // first free node, each node's first word the next
constexpr uint64_t kSort = 0xde6e80;
constexpr uint64_t kOrder = 0x56e600;

using CacheName = __attribute__((sysv_abi)) const char *(*)(const char *);
using NameHash = __attribute__((sysv_abi)) uint32_t (*)(uint64_t, const char *, uint64_t);
using Order = __attribute__((sysv_abi)) int (*)(const void *, const void *);
using Sort = __attribute__((sysv_abi)) void (*)(void *, uint64_t, uint64_t, Order);

// The bytes each address must hold (Uncharted 2 PS4 1.02): the boot call with the level manager, the boot reader's
// table checks, pointer fill, entry set-up, name hash and lookup by hash, the package and package-ts handling, the
// texture dictionary list, the name cache, the sort and the name map's free node.
constexpr unsigned char kBootCall[] = {0x48, 0x8d, 0x3d, 0xd2, 0x8c, 0xd3, 0x00, 0xe8, 0x6d, 0x1a, 0x17, 0x00};
constexpr unsigned char kCountCheck[] = {0x41, 0x83, 0xbd, 0xd0, 0x5b, 0x00, 0x00, 0x00};
constexpr unsigned char kTableCheck[] = {0x49, 0x83, 0xbd, 0xd8, 0x5b, 0x00, 0x00, 0x00, 0x74};
constexpr unsigned char kSortedFill[] = {0x49, 0x8b, 0x85, 0xd8, 0x5b, 0x00, 0x00, 0x48, 0x81, 0xc2, 0x20, 0x01,
    0x00, 0x00, 0x48, 0x83, 0xc1, 0x08, 0x48, 0x01, 0xd0, 0x48, 0x89, 0x01, 0x48, 0x81, 0xfa, 0xe0, 0x3e, 0x02, 0x00,
    0x75, 0xdf};
constexpr unsigned char kNameHash[] = {0x31, 0xff, 0xba, 0x01, 0x00, 0x00, 0x00, 0x48, 0x89, 0xc6, 0x48, 0x8d, 0x05,
    0xc7, 0xd0, 0xaf, 0x00, 0xff, 0x10, 0x41, 0x89, 0xc6, 0x41, 0x8b, 0x85, 0xd0, 0x5b, 0x00, 0x00, 0x4d, 0x8b, 0xad,
    0xd8, 0x5b, 0x00, 0x00};
constexpr unsigned char kFindByHash[] = {0x44, 0x39, 0x72, 0x08, 0x0f, 0x84, 0xc5, 0x01, 0x00, 0x00, 0x49, 0xff,
    0xc4, 0x48, 0x81, 0xc2, 0x20, 0x01, 0x00, 0x00, 0x41, 0x39, 0xc4, 0x72, 0xe7};
constexpr unsigned char kTsSwitch[] = {0x48, 0x8d, 0x05, 0x72, 0xff, 0xae, 0x00, 0x80, 0xb8, 0xb7, 0x39, 0x00, 0x00,
    0x00, 0x0f, 0x84, 0x39, 0x04, 0x00, 0x00};
constexpr unsigned char kTsToken[] = {0x31, 0xc0, 0x4c, 0x89, 0xff, 0x48, 0x8d, 0x35, 0x1b, 0xd2, 0x91, 0x00, 0x4c,
    0x89, 0xe2, 0xe8, 0x0e, 0xda, 0x87, 0x00};
constexpr unsigned char kIngame[] = {0xbe, 0x80, 0x00, 0x00, 0x00, 0x41, 0xb8, 0x0a, 0x00, 0x00, 0x00, 0x31, 0xc0,
    0x4c, 0x89, 0xe7, 0x48, 0x8d, 0x15, 0xed, 0xd1, 0x91, 0x00, 0x4c, 0x89, 0xe1, 0xe8, 0xfb, 0xcc, 0x87, 0x00};
constexpr unsigned char kMainPak[] = {0x8a, 0x8c, 0x24, 0x20, 0x02, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0x48,
    0x8d, 0xb4, 0x24, 0x21, 0x02, 0x00, 0x00, 0x48, 0x8d, 0x05, 0xcf, 0xd1, 0x91, 0x00, 0x84, 0xc9, 0x0f};
constexpr unsigned char kAfterPrefix[] = {0x48, 0x8d, 0xbc, 0x24, 0x2b, 0x02, 0x00, 0x00};
constexpr unsigned char kEntrySetUp[] = {0x4b, 0x8d, 0x04, 0xe4, 0x48, 0xc1, 0xe0, 0x05, 0x48, 0x8b, 0x4c, 0x24,
    0x58, 0x49, 0x89, 0x4c, 0x05, 0x00, 0x45, 0x89, 0x74, 0x05, 0x08, 0x66, 0x41, 0xc7, 0x44, 0x05, 0x0c, 0x01, 0x00,
    0x49, 0xc7, 0x84, 0x05, 0x18, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0x41, 0xc7, 0x44, 0x05, 0x16, 0x00,
    0x00, 0x49, 0xc7, 0x44, 0x05, 0x0e, 0x00, 0x00, 0x00, 0x00, 0x49, 0xc7, 0x84, 0x05, 0xa0, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x49, 0xc7, 0x84, 0x05, 0x98, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
constexpr unsigned char kPackageToken[] = {0x31, 0xc0, 0x4c, 0x89, 0xff, 0x48, 0x8d, 0x35, 0xfc, 0xcf, 0x91, 0x00,
    0x4c, 0x89, 0xe2, 0xe8, 0xc4, 0xd7, 0x87, 0x00};
constexpr unsigned char kPackageStore[] = {0xe8, 0x9e, 0xe4, 0xff, 0xff, 0x48, 0x8b, 0x4c, 0x24, 0x68, 0x48, 0x89,
    0xca, 0x0f, 0xb7, 0x4a, 0x0e, 0x48, 0x89, 0x44, 0xca, 0x18, 0x66, 0xff, 0x42, 0x0e};
constexpr unsigned char kDictFind[] = {0x41, 0x8b, 0x85, 0xf8, 0x5c, 0x00, 0x00, 0x48, 0x8b, 0x4c, 0x24, 0x50, 0x85,
    0xc0, 0x7e, 0x50, 0x44, 0x39, 0x21, 0x74, 0x79, 0xff, 0xc3, 0x48, 0x83, 0xc1, 0x10, 0x39, 0xc3, 0x7c, 0xf1, 0x83};
constexpr unsigned char kDictAdd[] = {0x41, 0x8b, 0x85, 0xf8, 0x5c, 0x00, 0x00, 0x48, 0x98, 0x48, 0xc1, 0xe0, 0x04,
    0x45, 0x89, 0xa4, 0x05, 0x08, 0x5c, 0x00, 0x00, 0x49, 0x63, 0x85, 0xf8, 0x5c, 0x00, 0x00, 0x48, 0x89, 0xc1, 0x48,
    0xc1, 0xe1, 0x04, 0x4d, 0x89, 0xb4, 0x0d, 0x10, 0x5c, 0x00, 0x00, 0x8d, 0x40, 0x01, 0x41};
constexpr unsigned char kCacheNameStart[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x48, 0x83, 0xec,
    0x18, 0x49, 0x89, 0xfe, 0x4c, 0x8b, 0x3d, 0x59, 0x2b, 0xae, 0x00, 0x49, 0x8b, 0x07, 0x48, 0x89, 0x45, 0xe0};
constexpr unsigned char kCacheRoom[] = {0x8b, 0x05, 0x88, 0x01, 0xf5, 0x00, 0x48, 0x8d, 0x1d, 0x89, 0x01, 0xf5, 0x00,
    0x48, 0x01, 0xc3, 0x48, 0x89, 0xdf, 0x4c, 0x89, 0xf6, 0xe8, 0xdb, 0xe1, 0x87, 0x00, 0x4c, 0x89, 0xf7, 0xe8, 0xa3,
    0xe0, 0x87, 0x00, 0x8b, 0x0d, 0x65, 0x01, 0xf5, 0x00, 0x8d, 0x44, 0x08, 0x01, 0x89, 0x05, 0x5b, 0x01, 0xf5, 0x00,
    0x3d, 0x00, 0xb4, 0x00, 0x00};
constexpr unsigned char kSortCall[] = {0x41, 0x8b, 0xb5, 0xd0, 0x5b, 0x00, 0x00, 0x48, 0x8d, 0x3d, 0x47, 0x99, 0xf5,
    0x00, 0x48, 0x8d, 0x0d, 0x70, 0x45, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0xe6, 0xcd, 0x87, 0x00};
constexpr unsigned char kFreeNode[] = {0x49, 0x8b, 0x46, 0x08, 0x8b, 0x75, 0xc8, 0x48, 0x8b, 0x08, 0x49, 0x89, 0x4e,
    0x08, 0x89, 0x70, 0x10};

struct Site {
    uint64_t at;
    const unsigned char *bytes;
    size_t length;
};
const Site kSites[] = {
    {0x3f76b7, kBootCall, sizeof kBootCall},
    {0x569165, kCountCheck, sizeof kCountCheck},
    {0x5691a4, kTableCheck, sizeof kTableCheck},
    {0x569220, kSortedFill, sizeof kSortedFill},
    {0x5695f0, kNameHash, sizeof kNameHash},
    {0x569630, kFindByHash, sizeof kFindByHash},
    {0x5696c7, kTsSwitch, sizeof kTsSwitch},
    {0x5696de, kTsToken, sizeof kTsToken},
    {0x569716, kIngame, sizeof kIngame},
    {0x569735, kMainPak, sizeof kMainPak},
    {0x569788, kAfterPrefix, sizeof kAfterPrefix},
    {0x56988b, kEntrySetUp, sizeof kEntrySetUp},
    {0x569928, kPackageToken, sizeof kPackageToken},
    {0x569bed, kPackageStore, sizeof kPackageStore},
    {0x569c60, kDictFind, sizeof kDictFind},
    {0x569cb9, kDictAdd, sizeof kDictAdd},
    {0x568090, kCacheNameStart, sizeof kCacheNameStart},
    {0x5683ca, kCacheRoom, sizeof kCacheRoom},
    {0x56a07b, kSortCall, sizeof kSortCall},
    {0x56e58f, kFreeNode, sizeof kFreeNode},
};

// The room the boot reader has (u2_level_caps_install): the game's, or the raised one with the bytes it changed.
constexpr uint32_t kGameEntries = 0x200, kGameNameBytes = 0xb400;
constexpr uint32_t kRaisedEntries = 0x400, kRaisedNameBytes = 0x20000;
constexpr uint32_t kSortedRoom = 0x800;   // the sorted pointer array at 0x14c39d0 (the next data at 0x14c79d0)
static_assert(kRaisedEntries <= kSortedRoom, "the sorted pointer array holds every entry");
// the reader's table allocation (heap 5, 0x24000 bytes, alignment 0x10) and the store of its result
constexpr unsigned char kTableAlloc[] = {0xc7, 0x84, 0x24, 0xe8, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x48, 0x8d,
    0xb4, 0x24, 0xe8, 0x00, 0x00, 0x00, 0xbf, 0x00, 0x40, 0x02, 0x00, 0xba, 0x10, 0x00, 0x00, 0x00, 0xe8, 0xeb, 0xa1,
    0x5c, 0x00, 0x49, 0x89, 0x85, 0xd8, 0x5b, 0x00, 0x00};
constexpr size_t kTableAllocCall = 34;   // the bytes up to the store
// the end of the pointer fill: entry 0x1ff's offset (0x1ff * 0x120)
constexpr unsigned char kFillEnd[] = {0x48, 0x01, 0xd0, 0x48, 0x89, 0x01, 0x48, 0x81, 0xfa, 0xe0, 0x3e, 0x02, 0x00, 0x75,
    0xdf};
constexpr unsigned char kTableFull[] = {0x3d, 0x00, 0x02, 0x00, 0x00, 0x72, 0x53};
// a found name: its offset + the cache's start; a new name: the cache's use + its start; the full check
constexpr unsigned char kNameFound[] = {0x8b, 0x40, 0x14, 0x48, 0x8d, 0x1d, 0xb3, 0x01, 0xf5, 0x00, 0x48, 0x01, 0xc3,
    0xe9, 0x84, 0x00, 0x00};
constexpr unsigned char kNameNew[] = {0x8b, 0x05, 0x88, 0x01, 0xf5, 0x00, 0x48, 0x8d, 0x1d, 0x89, 0x01, 0xf5, 0x00,
    0x48, 0x01, 0xc3};
constexpr unsigned char kNameFull[] = {0x3d, 0x00, 0xb4, 0x00, 0x00, 0x72, 0x35};
const Site kCapSites[] = {
    {0x5691e3, kTableAlloc, sizeof kTableAlloc},
    {0x569232, kFillEnd, sizeof kFillEnd},
    {0x569831, kTableFull, sizeof kTableFull},
    {0x5683a3, kNameFound, sizeof kNameFound},
    {0x5683ca, kNameNew, sizeof kNameNew},
    {0x5683fd, kNameFull, sizeof kNameFull},
};
U2LevelCaps g_caps{kGameEntries, kGameNameBytes};
uint64_t g_raised_from[8], g_raised_to[8];   // the byte ranges the raise wrote
size_t g_raised = 0;

// a byte of the updater's sites the raise changed (the updater reads the room from g_caps)
bool raised(uint64_t at) {
    for (size_t i = 0; i < g_raised; ++i)
        if (at >= g_raised_from[i] && at < g_raised_to[i]) return true;
    return false;
}

bool site_holds(const unsigned char *image, uint64_t size, const Site &s) {
    if (s.at + s.length > size) return false;
    for (size_t i = 0; i < s.length; ++i)
        if (image[s.at + i] != s.bytes[i] && !raised(s.at + i)) return false;
    return true;
}

unsigned char *g_image = nullptr;

template <typename T> T &at(uint64_t offset) { return *reinterpret_cast<T *>(g_image + offset); }
template <typename F> F fn(uint64_t offset) { return reinterpret_cast<F>(g_image + offset); }

bool is_space(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

// the word the boot reader's "<key> %s" scan gives: after the key, blanks skipped, up to the next blank
bool token(const std::string &line, size_t key, std::string &out) {
    size_t i = key;
    while (i < line.size() && is_space(line[i])) ++i;
    size_t j = i;
    while (j < line.size() && !is_space(line[j])) ++j;
    out = line.substr(i, j - i);
    return !out.empty();
}

// the boot reader's comparison of a line with a key: its first n characters
bool keyed(const std::string &line, const char *key, size_t n) { return std::strncmp(line.c_str(), key, n) == 0; }

bool update(int game, const RegistryChange &change, std::string &why);

}  // namespace

bool u2_level_lines(const LevelEntry &entry, bool texture_streaming, std::vector<U2Package> &out, std::string &why,
                    std::vector<std::string> *actors, bool actor_lines) {
    out.clear();
    if (actors) actors->clear();
    size_t start = 0;
    while (start < entry.body.size()) {
        size_t end = entry.body.find('\n', start);
        if (end == std::string::npos) end = entry.body.size();
        const std::string line = entry.body.substr(start, end - start);
        start = end + 1;
        bool ts = false;
        size_t key = 0;
        if (keyed(line, "package-ts", 10)) {
            if (!texture_streaming) continue;
            ts = true;
            key = 10;
        } else if (keyed(line, "package", 7)) {
            key = 7;
        } else if (actors && keyed(line, "actor", 5)) {
            if (!actor_lines) continue;
            std::string name;
            if (!token(line, 5, name) || name.size() >= kTokenBuffer) {
                why = "level entry " + entry.name + " has an actor line without a usable name";
                return false;
            }
            if (actors->size() >= kMaxActors) {
                why = "level entry " + entry.name + " has more than 128 actors";
                return false;
            }
            actors->push_back(name);
            continue;
        } else if (keyed(line, "actor", 5) || keyed(line, "cache", 5) || keyed(line, "module", 6) ||
                   keyed(line, "sound-bank", 10)) {
            why = "level entry " + entry.name + " has a line the updater does not read: " + line.substr(0, 40);
            return false;
        } else {
            continue;
        }
        std::string name;
        if (!token(line, key, name) || name.size() >= kTokenBuffer) {
            why = "level entry " + entry.name + " has a package line without a usable name";
            return false;
        }
        if (name.size() >= 7 && name.compare(name.size() - 6, 6, "ingame") == 0) {
            name += "10";
            if (name.size() >= kTokenBuffer) name.resize(kTokenBuffer - 1);
        }
        if (keyed(name, "main/pak", 8)) {
            if (name.size() < 11) {
                why = "level entry " + entry.name + " has a short main/pak package name";
                return false;
            }
            name.erase(0, 11);
        }
        if (out.size() >= kMaxPackages) {
            why = "level entry " + entry.name + " has more than 16 packages";
            return false;
        }
        out.push_back({name, ts});
    }
    return true;
}

RegistryUpdater u2_level_table(unsigned char *image, uint64_t size) {
    g_image = nullptr;
    for (const Site &s : kSites)   // (the bytes u2_level_caps_install raised: their new room)
        if (!site_holds(image, size, s)) return nullptr;
    const char *off = std::getenv("UNCHARTED_U2_LEVEL_TABLE_UPDATE");
    if (off && off[0] == '0') return nullptr;
    g_image = image;
    std::printf("Uncharted 2: the server's new level entries go into the running game's level table after the "
                "Multiplayer entry's sync\n");
    std::fflush(stdout);
    return update;
}

void u2_level_table_sites(void (*each)(uint64_t at, const unsigned char *bytes, size_t length)) {
    for (const Site &s : kSites) each(s.at, s.bytes, s.length);
}

U2LevelCaps u2_level_caps_install(unsigned char *image, uint64_t size, unsigned char *(*alloc_near)(size_t bytes),
                                  std::string &why) {
    static const unsigned char *raised_image = nullptr;
    if (g_raised && image == raised_image && size > 0x5691e4 && image[0x5691e3] == 0x48 && image[0x5691e4] == 0xb8) {
        why = "raised already";
        return g_caps;
    }
    g_caps = {kGameEntries, kGameNameBytes};
    g_raised = 0;
    raised_image = image;
    for (const Site &s : kCapSites)
        if (s.at + s.length > size || std::memcmp(image + s.at, s.bytes, s.length) != 0) {
            why = "not the Uncharted 2 image it was written for";
            return g_caps;
        }
    if (const char *off = std::getenv("UNCHARTED_U2_LEVEL_CAPS"); off && off[0] == '0') {
        why = "UNCHARTED_U2_LEVEL_CAPS=0";
        return g_caps;
    }
    // the cache's start is a 32-bit offset from the instruction after each lea: the cache must lie within reach
    unsigned char *names = alloc_near ? alloc_near(kRaisedNameBytes) : nullptr;
    auto displacement = [&](uint64_t next, int32_t &out) {
        const int64_t d = int64_t(reinterpret_cast<uintptr_t>(names)) - int64_t(reinterpret_cast<uintptr_t>(image + next));
        out = int32_t(d);
        return d >= INT32_MIN && d <= INT32_MAX;
    };
    int32_t found = 0, added = 0;
    if (!names || !displacement(0x5683ad, found) || !displacement(0x5683d7, added)) {
        why = "no memory for the name cache within reach of the game's code";
        return g_caps;
    }
    void *table = std::calloc(kRaisedEntries, kEntrySize);   // never given back, as the game keeps its block
    if (!table) {
        why = "no memory for the level table";
        return g_caps;
    }
    std::memset(names, 0, kRaisedNameBytes);
    auto put = [&](uint64_t at, const void *bytes, size_t n) {
        std::memcpy(image + at, bytes, n);
        g_raised_from[g_raised] = at;
        g_raised_to[g_raised++] = at + n;
    };
    // mov rax, table; jmp over the rest of the allocation call (to the store of rax)
    unsigned char block[kTableAllocCall];
    std::memset(block, 0x90, sizeof block);
    block[0] = 0x48;
    block[1] = 0xb8;
    const uint64_t t = reinterpret_cast<uintptr_t>(table);
    std::memcpy(block + 2, &t, 8);
    block[10] = 0xeb;
    block[11] = uint8_t(kTableAllocCall - 12);
    put(0x5691e3, block, sizeof block);
    const uint32_t last = (kRaisedEntries - 1) * uint32_t(kEntrySize);
    put(0x569232 + 9, &last, 4);
    put(0x569831 + 1, &kRaisedEntries, 4);
    put(0x5683a3 + 6, &found, 4);
    put(0x5683ca + 9, &added, 4);
    put(0x5683fd + 1, &kRaisedNameBytes, 4);
    g_caps = {kRaisedEntries, kRaisedNameBytes};
    std::printf("Uncharted 2: level registry room raised to %u levels and %u name bytes (the game's: %u and %u)\n",
                kRaisedEntries - 1, kRaisedNameBytes, kGameEntries - 1, kGameNameBytes);
    std::fflush(stdout);
    return g_caps;
}

U2LevelCaps u2_level_caps() { return g_caps; }

void u2_level_caps_sites(void (*each)(uint64_t at, const unsigned char *bytes, size_t length)) {
    for (const Site &s : kCapSites) each(s.at, s.bytes, s.length);
}

namespace {

// a name's id as the level manager's package table keys it (CRC-32, polynomial 0x04c11db7, MSB first, no xors)
uint32_t name_id(const char *name) {
    uint32_t crc = 0;
    for (; *name; ++name) {
        crc ^= uint32_t(static_cast<unsigned char>(*name)) << 24;
        for (int i = 0; i < 8; ++i) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04c11db7u : crc << 1;
    }
    return crc;
}

// whether the level manager has a package of this id now (its table: buckets +0x10, bucket count s32 +0x4c; a node's
// next at +0, id at +0x10; the bucket of an id: FNV-1a of its 4 bytes, the last bucket slot the end mark)
bool package_present(const unsigned char *manager, uint32_t id) {
    const unsigned char *const *buckets = *reinterpret_cast<const unsigned char *const *const *>(manager + 0x10);
    const int32_t count = *reinterpret_cast<const int32_t *>(manager + 0x4c);
    if (!buckets || count <= 0) return false;
    uint32_t h = 0x811c9dc5u;
    for (int i = 0; i < 4; ++i) h = (h ^ ((id >> (8 * i)) & 0xff)) * 0x01000193u;
    const unsigned char *node = buckets[h % uint32_t(count)];
    while (node && *reinterpret_cast<const uint32_t *>(node + 0x10) != id)
        node = *reinterpret_cast<const unsigned char *const *>(node);
    return node && node != buckets[count];
}

// Every check first, then the changes. A changed entry is read again in its place (the boot reader does that with a
// level-name it meets twice), a new one goes after the last.
bool update(int game, const RegistryChange &change, std::string &why) {
    if (game != 2 || !g_image) {
        why = "not Uncharted 2";
        return false;
    }
    unsigned char *manager = g_image + kLevelManager;
    uint32_t &count = *reinterpret_cast<uint32_t *>(manager + kEntryCount);
    unsigned char *entries = *reinterpret_cast<unsigned char **>(manager + kEntries);
    unsigned char **sorted = reinterpret_cast<unsigned char **>(g_image + kSorted);
    if (!entries || count == 0 || count >= g_caps.entries) {
        why = "no level table";
        return false;
    }
    if (count + change.added.size() >= g_caps.entries) {
        why = "the level table is full";
        return false;
    }
    const NameHash hash = at<NameHash>(kNameHashSlot);
    if (!hash || !at<uint8_t>(kNameMapReady)) {
        why = "no name cache";
        return false;
    }
    const bool streaming = at<uint8_t>(kTextureStreaming) != 0;
    int32_t dictionaries = *reinterpret_cast<int32_t *>(manager + kDictCount);
    if (dictionaries < 0 || dictionaries > kMaxDictionaries) {
        why = "no texture dictionary list";
        return false;
    }
    auto known_dictionary = [&](uint32_t h, int32_t upto) {
        for (int32_t i = 0; i < upto; ++i)
            if (*reinterpret_cast<uint32_t *>(manager + kDictRecords + 16 * uint64_t(i)) == h) return true;
        return false;
    };
    auto find_entry = [&](uint32_t h) -> unsigned char * {
        for (uint32_t i = 0; i < count; ++i)
            if (*reinterpret_cast<uint32_t *>(entries + uint64_t(i) * kEntrySize + 8) == h)
                return entries + uint64_t(i) * kEntrySize;
        return nullptr;
    };

    struct Job {
        const LevelEntry *entry;
        unsigned char *slot;   // the changed entry's place; null: a new entry
        std::vector<U2Package> packages;
        std::vector<std::string> actors;
    };
    std::vector<Job> jobs;
    std::vector<std::string> strings;   // every name the name cache is handed (distinct ones counted below)
    std::vector<uint32_t> new_dictionaries;
    const bool actor_lines = !(at<uint8_t>(kActorsOff) && !at<uint8_t>(kActorsOff + 1));
    auto plan = [&](const LevelEntry &e, bool changed) {
        Job job{&e, nullptr, {}, {}};
        if (!u2_level_lines(e, streaming, job.packages, why, &job.actors, actor_lines)) return false;
        unsigned char *have = find_entry(hash(0, e.name.c_str(), 1));
        if (changed != (have != nullptr)) {
            why = "level " + e.name + (changed ? " is not in the table" : " is known already");
            return false;
        }
        if (have) {
            // not while its level or one of its packages is loaded
            bool loaded = package_present(manager, name_id(e.name.c_str()));
            const uint16_t n = *reinterpret_cast<const uint16_t *>(have + 0xe);
            for (uint16_t i = 0; i < n && i < kMaxPackages && !loaded; ++i)
                if (const char *p = *reinterpret_cast<const char *const *>(have + 0x18 + 8 * uint64_t(i)))
                    loaded = package_present(manager, name_id(p));
            if (n > kMaxPackages || loaded) {
                why = "level " + e.name + " is loaded";
                return false;
            }
            job.slot = have;
        }
        strings.push_back(e.name);
        for (const U2Package &p : job.packages) {
            strings.push_back(p.name);
            if (!p.texture_dictionary) continue;
            const uint32_t ph = hash(0, p.name.c_str(), 1);
            bool listed = known_dictionary(ph, dictionaries);
            for (uint32_t d : new_dictionaries) listed = listed || d == ph;
            if (!listed) new_dictionaries.push_back(ph);
        }
        for (const std::string &a : job.actors) strings.push_back(a);
        jobs.push_back(std::move(job));
        return true;
    };
    for (const LevelEntry &e : change.changed)
        if (!plan(e, true)) return false;
    for (const LevelEntry &e : change.added)
        if (!plan(e, false)) return false;
    if (dictionaries + int32_t(new_dictionaries.size()) > kMaxDictionaries) {
        why = "the texture dictionary list is full";
        return false;
    }
    // room in the name cache and its map: at most every distinct name is new there
    std::sort(strings.begin(), strings.end());
    strings.erase(std::unique(strings.begin(), strings.end()), strings.end());
    size_t bytes = 0;
    for (const std::string &s : strings) bytes += s.size() + 1;
    if (uint64_t(at<uint32_t>(kCacheUsed)) + bytes >= g_caps.name_bytes) {
        why = "the name cache is too full";
        return false;
    }
    size_t free_nodes = 0;
    for (const unsigned char *node = at<const unsigned char *>(kNameMapFree); node && free_nodes < strings.size();
         node = *reinterpret_cast<const unsigned char *const *>(node))
        ++free_nodes;
    if (free_nodes < strings.size()) {
        why = "the name map is full";
        return false;
    }

    const CacheName cache_name = fn<CacheName>(kCacheName);
    for (const Job &job : jobs) {
        unsigned char *entry = job.slot;
        if (!entry) {
            const uint32_t index = count;
            entry = entries + uint64_t(index) * kEntrySize;
            count = index + 1;
            sorted[index] = entry;
        }
        const char *name = cache_name(job.entry->name.c_str());
        *reinterpret_cast<const char **>(entry) = name;
        *reinterpret_cast<uint32_t *>(entry + 8) = hash(0, name, 1);
        *reinterpret_cast<uint16_t *>(entry + 0xc) = 1;
        std::memset(entry + 0x118, 0, 8);
        std::memset(entry + 0x16, 0, 2);
        std::memset(entry + 0xe, 0, 8);
        std::memset(entry + 0xa0, 0, 8);
        std::memset(entry + 0x98, 0, 8);
        for (const U2Package &p : job.packages) {
            uint16_t &packages = *reinterpret_cast<uint16_t *>(entry + 0xe);
            const char *package = cache_name(p.name.c_str());
            *reinterpret_cast<const char **>(entry + 0x18 + 8 * uint64_t(packages)) = package;
            if (p.texture_dictionary) {
                const uint32_t ph = hash(0, package, 1);
                int32_t &listed = *reinterpret_cast<int32_t *>(manager + kDictCount);
                if (!known_dictionary(ph, listed)) {
                    unsigned char *record = manager + kDictRecords + 16 * uint64_t(listed);
                    *reinterpret_cast<uint32_t *>(record) = ph;
                    *reinterpret_cast<const char **>(record + 8) = package;
                    ++listed;
                }
            }
            ++packages;
        }
        if (!job.actors.empty()) {   // lists of their own, kept for the run (as the boot reader's)
            const size_t n = job.actors.size();
            auto **names = static_cast<const char **>(std::calloc(n, sizeof(char *)));
            auto *hashes = static_cast<uint32_t *>(std::calloc(n, sizeof(uint32_t)));
            if (!names || !hashes) {
                std::free(names);
                std::free(hashes);
                continue;   // (no memory: the entry keeps no actors, as one without actor lines)
            }
            for (size_t i = 0; i < n; ++i) {
                names[i] = cache_name(job.actors[i].c_str());
                hashes[i] = hash(0, job.actors[i].c_str(), 1);
            }
            *reinterpret_cast<const char ***>(entry + 0x98) = names;
            *reinterpret_cast<uint32_t **>(entry + 0xa0) = hashes;
            *reinterpret_cast<uint16_t *>(entry + 0x10) = uint16_t(n);
        }
    }
    fn<Sort>(kSort)(sorted, count, 8, fn<Order>(kOrder));
    return true;
}

}  // namespace

}  // namespace level_sync
