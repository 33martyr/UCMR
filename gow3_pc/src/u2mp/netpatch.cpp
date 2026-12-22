// u2mp netpatch: loads the server DC module net-patch9 that PS3 1.10 downloaded when going online.
//
// That module defines symbols the disc data lacks (the weapon set 0x8cf8e1cc among them); PS4 1.02 has
// neither the download nor the loader, so a match asserts on the missing symbols. The importer writes a PS4
// conversion of the module; this file reads it when Multiplayer is entered, checks it, lets the game's own
// module relocator fix up its pointers and binds its root entries with the game's own BindSymbol. Symbols
// the PS4 game already defines are kept unless UNCHARTED_U2MP_NETPATCH=all, except the map table and the net games
// list: the server's replace them when they fit (server_tables_unfit), so its own maps are offered. No game code is
// patched.
//
// The multiplayer weapon settings map 0x837a26b6 (PS3's damage per hit, ammo and grenade counts) is bound from the
// file when its records have the remaster's layout (imports since u2dc2); a file of an older import binds the
// campaign map 0x974cf651 in its place, as before.
//
// Like PS3, which downloaded and loaded the module each time it went online, the file is read again on every
// Multiplayer entry: when it changed (the in-game sync put another server's file in place), the new module is
// loaded and bound, the symbols the earlier one bound get the new values (BindSymbol replaces a bound value), and a
// symbol only the earlier file had stays bound, as on PS3 (its loader unbinds nothing). An unchanged file binds
// nothing again.
//
// Reimplemented from the behaviour description u2mp/docs/spec/progression.md.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <map>
#include <set>
#include <vector>

#include "u2mp_internal.h"

extern "C" int runtime_file_translate(const char *guest, char *out, size_t size);

namespace u2mp {

void install_netpatch(int &installed);
int netpatch_load();

namespace {

// ---------------------------------------------------------------------------------------------
// Game image offsets and ids (PS4 1.02).

constexpr uint64_t kRelocateModule = 0xa19a00;
constexpr uint64_t kBindSymbol = 0xa16d70;
constexpr uint64_t kDcFind = 0xa15300;

constexpr uint64_t kSymbolBuckets = 0x15340d0;     // pointer, NULL until the script manager is up
constexpr uint64_t kSymbolFreeList = 0x15340d8;    // pointer to the first free node
constexpr uint64_t kSymbolBucketCount = 0x153410c; // s32

constexpr uint32_t kRootType = 0x916aa605;
constexpr uint32_t kScriptEntry = 0x87b03989;
constexpr uint32_t kWeaponSet = 0x8cf8e1cc;
constexpr uint32_t kOnlineWeaponSettings = 0x837a26b6;
constexpr uint32_t kOfflineWeaponSettings = 0x974cf651;

constexpr const char *kModulePath = "/app0/u2data/build/main/dc1/ps4/net-patch9.bin";

// Binding stops this many free symbol nodes short of the end, so the game keeps some for itself.
constexpr int kNodeReserve = 48;

const unsigned char kRelocateBytes[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                        0x53, 0x48, 0x83, 0xec, 0x18, 0x48, 0x89, 0x7d, 0xd0, 0x40, 0xf6, 0xc7};
const unsigned char kBindBytes[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                    0x53, 0x48, 0x83, 0xec, 0x18, 0x4c, 0x8b, 0x0d, 0x78, 0x3e, 0x63, 0x00};
const unsigned char kDcFindBytes[] = {0x55, 0x48, 0x89, 0xe5, 0x53, 0x48, 0x83, 0xec,
                                      0x18, 0x4c, 0x8b, 0x05, 0xf0, 0x58, 0x63, 0x00};

// ---------------------------------------------------------------------------------------------
// Helpers.

template <typename T> T get(const uint8_t *p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

uint8_t *relocate_module(void *buffer) {
    return static_cast<uint8_t *>(
        reinterpret_cast<void *(U2MP_GUEST *)(void *)>(image.at<uint8_t>(kRelocateModule))(buffer));
}
void bind_symbol(uint32_t sid, const uint64_t *value) {
    reinterpret_cast<void(U2MP_GUEST *)(uint32_t, const uint64_t *)>(image.at<uint8_t>(kBindSymbol))(sid, value);
}
const uint8_t *dc_find(uint32_t sid) {
    return static_cast<const uint8_t *>(reinterpret_cast<void *(U2MP_GUEST *)(uint32_t)>(image.at<uint8_t>(kDcFind))(sid));
}

// a symbol's value (DcFind gives the slot that holds it), NULL when it is not defined
const uint8_t *found_value(uint32_t sid) {
    const uint8_t *slot = dc_find(sid);
    return slot ? reinterpret_cast<const uint8_t *>(uintptr_t(get<uint64_t>(slot))) : nullptr;
}

bool prologue_ok(uint64_t offset, const unsigned char *bytes, size_t length) {
    return image.executable(offset, length) && image.matches(offset, bytes, length);
}

bool read_module(std::vector<uint8_t> &data) {
    char host[1024];
    if (runtime_file_translate(kModulePath, host, sizeof host) != 0) return false;
    FILE *f = std::fopen(host, "rb");
    if (!f) return false;
    uint8_t chunk[65536];
    size_t got;
    while ((got = std::fread(chunk, 1, sizeof chunk, f)) > 0) data.insert(data.end(), chunk, chunk + got);
    std::fclose(f);
    return true;
}

// Checks that the file is a PS4 DC module whose pointers all stay inside the module data, so that the
// game's relocator cannot be led outside the block. Returns the reason for rejecting it, or NULL.
const char *validate(const std::vector<uint8_t> &file) {
    const uint64_t size = file.size();
    const uint8_t *d = file.data();
    if (size < 0x40 || std::memcmp(d, "00CD", 4) != 0) return "not a PS4 DC module ('00CD')";
    const uint64_t reloc = get<uint64_t>(d + 8);
    const uint64_t root = get<uint64_t>(d + 0x10);
    if (reloc < 0x28 || reloc + 4 > size || reloc % 8 != 0) return "bad relocation offset";
    const uint64_t bitmap_len = get<uint32_t>(d + reloc);
    if (reloc + 4 + bitmap_len > size || bitmap_len * 64 < reloc) return "bad relocation bitmap";
    if (root != 0x20 || get<uint32_t>(d + 0x1c) != kRootType) return "unexpected root table";
    const uint64_t count = get<uint32_t>(d + 0x24);
    if (0x28 + count * 16 > reloc) return "root table past the data";
    const uint8_t *bitmap = d + reloc + 4;
    for (uint64_t s = 0; s < bitmap_len * 8; ++s) {
        if (!(bitmap[s / 8] & (1u << (s % 8)))) continue;
        if (s * 8 + 8 > reloc) return "pointer slot past the data";
        if (get<uint64_t>(d + s * 8) >= reloc) return "pointer outside the module";
    }
    return nullptr;
}

// Whether net-patch9's online weapon settings map (relocated value v, module block [b, b + size)) has the remaster's
// record layout that the import writes since NETPATCH_VERSION u2dc2: returns the reason it does not, or NULL. Older
// imports laid the records out generically (fields where the remaster has padding); the game then read the wrong words.
constexpr uint32_t kWeaponSettingsType = 0x05dcf870;   // the records' type word ("player-weapon-settings")
constexpr uint64_t kWeaponRecordSize = 0x2ec;

const char *online_weapons_unfit(uint64_t v, const uint8_t *block, uint64_t size) {
    const uint64_t b = uint64_t(uintptr_t(block)), e = b + size;
    if (v < b || v + 16 > e) return "map outside the module";
    const int32_t count = get<int32_t>(reinterpret_cast<const uint8_t *>(uintptr_t(v)));
    const uint64_t entries = get<uint64_t>(reinterpret_cast<const uint8_t *>(uintptr_t(v + 8)));
    if (count < 1 || count > 64 || entries < b || entries + 16 * uint64_t(count) > e) return "bad map";
    for (int32_t i = 0; i < count; ++i) {
        const uint64_t r = get<uint64_t>(reinterpret_cast<const uint8_t *>(uintptr_t(entries + 16 * uint64_t(i) + 8)));
        if (!r) continue;
        if (r < b + 4 || r + kWeaponRecordSize > e) return "record outside the module";
        const uint8_t *rec = reinterpret_cast<const uint8_t *>(uintptr_t(r));
        if (get<uint32_t>(rec - 4) != kWeaponSettingsType) return "record type";
        if (get<uint32_t>(rec + 0x1c) || get<uint32_t>(rec + 0x2c) || get<uint32_t>(rec + 0x194)) return "record layout";
    }
    return nullptr;
}

// The server's map table (0x0dec97a4, records of 0x38 bytes: map id +0, map pack +0x10, package name +0x18, level list
// +0x28) and net games list (*net-games* 0x3b9a067d, records of 0x90 bytes: id +0, map id +4, game type +0xc), both
// {s32 count; record *}. A server's net-patch9 has the PS4 game's own records first, in the same order, and adds games
// on maps of its own after them (Night Village among them); the import writes the remaster's record layout since
// NETPATCH_VERSION u2dc3. Limits of the custom game list builder 0x654c80 (dlc.cpp): per game type a row of 20 map
// slots, per slot up to 21 games, no bounds checks; the map list filter (dlc.cpp) takes up to 64 maps.
constexpr uint32_t kNetMaps = 0x0dec97a4, kNetGames = 0x3b9a067d;
constexpr uint64_t kMapStride = 0x38, kGameStride = 0x90;
constexpr int kMaxMaps = 64, kMaxGames = 1024, kGameTypes = 13, kMapsPerType = 20, kGamesPerMap = 21;

struct Table {
    int32_t count = 0;
    const uint8_t *records = nullptr;
};
// the table a symbol value points at, when it and its records lie inside [b, e)
bool table_in(uint64_t v, uint64_t stride, uint64_t b, uint64_t e, Table &t) {
    if (v < b || v + 16 > e) return false;
    t.count = get<int32_t>(reinterpret_cast<const uint8_t *>(uintptr_t(v)));
    const uint64_t r = get<uint64_t>(reinterpret_cast<const uint8_t *>(uintptr_t(v + 8)));
    t.records = reinterpret_cast<const uint8_t *>(uintptr_t(r));
    return t.count > 0 && r >= b && r + stride * uint64_t(t.count) <= e;
}
Table table_at(const uint8_t *v) {   // a table of the PS4 game's own data
    Table t;
    if (v) t = {get<int32_t>(v), reinterpret_cast<const uint8_t *>(uintptr_t(get<uint64_t>(v + 8)))};
    return t;
}

// Whether the file's two tables (relocated values maps_v / games_v in block [b, b + size)) can stand in for the PS4
// game's (ps4_maps / ps4_games): the reason they cannot, or NULL.
const char *server_tables_unfit(uint64_t maps_v, uint64_t games_v, const uint8_t *ps4_maps, const uint8_t *ps4_games,
                                const uint8_t *block, uint64_t size) {
    const uint64_t b = uint64_t(uintptr_t(block)), e = b + size;
    Table maps, games;
    const Table pm = table_at(ps4_maps), pg = table_at(ps4_games);
    if (!maps_v || !games_v) return "the file has no map table or no net games list";
    if (!table_in(maps_v, kMapStride, b, e, maps) || !table_in(games_v, kGameStride, b, e, games)) return "table outside the module";
    if (!pm.records || !pg.records) return "the PS4 game has no tables to compare";
    if (maps.count < pm.count || maps.count > kMaxMaps || games.count < pg.count || games.count > kMaxGames)
        return "table size";
    for (int32_t i = 0; i < maps.count; ++i) {
        const uint8_t *r = maps.records + kMapStride * uint64_t(i);
        if (i < pm.count) {
            const uint8_t *p = pm.records + kMapStride * uint64_t(i);
            if (get<uint32_t>(r) != get<uint32_t>(p) || get<int32_t>(r + 0x10) != get<int32_t>(p + 0x10))
                return "a map differs from the PS4 game's own";
        }
        const uint64_t name = get<uint64_t>(r + 0x18), levels = get<uint64_t>(r + 0x28);
        if (name < b || name >= e || levels < b || levels >= e) return "a map's package name or level list is outside the module";
    }
    std::vector<uint32_t> type_maps[kGameTypes];   // per game type: its maps, and per map its games
    std::vector<int> type_games[kGameTypes];
    for (int32_t i = 0; i < games.count; ++i) {
        const uint8_t *r = games.records + kGameStride * uint64_t(i);
        const uint32_t id = get<uint32_t>(r), map = get<uint32_t>(r + 4);
        const int32_t type = get<int32_t>(r + 0xc);
        if (i < pg.count) {
            const uint8_t *p = pg.records + kGameStride * uint64_t(i);
            if (id != get<uint32_t>(p) || map != get<uint32_t>(p + 4) || type != get<int32_t>(p + 0xc))
                return "a game differs from the PS4 game's own (record layout of an import before u2dc3)";
        }
        bool known = false;
        for (int32_t k = 0; k < maps.count && !known; ++k) known = get<uint32_t>(maps.records + kMapStride * uint64_t(k)) == map;
        if (!id || type < 0 || type >= kGameTypes || !known) return "a game with no id, an unknown map or game type";
        std::vector<uint32_t> &tm = type_maps[type];
        size_t at = 0;
        while (at < tm.size() && tm[at] != map) ++at;
        if (at == tm.size()) {
            tm.push_back(map);
            type_games[type].push_back(0);
        }
        if (tm.size() > size_t(kMapsPerType) || ++type_games[type][at] > kGamesPerMap)
            return "more maps per game type or games per map than the custom game list holds";
    }
    return nullptr;
}

// ---------------------------------------------------------------------------------------------
// Module state.

std::map<uint32_t, uint64_t> g_values;       // every symbol of the net-patch9 last loaded, also the ones the PS4 game keeps
std::atomic<bool> g_online_weapons{false};   // the last load bound net-patch9's own online weapon settings map
bool g_ready = false;
int g_bound = 0;                  // symbols the last load bound
std::vector<uint8_t> g_tried;     // the file the last load read (bound, or rejected: an unchanged file is not tried again)
std::set<uint32_t> g_ours;        // every symbol a load bound (the PS4 game did not define it, or =all)
std::atomic<uint64_t> g_hash{0};  // netpatch_hash of the file the last load bound, 0 for none
const uint8_t *g_ps4_maps = nullptr, *g_ps4_games = nullptr;   // the PS4 game's own tables (bound again when a file lacks fitting ones)

// An earlier server's map table and net games list while the file now in place has none that fit (or there is none):
// the PS4 game's own are bound again, so no map of another server is offered.
void own_tables_again() {
    for (const auto &[sid, ps4] : {std::pair<uint32_t, const uint8_t *>{kNetMaps, g_ps4_maps}, {kNetGames, g_ps4_games}})
        if (g_ours.count(sid) && ps4) {
            const uint64_t own = uint64_t(uintptr_t(ps4));
            bind_symbol(sid, &own);
            g_ours.erase(sid);
            log("netpatch: the PS4 game's own %s is bound again", sid == kNetMaps ? "map table" : "net games list");
        }
}

}  // namespace

void install_netpatch(int &installed) {
    if (!prologue_ok(kRelocateModule, kRelocateBytes, sizeof kRelocateBytes) ||
        !prologue_ok(kBindSymbol, kBindBytes, sizeof kBindBytes) ||
        !prologue_ok(kDcFind, kDcFindBytes, sizeof kDcFindBytes)) {
        log("netpatch: RelocateModule 0x%llx / BindSymbol 0x%llx / DcFind 0x%llx differ, net-patch9 loader not installed",
            (unsigned long long)kRelocateModule, (unsigned long long)kBindSymbol, (unsigned long long)kDcFind);
        return;
    }
    g_ready = true;
    ++installed;
    log("netpatch: net-patch9 loader ready (RelocateModule 0x%llx, BindSymbol 0x%llx); loads when Multiplayer is entered",
        (unsigned long long)kRelocateModule, (unsigned long long)kBindSymbol);
}

uint64_t netpatch_hash(const uint8_t *data, size_t size) {
    uint64_t h = 0xcbf29ce484222325ull;   // FNV-1a, 64-bit
    for (size_t i = 0; i < size; ++i) h = (h ^ data[i]) * 0x100000001b3ull;
    return h ? h : 1;
}

const uint8_t *netpatch_value(uint32_t sid) {
    const auto it = g_values.find(sid);
    return it == g_values.end() ? nullptr : reinterpret_cast<const uint8_t *>(uintptr_t(it->second));
}
uint64_t netpatch_file_hash() { return g_hash.load(std::memory_order_acquire); }
bool netpatch_online_weapons() { return g_online_weapons.load(std::memory_order_acquire); }
bool netpatch_server_map(uint32_t map) {
    const Table own = table_at(g_ps4_maps);
    if (!own.records) return false;
    for (int32_t i = 0; i < own.count; ++i)
        if (get<uint32_t>(own.records + kMapStride * uint64_t(i)) == map) return false;
    return true;
}

int netpatch_load() {
    if (!g_ready) {
        log("netpatch: not installed (guest functions differ), net-patch9 not loaded");
        return 0;
    }

    const char *mode = std::getenv("UNCHARTED_U2MP_NETPATCH");
    const bool all = mode && std::strcmp(mode, "all") == 0;
    if (mode && std::strcmp(mode, "off") == 0) {
        log("netpatch: disabled (UNCHARTED_U2MP_NETPATCH=off)");
        return 0;
    }

    // Binding needs the game's symbol table; until the script manager made it, try again next time.
    if (get<uint64_t>(image.at<uint8_t>(kSymbolBuckets)) == 0 || get<int32_t>(image.at<uint8_t>(kSymbolBucketCount)) <= 0) {
        log("netpatch: script symbol table not set up yet, net-patch9 not loaded");
        return 0;
    }

    std::vector<uint8_t> file;
    if (!read_module(file)) {
        if (g_hash.load() == 0)
            log("netpatch: %s not found (run the u2mp import with the PS3 GOTY data folder NPUA80698DATA2): weapon set "
                "0x%08x and the other server symbols stay undefined",
                kModulePath, kWeaponSet);
        else
            log("netpatch: %s not found; the symbols of the file loaded before stay bound", kModulePath);
        if (!all) own_tables_again();
        g_tried.clear();   // that server's file back in place later: bound again (its tables too)
        return g_bound;
    }
    if (file == g_tried) return g_bound;   // the same file: bound (or rejected) already
    g_tried = file;
    const bool again = g_hash.load() != 0;
    if (const char *reason = validate(file)) {
        log("netpatch: %s rejected: %s%s", kModulePath, reason, again ? "; the symbols of the file loaded before stay bound" : "");
        if (!all) own_tables_again();
        return g_bound;
    }

    // The game keeps pointers into the module for as long as it runs, so the block is never freed (nor the block of
    // a file loaded before).
    const size_t size = file.size();
    uint8_t *block = static_cast<uint8_t *>(::operator new(size, std::align_val_t(16), std::nothrow));
    if (!block) {
        log("netpatch: out of memory (%zu bytes)", size);
        return g_bound;
    }
    std::memcpy(block, file.data(), size);

    uint8_t *root_slot = relocate_module(block);
    if (root_slot != block + 0x10 ||
        get<uint64_t>(root_slot) != uint64_t(reinterpret_cast<uintptr_t>(block + 0x20))) {
        log("netpatch: relocation failed (root slot %p)", static_cast<void *>(root_slot));
        return g_bound;
    }

    const uint32_t count = get<uint32_t>(block + 0x24);
    // Each new symbol takes a node from the game's free list; count how many are left (enough to decide). A symbol
    // bound before keeps its node.
    const uint64_t limit = uint64_t(count) + 64;
    int room = 0;
    for (const uint8_t *node = reinterpret_cast<const uint8_t *>(uintptr_t(get<uint64_t>(image.at<uint8_t>(kSymbolFreeList))));
         node && uint64_t(room) < limit; node = reinterpret_cast<const uint8_t *>(uintptr_t(get<uint64_t>(node))))
        ++room;

    // The server's map table and net games list replace the PS4 game's, both or neither, when they fit (its own records
    // first, room in the custom game list): the maps only a server has (Night Village and the others) are offered.
    if (!g_ps4_maps && !g_ours.count(kNetMaps)) g_ps4_maps = found_value(kNetMaps);
    if (!g_ps4_games && !g_ours.count(kNetGames)) g_ps4_games = found_value(kNetGames);
    uint64_t maps_v = 0, games_v = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t sid = get<uint32_t>(block + 0x28 + 16 * uint64_t(i));
        if (sid == kNetMaps) maps_v = get<uint64_t>(block + 0x30 + 16 * uint64_t(i));
        if (sid == kNetGames) games_v = get<uint64_t>(block + 0x30 + 16 * uint64_t(i));
    }
    const char *tables_unfit = server_tables_unfit(maps_v, games_v, g_ps4_maps, g_ps4_games, block, size);
    int server_maps = 0, server_games = 0;
    if (!tables_unfit) {
        server_maps = table_at(reinterpret_cast<const uint8_t *>(uintptr_t(maps_v))).count - table_at(g_ps4_maps).count;
        server_games = table_at(reinterpret_cast<const uint8_t *>(uintptr_t(games_v))).count - table_at(g_ps4_games).count;
    }

    g_values.clear();
    for (uint32_t i = 0; i < count; ++i)
        g_values[get<uint32_t>(block + 0x28 + 16 * uint64_t(i))] = get<uint64_t>(block + 0x30 + 16 * uint64_t(i));

    int bound = 0, rebound = 0, kept = 0, not_bound = 0;
    std::set<uint32_t> in_file;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t sid = get<uint32_t>(block + 0x28 + 16 * uint64_t(i));
        const uint64_t value = get<uint64_t>(block + 0x30 + 16 * uint64_t(i));
        in_file.insert(sid);
        if ((sid == kNetMaps || sid == kNetGames) && !all) {
            if (tables_unfit) {   // the PS4 game's table stays (or is bound again below)
                ++kept;
                continue;
            }
            const bool ours = g_ours.count(sid) != 0;
            const uint64_t bound_value = value;
            bind_symbol(sid, &bound_value);
            g_ours.insert(sid);
            ++bound;
            if (ours) ++rebound;
            continue;
        }
        if (sid == kScriptEntry) {
            log("netpatch: entry 0x%08x is a script to run (PS3 0x151e18), not supported; skipped", sid);
            continue;
        }
        const bool ours = g_ours.count(sid) != 0;
        // the PS4 game's own symbol (one an earlier load bound is ours, whatever DcFind finds now)
        const uint8_t *have = ours ? nullptr : dc_find(sid);
        bool alias_offline = false, online_fit = false;
        if (sid == kOnlineWeaponSettings && !have) {
            // The multiplayer weapon settings (PS3's damage per hit, ammo and grenades): bound from the file as PS3
            // binds it when the import wrote the remaster's record layout; a file of an older import keeps the
            // campaign map (the PS4 game has no online map of its own).
            const char *why = online_weapons_unfit(value, block, size);
            g_online_weapons.store(false, std::memory_order_release);   // set once the map is bound
            online_fit = why == nullptr;
            if (why)
                log("netpatch: net-patch9's online weapon settings have the old layout (%s): campaign values until the "
                    "import runs again",
                    why);
            else
                log("netpatch: online weapon settings 0x%08x from net-patch9 (%d weapons, PS3 multiplayer values)", sid,
                    get<int32_t>(reinterpret_cast<const uint8_t *>(uintptr_t(value))));
            alias_offline = why != nullptr;
        }
        if (alias_offline) {
            if (const uint8_t *offline = dc_find(kOfflineWeaponSettings)) {
                const uint64_t copy = get<uint64_t>(offline);
                bind_symbol(kOnlineWeaponSettings, &copy);
                g_ours.insert(sid);
                ++bound;
                if (ours)
                    ++rebound;
                else
                    log("netpatch: online weapon settings 0x%08x -> the PS4 offline map 0x%08x", kOnlineWeaponSettings,
                        kOfflineWeaponSettings);
                continue;
            }
        }
        if (have && !all) {
            ++kept;
            continue;
        }
        // Every bind of this load counts against the free nodes, except a symbol an earlier load bound (it keeps its node).
        if (!ours && !have && bound - rebound >= room - kNodeReserve) {
            ++not_bound;
            continue;
        }
        const uint64_t bound_value = value;
        bind_symbol(sid, &bound_value);
        g_ours.insert(sid);
        if (online_fit) g_online_weapons.store(true, std::memory_order_release);
        ++bound;
        if (ours) ++rebound;
    }
    if (tables_unfit && !all) own_tables_again();
    if (!all) {
        if (!tables_unfit)
            log("netpatch: the server's map table and net games list are bound (%d maps and %d games only this server "
                "has)%s",
                server_maps, server_games,
                found_value(kNetGames) == reinterpret_cast<const uint8_t *>(uintptr_t(games_v)) ? ""
                                                                                                 : "; LOOKUP STILL FINDS ANOTHER TABLE");
        else
            log("netpatch: the PS4 game's map table and net games list stay: %s", tables_unfit);
    }
    const int added = bound - rebound;
    int stale = 0;   // bound by an earlier file, not in this one: they stay, as on PS3
    for (uint32_t sid : g_ours) stale += in_file.count(sid) ? 0 : 1;

    g_bound = bound;
    g_hash.store(netpatch_hash(file.data(), file.size()), std::memory_order_release);
    const bool weapon_set = dc_find(kWeaponSet) != nullptr;
    if (again)
        log("netpatch: net-patch9 changed (another server's file): loaded at %p (%zu bytes, %u symbols): %d bound (%d "
            "with the new value, %d new), %d kept from the PS4 game%s, %d not bound (symbol pool full, %d free nodes), %d "
            "of the earlier file's symbols stay bound (not in this file); weapon set 0x%08x %s",
            static_cast<void *>(block), size, count, bound, rebound, added, kept, all ? "" : " (PS4 data wins)",
            not_bound, room, stale, kWeaponSet, weapon_set ? "defined" : "STILL MISSING");
    else
        log("netpatch: net-patch9 loaded at %p (%zu bytes, %u symbols): %d bound, %d kept from the PS4 game%s, %d not "
            "bound (symbol pool full, %d free nodes); weapon set 0x%08x %s",
            static_cast<void *>(block), size, count, bound, kept, all ? "" : " (PS4 data wins)", not_bound, room,
            kWeaponSet, weapon_set ? "defined" : "STILL MISSING");
    return g_bound;
}

}  // namespace u2mp
