// Recipe step dc-recipes: the overlay DC files convert-dc1 does not reproduce (the merged modules net.bin, menu.bin,
// modules.bin, medals, looks, scenes, vox*, weapon-*, net-always-loaded(.dci), ss-coop-adv-fort, the 3 dc2 part
// modules, overlay-r2 / overlay-port net / medals / modules / render-settings, and the 80 conversions convert-dc1 does
// not reproduce, with their .dci) rebuilt byte for byte from the player's PS4 and PS3 files. Replaces
// apply_recipes.py and dcrecipe.py apply.
//   u3fix dc-recipes --project P --dcconv D --ps4 D --ps3-disc D --ps3-update D [--apply] [--only TEXT]
// D (tools/dcconv): dc-recipes.json.gz, one provenance recipe per file: copy ops (source, byte transform r raw / w
// 32-bit swap / h 16-bit halves swap / o script opcodes renumbered, offset, length), zero runs, a few literal bytes and
// the pointer slots (the relocation bitmap is recomputed from them); the sources are checked by sha256 and every
// rebuilt file must have the recorded sha256. schema-oldconv.json: the opcode map.
// No recipe reads the server's game data (net18.bin), since 9 Dec 2026: what the recipes took from it comes from the
// PS3 1.19 update's own net.bin, which every player has. Since 12 Dec 2026 one converter rule reads it: each value a
// server changed in that file (any server's: booster stats, rewards, timers, lists) is written into the three net.bin
// files where it can be placed exactly (dcconv/server_values.hpp); the log names the symbols it could not place. The server's
// maps, modes and playlists reach net.bin in the steps that read net18.bin by its symbols (netgame-order-119 and the
// others), whatever its layout; the few words only a server's file has (ids and names of its Lab maps and modes) are
// zero in the recipe's net.bin and are filled in there. The weapon skin tables of overlay-r3's net.bin are the server's
// (or the PS3 1.19 file's) rows in their order (server_values.hpp weapon_skin_tables): the game sends a skin as its row.
// Dry run by default; files already at the recorded hash are left alone.
#include "inflate.h"
#include "json.h"
#include "proc.hpp"
#include "psarc.hpp"
#include "server_values.hpp"
#include "u3fix.hpp"

#include <array>
namespace u3 {
namespace {

Bytes xform(const Bytes &buf, char x, const std::map<int, int> &opmap) {
    if (x == 'r') return buf;
    Bytes out;
    if (x == 'o') {
        out = buf;
        for (size_t i = 0; i + 3 < out.size(); i += 4)
            if (auto it = opmap.find(out[i]); it != opmap.end()) out[i] = uint8_t(it->second);
        return out;
    }
    out.assign(buf.size(), 0);
    const size_t n = buf.size() - buf.size() % 4;
    for (size_t i = 0; i < n; i += 4) {
        if (x == 'w') out[i] = buf[i + 3], out[i + 1] = buf[i + 2], out[i + 2] = buf[i + 1], out[i + 3] = buf[i];
        else if (x == 'h') out[i] = buf[i + 1], out[i + 1] = buf[i], out[i + 2] = buf[i + 3], out[i + 3] = buf[i + 2];
    }
    std::copy(buf.begin() + std::ptrdiff_t(n), buf.end(), out.begin() + std::ptrdiff_t(n));
    return out;
}

struct Fail : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Converter rule for the multiplayer menu.bin (overlay-r3), 28 Nov 2026: the Custom Game SETTINGS and ADVANCED
// SETTINGS rows open a drop-down box, as on PS3. Both games' menu data give these rows control kind 6, but PS3's page
// builder makes kind 6 and kind 13 the same drop-down box, while the PS4 game draws kind 6 as Bluepoint's inline
// spinner ("<>", left / right). Kind 13 is still the drop-down box on PS4 (Friendly Fire already uses it), so every
// kind-6 row of those two pages becomes kind 13; nothing else in the record changes (the box shows +0x60 = 5 rows).
// The U2 import does the same for its lobby rows. Two launcher patches (patch_tables.cpp dropdown_hidden_rows and
// dropdown_value_column) make the PS4 kind-13 draw match PS3: a hidden row takes no space, and the value sits at 0.6
// of the row width (without the second one the value had no width, so 0.10.175 showed labels only).
// A row that is not one of the known option rows stops the step instead of being changed. Returns the rows changed.
const char *MENU_KEY = "overlay-r3/dc1/ps4/menu.bin";
int option_boxes(Bytes &menu) {
    constexpr uint32_t PAGES = 0x74ffceeb, PAGE = 0x80, RECORD = 0x68, SPINNER = 6, BOX = 13;
    constexpr uint32_t BOX_PAGES[] = {0x86799eee /* PAGE_CUSTOMRULES */, 0xd7a415a2 /* PAGE_CUSTOMRULES2 */};
    static const std::set<uint32_t> OPTION_ROWS = {   // label ids
        0x86da827f, 0x7f532e93, 0x07774a0d, 0x9b7aa1a9, 0x59f9b620, 0x3ddcb691, 0x8d95d2ba, 0x463a4618, 0x9c4e8022,
        0xfcac898d,                                                                         // SETTINGS (Variation: PS4)
        0x0e5d6fcf, 0xf3ea88d6, 0xceed2298, 0xf185a544, 0x34380570, 0xaf04feeb, 0x13d4e325, 0x72ce8aea};   // ADVANCED
    const Dc c(menu, "menu.bin");
    const auto table = c.bysid.find(PAGES);
    if (table == c.bysid.end()) throw Fail("menu.bin: no page table");
    const uint64_t t = table->second.second, pages = c.ptr(t + 8);
    const uint32_t n = c.u32(t);
    int changed = 0, found = 0;
    for (uint32_t k = 0; k < n; k++) {
        const uint64_t page = pages + uint64_t(k) * PAGE;
        const uint32_t id = c.u32(page + 8);
        if (std::find(std::begin(BOX_PAGES), std::end(BOX_PAGES), id) == std::end(BOX_PAGES)) continue;
        found++;
        const uint64_t list = c.ptr(page + 0x48), rows = c.u32(list), first = c.ptr(list + 8);
        for (uint64_t r = 0; r < rows; r++) {
            const uint64_t rec = first + r * RECORD;
            const uint32_t kind = c.u32(rec + 0x10), label = c.u32(rec + 0x28);
            const int16_t shown = int16_t(c.u32(rec + 0x60) & 0xffff), arg = int16_t(c.u32(rec + 0x5c) >> 16);
            if (kind == BOX && OPTION_ROWS.count(label)) continue;
            if (kind != SPINNER || !OPTION_ROWS.count(label) || c.u32(rec + 0x14) != 0 || shown != 5 || arg != 0)
                throw Fail(fmt("menu.bin: page %08x row %llu (label %08x, kind %u) is not a known option row", id,
                               (unsigned long long)r, label, kind));
            wr32le(&menu[rec + 0x10], BOX);
            changed++;
        }
    }
    if (found != 2) throw Fail(fmt("menu.bin: %d of the 2 Custom Game settings pages found", found));
    return changed;
}

// Converter rule for looks.bin (overlay-r3), 3 Dec 2026: the co-op adventure characters that wear a campaign skin get
// the skin's colours. A character's look record (type a399fa92) names a colour list (+8, a symbol of type 290349e3:
// {count, pointer to count x (r, g, b)}); each part of the look gets one entry (part k: entry k % count when +0x24 is
// 0, a random one when it is 1) as the colour its instance-tint materials use. The co-op Monastery Drake (look
// hero-french-coop: mp-hero-french-hair-coop / -legs-coop / -torso-coop, the import's copies of the PS4 skin parts
// mp-hero-french-hair / -legs / -torso) names none, so his shirt and jeans drew black; PS3 1.19 gave its own co-op torso
// a fixed shirt colour instead, which PS4 has no material for. General rule: a look that names no colour list and has a
// part named <store part>-coop, where <store part> is a skin part of bp-store.bin with a colour list, gets a new list
// in part order: that part's first colour (the skin's default, as the campaign shows it), white for the other parts;
// the look takes it in order (+0x24 = 0). The symbol table grows (dctools dc_add_symbols), and modules.bin's looks size
// word follows (below). Returns the looks given a list.
const char *LOOKS_KEY = "overlay-r3/dc1/ps4/looks.bin", *MODULES_KEY = "overlay-r3/dc1/ps4/modules.bin";
int coop_look_colours(Bytes &looks, const Bytes &store_bytes) {
    constexpr uint32_t T_LOOK = 0xa399fa92, T_COLOURS = 0x290349e3;
    const Dc store(store_bytes, "bp-store.bin");
    // skin parts: a record {name pointer, u32 sid(name), 0, colour list pointer}; by sid(name + "-coop")
    std::map<uint32_t, std::array<uint32_t, 3>> colour;
    std::set<uint32_t> ambiguous;
    for (const uint64_t p : store.ptrs) {
        if (p + 0x18 > store.reloc || !store.isptr(p + 0x10)) continue;
        const auto name = store.cstr(store.ptr(p));
        if (!name || name->empty() || store.u32(p + 8) != sid(*name)) continue;
        const uint64_t list = store.ptr(p + 0x10);
        if (list < 4 || store.u32(list - 4) != T_COLOURS || store.u32(list) == 0 || !store.isptr(list + 8)) continue;
        const uint64_t first = store.ptr(list + 8);
        const std::array<uint32_t, 3> rgb{store.u32(first), store.u32(first + 4), store.u32(first + 8)};
        const uint32_t key = sid(*name + "-coop");
        if (auto it = colour.find(key); it != colour.end() && it->second != rgb) ambiguous.insert(key);
        colour[key] = rgb;
    }
    for (uint32_t key : ambiguous) colour.erase(key);
    const Dc in(looks, "looks.bin");
    if (dc_add_symbols(in, {}) != in.d) throw Fail("looks.bin: unknown layout (it does not rebuild to itself)");
    Bytes edited = looks;
    std::vector<DcSymbolAdd> add;
    for (const Sym &s : in.syms) {
        if (s.type != T_LOOK || in.u32(s.off + 8) != 0 || !in.isptr(s.off + 0x10)) continue;
        const uint32_t parts = in.u32(s.off + 0x20);
        const uint64_t table = in.ptr(s.off + 0x10);
        std::vector<uint32_t> w{parts, 0, 0, 0}, rgb;
        bool any = false;
        for (uint32_t k = 0; k < parts; k++) {
            const uint32_t part = in.isptr(table + 8ull * k) ? in.u32(in.ptr(table + 8ull * k) + 4) : 0;
            const auto it = colour.find(part);
            any = any || it != colour.end();
            const std::array<uint32_t, 3> c = it != colour.end() ? it->second : std::array<uint32_t, 3>{0x3f800000, 0x3f800000, 0x3f800000};
            rgb.insert(rgb.end(), c.begin(), c.end());
        }
        if (!any) continue;
        const uint32_t list_sid = sid(fmt("look-colours-%08x", s.sid));
        DcObj value, entries;
        value.w = w;
        value.ptrs.push_back({8, 1});
        value.header = {0, T_COLOURS};
        entries.w = rgb;
        add.push_back({list_sid, T_COLOURS, {value, entries}});
        wr32le(&edited[s.off + 8], list_sid);
        wr32le(&edited[s.off + 0x24], 0);
    }
    if (add.empty()) return 0;
    looks = dc_add_symbols(Dc(edited, "looks.bin"), add);
    return int(add.size());
}

// Converter rule for net-always-loaded.bin (overlay-r3), 10 Dec 2026: the Tau Sniper aims as on PS3 1.19. The
// multiplayer weapon table (symbol 0x9e354807, read only in net games: multiplayer and co-op) is the PS4 game's own,
// and its Tau entry (pistol-sniper, 0x8458e3f0) still holds the values PS3 had before 1.19. The 1.19 update changed
// four of them in its own net.bin: the aim field of view, two more aim values and the "has a scope" flag, which it
// cleared. With the flag set, aiming goes straight into the scope and a grenade thrown from the aim falls short; with
// it clear, aiming is over the shoulder (the aim field of view), the zoom button brings the scope (the zoomed field of
// view), and the aimed grenade throw keeps its full arc. Those four words are taken from the player's PS3 1.19 net.bin
// (the PS3 record is big-endian with 4-byte pointers, so the flag sits 0x14 bytes earlier there); each PS4 word must
// still hold the PS3 1.13 value, else the rule throws (the caller then leaves the file as the recipe builds it). Single
// player reads another table. Returns the words changed.
const char *NAL_KEY = "overlay-r3/dc1/ps4/net-always-loaded.bin";
const char *NET_KEY = "overlay-r3/dc1/ps4/net.bin";   // the one the game loads
// the net.bin files the server-values rule (server_values.hpp) writes into: built from the PS3 1.19 net.bin, so a
// community server's net18.bin (that file with the server's changes) is carried into each
bool net_key(const std::string &k) {
    return k == "overlay-r3/dc1/ps4/net.bin" || k == "overlay-r2/dc1/ps4/net.bin" || k == "overlay-port/dc1/ps4/net.bin";
}
int tau_aim_119(Bytes &nal, const Bytes &net113, const Bytes &net119) {
    static constexpr uint32_t MP_WEAPONS = 0x9e354807, TAU = 0x8458e3f0;
    struct Field { uint32_t ps3, ps4; const char *what; };
    constexpr Field FIELDS[] = {{0x68, 0x68, "aim field of view"}, {0x8c, 0x8c, "aim value"}, {0x90, 0x90, "aim value"},
                                {0x170, 0x184, "has a scope"}};
    constexpr uint32_t TYPE_PS3 = 0x13c, TYPE_PS4 = 0x144;   // the weapon type: both "sniper"
    auto entry = [](const Dc &c) -> uint64_t {
        const auto t = c.bysid.find(MP_WEAPONS);
        if (t == c.bysid.end()) throw Fail(c.name + ": no multiplayer weapon table");
        const uint64_t o = t->second.second, ids = c.ptr(o + c.ps), list = c.ptr(o + 2 * c.ps);
        for (uint32_t i = 0, n = c.u32(o); i < n; i++)
            if (c.u32(ids + 4ull * i) == TAU) {
                const uint64_t e = c.ptr(list + uint64_t(c.ps) * i);
                if (e && c.ptr(e)) return c.ptr(e);
            }
        throw Fail(c.name + ": no Tau Sniper in the multiplayer weapon table");
    };
    const Dc pc(nal, "net-always-loaded.bin"), old(net113, "PS3 1.13 net.bin"), now(net119, "PS3 1.19 net.bin");
    const uint64_t e4 = entry(pc), e13 = entry(old), e19 = entry(now);
    if (pc.u32(e4 + TYPE_PS4) != old.u32(e13 + TYPE_PS3) || now.u32(e19 + TYPE_PS3) != old.u32(e13 + TYPE_PS3))
        throw Fail("net-always-loaded.bin: the Tau Sniper records do not line up");
    int changed = 0;
    for (const Field &f : FIELDS) {
        const uint64_t o = e4 + f.ps4;
        if (pc.isptr(o) || old.isptr(e13 + f.ps3) || now.isptr(e19 + f.ps3)) throw Fail(fmt("net-always-loaded.bin: Tau %s is a pointer", f.what));
        const uint32_t was = old.u32(e13 + f.ps3), want = now.u32(e19 + f.ps3), have = pc.u32(o);
        if (have == want) continue;
        if (have != was) throw Fail(fmt("net-always-loaded.bin: Tau %s at +%x is %08x, not the PS3 1.13 value", f.what, f.ps4, have));
        wr32le(&nal[o], want);
        changed++;
    }
    return changed;
}

// rebuild a recipe's file
Bytes apply(const json::Value &rec, std::map<std::string, std::optional<Bytes>> &sources, const std::map<int, int> &opmap) {
    const json::Value *srcs = rec.get("sources");
    if (!srcs) throw Stop("dc recipe without sources");
    for (const auto &[n, h] : srcs->fields) {
        auto it = sources.find(n);
        if (it == sources.end()) throw Fail("missing source " + n);
        if (!it->second) throw Fail("TypeError: a bytes-like object is required, not 'NoneType'");
        if (sha256_hex(*it->second) != h.s) throw Fail("source " + n + " differs from the one the recipe was made from");
    }
    std::map<std::pair<std::string, char>, Bytes> cache;
    Bytes out;
    for (const json::Value &op : rec.get("ops")->items) {
        const std::string &k = op.items.at(0).s;
        if (k == "z") out.resize(out.size() + size_t(op.items.at(1).i), 0);
        else if (k == "l") {
            const std::string &h = op.items.at(1).s;
            for (size_t i = 0; i + 1 < h.size(); i += 2) out.push_back(uint8_t(std::stoul(h.substr(i, 2), nullptr, 16)));
        } else {
            const std::string &name = op.items.at(1).s;
            const char x = op.items.at(2).s.empty() ? 'r' : op.items.at(2).s[0];
            const int64_t j = op.items.at(3).i, n = op.items.at(4).i;
            auto c = cache.find({name, x});
            if (c == cache.end()) c = cache.emplace(std::make_pair(name, x), xform(*sources.at(name), x, opmap)).first;
            const Bytes &b = c->second;
            const int64_t a = std::clamp<int64_t>(j, 0, int64_t(b.size())), e = std::clamp<int64_t>(j + n, a, int64_t(b.size()));
            out.insert(out.end(), b.begin() + a, b.begin() + e);
        }
    }
    const json::Value *slots = rec.get("slots");
    for (const json::Value &s : slots->items) {
        const int64_t o = s.items.at(0).i;
        const uint64_t v = uint64_t(s.items.at(1).i);
        if (o < 0 || o + 8 > int64_t(out.size())) throw Stop("struct.error: pack_into out of range");
        for (int k = 0; k < 8; k++) out[size_t(o + k)] = uint8_t(v >> (8 * k));
    }
    if (const json::Value *dc = rec.get("dc"); dc && dc->truthy()) {
        const int64_t reloc = rec.get("body_end")->i, nb = (reloc + 63) / 64;
        Bytes bm(size_t(nb), 0);
        for (const json::Value &s : slots->items) {
            const int64_t w = s.items.at(0).i / 8;
            bm.at(size_t(w / 8)) |= uint8_t(1 << (w % 8));
        }
        for (int k = 0; k < 4; k++) out.push_back(uint8_t(uint32_t(nb) >> (8 * k)));
        out.insert(out.end(), bm.begin(), bm.end());
    }
    if (int64_t(out.size()) != rec.get("size")->i || sha256_hex(out) != rec.get("sha256")->s) throw Fail("rebuilt file differs from the recipe target");
    return out;
}

}  // namespace

int dc_recipes(const std::vector<std::string> &argv) {
    const Args a(argv, {"--apply"}, {"--project", "--dcconv", "--ps4", "--ps3-disc", "--ps3-update", "--ps3-data2", "--only"});
    const std::string project = a.need("--project"), main4 = a.need("--ps4") + "/u3data/build/main/";
    const fs::path dd = upath(a.need("--dcconv"));
    json::Value R;
    {
        const Bytes gz = read_file(dd / "dc-recipes.json.gz");
        if (!json::parse(inflate::gunzip(std::string(gz.begin(), gz.end())), R)) throw Stop("dc-recipes.json.gz is not JSON");
    }
    std::map<int, int> opmap;
    {
        json::Value s;
        if (!json::parse(text_file(dd / "schema-oldconv.json"), s)) throw Stop("schema-oldconv.json is not JSON");
        if (const json::Value *o = s.get("opmap"))
            for (const auto &[k, v] : o->fields) opmap[std::stoi(k)] = int(v.i);
    }
    Ps3Index idx(a.get("--ps3-disc", ""), a.get("--ps3-update", ""), "");   // --ps3-data2: only its net18.bin, below
    std::map<std::string, std::optional<Bytes>> cache;
    auto src = [&](const std::string &name) -> std::optional<Bytes> {
        auto it = cache.find(name);
        if (it != cache.end()) return it->second;
        const size_t c = name.find(':');
        const std::string kind = name.substr(0, c), rel = name.substr(c + 1);
        std::optional<Bytes> d;
        if (kind == "ps4") {
            if (!fs::exists(upath(main4 + rel))) throw Fail("[Errno 2] No such file or directory: '" + main4 + rel + "'");
            d = read_file(upath(main4 + rel));
        } else
            d = idx.read(rel, kind.substr(kind.find('/') + 1));
        cache[name] = d;
        return d;
    };
    std::vector<std::pair<std::string, int>> tot;
    auto count = [&](const std::string &k) {
        for (auto &x : tot)
            if (x.first == k) { x.second++; return; }
        tot.push_back({k, 1});
    };
    std::vector<const std::pair<std::string, json::Value> *> recs;
    for (const auto &f : R.fields) recs.push_back(&f);
    // by name, modules.bin last: it holds the sizes of the looks.bin and net.bin this step builds
    std::stable_sort(recs.begin(), recs.end(), [](const auto *x, const auto *y) {
        return std::pair(x->first == MODULES_KEY, x->first) < std::pair(y->first == MODULES_KEY, y->first);
    });
    const std::string only = a.get("--only", "");
    uint64_t looks_size = 0;   // the looks.bin this step built (its modules.bin size word)
    uint64_t net_size = 0;     // and the net.bin
    // the server-values rule: the server's net18.bin (--ps3-data2) against the PS3 1.19 net.bin, compared once
    std::optional<Dc> net119, net18;
    std::optional<ServerChanges> server;
    std::string no_server;   // why the rule does not run
    bool server_read = false;
    auto server_changes_once = [&]() -> const ServerChanges * {
        if (server_read) return server ? &*server : nullptr;
        server_read = true;
        const std::string d2 = a.get("--ps3-data2", "");
        const fs::path f = upath(d2 + "/net18.bin");
        const std::optional<Bytes> n = src("ps3/patch18:dc1/ps4/net.bin");
        if (d2.empty() || !fs::exists(f)) no_server = "no server net18.bin";
        else if (!n) no_server = "the PS3 1.19 net.bin not found";
        else if (const Bytes s = read_file(f); s == *n) no_server = "the server's net18.bin is the PS3 1.19 net.bin";
        else {
            net119.emplace(*n, "PS3 1.19 net.bin");
            net18.emplace(s, "net18.bin");
            server = server_changes(*net119, *net18);
        }
        return server ? &*server : nullptr;
    };
    for (const auto *kv : recs) {
        const std::string &key = kv->first;
        const json::Value &rec = kv->second;
        if (!only.empty() && key.find(only) == std::string::npos) continue;
        if (key.find("/dc1/ps4/render-settings/") != std::string::npos) {   // convert-dc1 makes these exactly (dcconv render-settings rule)
            count("render-settings (convert-dc1)");
            continue;
        }
        const size_t sl = key.find('/');
        const fs::path dst = upath(project + "/work/" + key.substr(0, sl) + "/u3data/build/main/" + key.substr(sl + 1));
        const std::string want = rec.get("sha256")->s;
        // the recipe's bytes plus a converter rule (option boxes, co-op look colours, the looks size, the Tau's 1.19
        // aim): compared with dst below
        const bool menu = key == MENU_KEY || key == LOOKS_KEY || key == MODULES_KEY || key == NAL_KEY || net_key(key);
        if (!menu && fs::exists(dst) && sha_file(dst) == want) {
            count("already");
            continue;
        }
        Bytes out;
        try {
            std::map<std::string, std::optional<Bytes>> s;
            for (const auto &[n, h] : rec.get("sources")->fields) s[n] = src(n);
            out = apply(rec, s, opmap);
            if (key == MENU_KEY) std::printf("menu.bin: %d Custom Game option rows open a drop-down box\n", option_boxes(out));
            if (key == LOOKS_KEY) {
                const std::optional<Bytes> store = src("ps4:dc1/ps4/bp-store.bin");
                if (!store) throw Fail("bp-store.bin not found");
                std::printf("looks.bin: %d co-op looks take their skin's colours\n", coop_look_colours(out, *store));
                looks_size = out.size();
            }
            if (key == NAL_KEY) {
                // the Tau rule only adds to the recipe's file: when it cannot apply (a PS3 net.bin missing, a word that is
                // not the 1.13 value, records that do not line up) the file stays as the recipe builds it, whole, and the
                // import goes on
                Bytes tau = out;
                try {
                    const std::optional<Bytes> n113 = src("ps3/patch13:dc1/ps4/net.bin"), n119 = src("ps3/patch18:dc1/ps4/net.bin");
                    if (!n113 || !n119) throw Fail("the PS3 1.13 / 1.19 net.bin not found");
                    const int n = tau_aim_119(tau, *n113, *n119);
                    out.swap(tau);
                    std::printf("net-always-loaded.bin: %d Tau Sniper aim values as on PS3 1.19\n", n);
                } catch (const std::exception &ex) {
                    std::printf("net-always-loaded.bin: Tau Sniper aim rule skipped, its values stay as on PS4 (%s)\n", ex.what());
                }
            }
            if (net_key(key)) {
                // the server's values only add to the recipe's file: when the rule cannot run, the file stays as the
                // recipe builds it and the import goes on
                const std::string what = key.substr(0, key.find('/')) + " net.bin";
                try {
                    if (const ServerChanges *c = server_changes_once()) {
                        const CarryReport r = carry_server_values(out, *net119, *c);
                        std::string ids;
                        for (uint32_t sid : r.skipped) ids += " " + hex8(sid) + " (" + r.why.at(sid) + ")";
                        std::printf("%s: the server's net18.bin: %zu values written in %zu symbols, %zu symbols already as the server has them, "
                                    "%zu symbols with another layout (left to the steps that read them), %zu not placed exactly:%s\n",
                                    what.c_str(), r.words, r.carried.size(), r.already.size(), c->reshaped.size(), r.skipped.size(), ids.c_str());
                    } else
                        std::printf("%s: no server values (%s)\n", what.c_str(), no_server.c_str());
                } catch (const std::exception &ex) {
                    std::printf("%s: server values skipped, the file stays as the recipe builds it (%s)\n", what.c_str(), ex.what());
                }
            }
            if (key == NET_KEY) {
                const std::optional<Bytes> n119 = src("ps3/patch18:dc1/ps4/net.bin");
                try {
                    if (!net18 && !n119) throw Fail("the PS3 1.19 net.bin not found");
                    out = weapon_skin_tables(out, net18 ? *net18 : Dc(*n119, "PS3 1.19 net.bin"));
                } catch (const std::exception &ex) {
                    std::printf("net.bin: the weapon skin tables stay as the recipe builds them (%s)\n", ex.what());
                }
                net_size = out.size();
            }
            if (key == MODULES_KEY) {   // the looks module's size word: the looks.bin this step writes
                if (!looks_size) {
                    const fs::path lk = upath(project + "/work/overlay-r3/u3data/build/main/dc1/ps4/looks.bin");
                    if (fs::exists(lk)) looks_size = fs::file_size(lk);
                }
                if (looks_size) wr64le(&out[module_size_slot(Dc(out, "modules.bin"), "looks")], looks_size);
                if (const fs::path nb = upath(project + "/work/overlay-r3/u3data/build/main/dc1/ps4/net.bin"); !net_size && fs::exists(nb))
                    net_size = fs::file_size(nb);
                if (net_size) wr64le(&out[module_size_slot(Dc(out, "modules.bin"), "net")], net_size);
            }
        } catch (const Fail &ex) {
            count("failed");
            std::printf("FAILED %s %s\n", key.c_str(), ex.what());
            continue;
        } catch (const Stop &ex) {
            count("failed");
            std::printf("FAILED %s %s\n", key.c_str(), ex.what());
            continue;
        }
        if (menu && fs::exists(dst) && read_file(dst) == out) {
            count("already");
            continue;
        }
        count("rebuilt");
        if (a.has("--apply")) {
            fs::create_directories(dst.parent_path());
            write_file_replace(dst, out);
        }
    }
    std::string d = "{";
    int failed = 0;
    for (size_t i = 0; i < tot.size(); i++) {
        d += (i ? ", '" : "'") + tot[i].first + "': " + std::to_string(tot[i].second);
        if (tot[i].first == "failed") failed = tot[i].second;
    }
    std::printf("dc-recipes: %s} %s\n", d.c_str(), a.has("--apply") ? "" : "(dry run, nothing written)");
    return failed ? 1 : 0;
}

}  // namespace u3
