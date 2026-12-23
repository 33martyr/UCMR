// Recipe steps convert-levels-port / -r2 / -r3: the converted level paks of overlay-port / -r2 / -r3, rebuilt row by
// row from plan.tsv with the current converter (f525859, and the sky converter for the sky rows), all C++ in dctools/.
//   u3fix levels <family> --project P --job J --ps4 D --ps3-disc D --ps3-update D --ps3-data2 D --ps3-dlcmaps D
//                [--apply] [--only REGEX] [--strict] [--jobs N] [--cache-mb N] [--keep-work]
//
// A plan row names the level, its method, options, the PS3 source (archive + pak) and the sha256 the result must have.
// A file already equal to that sha256 is skipped. A row that is not 'identical' never replaces an existing file, except a
// 'base' row whose file is neither its own result nor the finished reference (an older plan's build). An 'identical'
// row whose build differs is reported and not installed. Replaced files are not backed up (an older import's
// work/backup-pak23-levels/ is removed). Rows hidden by a higher overlay ($RECIPE_SHADOWED) are not built.
// The PS3 sources: ps3idx.tsv (every pak23 level pak of the player's PS3 archives, in source priority) and one extract
// per row (a GOTY disc stands in for the DLC map packs); both caches are dropped when the PS3 inputs change.
// In C++: empty (dctools/ps4writer.cpp), ingame (dctools/ps4ingame.cpp), vischeat, windoff, hud (dctools/texcodec.cpp),
// stage (dctools/ps4stage.cpp with the survey of the retail paks in scratch/pak23-levels-work/res; data/overrides/
// <overlay>/<name>.json: gobo), sky (dctools/ps4stage.cpp sky_convert: the sky converter's version with its plan,
// shared template bundle and paramfix; data/water_templates.json), copy (another plan row's build under this name),
// slice / havok (the Lab maps 34 and 37: one sub-package of a PS3 '-ingame12' pak converted, or its Havok background
// collision alone; dctools/slicepak.cpp, collision.cpp).
// The Lab maps (recipe 1.35.0, the owner's call; they were left out from 1.15.0): archive 'labsrc' = the Lab level paks
// of dlc-patch13 and the DATA2 Lab packs (lab-multi-01-7, actor-parts-7, lab-trench-v1-7; a later one wins). A player
// without those packs gets no Lab levels: the rows are left out, as a DLC map pack the import did not find.
// The community server's data (--ps3-data2, dctools/serverdata.cpp: the packs its net18.bin lists): the PS3 game reads
// a level pak from them before its own archives once online, so a row whose PS3 source pak the server gives with other
// bytes than the row's own archive is built from the server's pak (the plan's sha256 is the result for the player's own
// PS3 files, so such a row is installed whatever its hash, and built again each time the step runs). A server pak equal
// to the game's own changes nothing. The import's own run (no server data) is the same as before.
#include "u3fix.hpp"
#include "proc.hpp"
#include "psarc.hpp"
#include "collision.hpp"
#include "slicepak.hpp"
#include "serverdata.hpp"
#include "ps4ingame.hpp"
#include "vischeat.hpp"
#include "windoff.hpp"
#include "ndpak.hpp"
#include "texcodec.hpp"
#include "ps4stage.hpp"
#include "ps4writer.hpp"
#include "../wall-emblem/wall_emblem.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <regex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace u3 {
namespace {

std::string g_here, g_project, g_ps4, g_disc, g_update, g_data2, g_dlcmaps;
using Row = std::map<std::string, std::string>;
std::vector<Row> g_plan;   // every plan row (a 'copy' row builds its source row)
fs::path g_tmp;   // <project>/scratch/pak23-levels-work
std::set<std::string> g_anim;   // animated actor names for the ingame converter (made once, before the workers)
// (archive, src) of the rows whose PS3 source the server's data replaces -> the server's pak (set before the workers)
std::map<std::pair<std::string, std::string>, serverdata::File> g_server;

// wall emblems (wall-emblem/wall_emblem.hpp): the stage row of every '<map>-multi' level the game loads (the highest
// overlay in the whole plan); its PS3 source gives the level's emblem patches, its build gives the actors, and the
// level's ingame12 row places one spawner per actor. Actors go to overlay-r3's actor33 (the top overlay).
std::map<std::string, Row> g_emblem_stage;
std::mutex g_actor_mu;
std::map<std::pair<std::string, std::string>, std::vector<std::pair<std::string, Bytes>>> g_actors;   // (overlay, name) -> actors

// The plan's sha256 (a Game of the Year disc without the DLC map packs gives the DLC levels from goty-dlc.psarc; every
// row's source is the same there)
// '-': no hash recorded since the converter changed (its Lab map pack was not at hand); the build is installed as made
bool plan_sha(const Row &r, const std::string &h) { return h == r.at("sha256"); }
bool plan_open(const Row &r) { return r.at("sha256") == "-"; }

std::vector<Row> plan_rows() {
    std::vector<Row> rows;
    std::vector<std::string> hdr;
    std::string t = text_file(upath(g_here + "/plan.tsv"));
    size_t a = 0;
    for (size_t k = 0; k <= t.size(); k++) {
        if (k < t.size() && t[k] != '\n') continue;
        const std::string l = t.substr(a, k - a);
        a = k + 1;
        if (l.empty() || l[0] == '#' || py_split(l).empty()) continue;
        std::vector<std::string> f;
        size_t b = 0;
        for (size_t j; (j = l.find('\t', b)) != std::string::npos; b = j + 1) f.push_back(l.substr(b, j - b));
        f.push_back(l.substr(b));
        if (f[0] == "family") { hdr = f; continue; }
        Row r;
        for (size_t i = 0; i < hdr.size() && i < f.size(); i++) r[hdr[i]] = f[i];
        if (r["method"] == "stage" && stage::sky_level(r["name"])) {   // a sky level is always the sky converter's
            r["method"] = "sky";
            r["version"] = "sky";
            r["opts"] = "-";
        }
        rows.push_back(r);
    }
    return rows;
}

std::string version_of(const Row &r) { return r.at("version") == "sky" ? "sky" : "f525859"; }   // the current converter only
fs::path ps4main() { return upath(g_ps4) / "u3data" / "build" / "main"; }

// the two retail default lightmap textures (from the player's PS4 copy), which the stage converter always carries
std::shared_ptr<std::vector<stage::BundleTex>> default_lightmap_texels() {
    static std::mutex lock;
    static std::shared_ptr<std::vector<stage::BundleTex>> v;
    std::lock_guard<std::mutex> g(lock);
    if (!v) v = std::make_shared<std::vector<stage::BundleTex>>(stage::default_lightmaps(ps4main() / "pak23" / "ps4"));
    return v;
}
// data/program_twins.tsv ('level <TAB> PS3 material <TAB> retail key', README 'Program twins'): the program twins of one
// level, the same in every overlay
std::map<std::string, std::string> program_twins(const std::string &level) {
    static std::mutex lock;
    static std::optional<std::map<std::string, std::map<std::string, std::string>>> all;
    std::lock_guard<std::mutex> g(lock);
    if (!all) {
        all.emplace();
        const fs::path f = upath(g_here + "/data/program_twins.tsv");
        if (fs::exists(f)) {
            const Bytes b = read_file(f);
            const std::string t(b.begin(), b.end());
            size_t a = 0;
            while (a < t.size()) {
                size_t e = t.find('\n', a);
                if (e == std::string::npos) e = t.size();
                std::string line = t.substr(a, e - a);
                a = e + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty() || line[0] == '#') continue;
                const size_t t1 = line.find('\t'), t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
                if (t2 == std::string::npos) continue;
                (*all)[line.substr(0, t1)][line.substr(t1 + 1, t2 - t1 - 1)] = line.substr(t2 + 1);
            }
        }
    }
    auto it = all->find(level);
    return it == all->end() ? std::map<std::string, std::string>() : it->second;
}
// The mkplan survey of the retail PS4 pak23 (C++, dctools/stageplan.cpp), made again when it is missing or empty or the
// retail paks changed (their names, sizes and times, in res/.paks): a survey made from an unreadable or incomplete PS4
// folder had no templates, so every "stage" level failed with "no fallback material", import after import.
fs::path res_dir() {
    static std::mutex lock;
    static bool checked = false;   // once per run
    std::lock_guard<std::mutex> g(lock);
    const fs::path d = g_tmp / "res", paks = ps4main() / "pak23" / "ps4";
    if (checked) return d;
    checked = true;
    std::vector<std::string> sig;
    std::error_code ec;
    for (const auto &e : u3::ps4_dir(utf8(paks))) {
#ifdef _WIN32
        struct _stat64 st;
        if (_wstat64(e.path().wstring().c_str(), &st)) continue;
#else
        struct stat st;
        if (::stat(e.path().c_str(), &st)) continue;
#endif
        sig.push_back(fmt("%s %lld %lld", utf8(e.path().filename()).c_str(), (long long)st.st_size, (long long)st.st_mtime));
    }
    std::sort(sig.begin(), sig.end());
    std::string s;
    for (const std::string &x : sig) s += x + "\n";
    const std::string stamp = sha256_hex(Bytes(s.begin(), s.end()));
    const bool have = fs::exists(d / "ps4tex.tsv") && fs::file_size(d / "ps4tex.tsv", ec) > 0 && !ec &&
                      fs::exists(d / "ps4mats.jsonl.gz") && fs::exists(d / ".paks") && py_rstrip(text_file(d / ".paks")) == stamp;
    if (!have) {
        stage::make_res(d, paks);
        write_text(d / ".paks", stamp);
    }
    return d;
}

// the PS3 inputs' signature: TMP/ps3, labsrc and ps3idx.tsv are dropped when it changes
void walk_sig(const fs::path &top, const fs::path &dp, std::vector<std::string> &sig) {
    std::vector<std::string> files;
    std::vector<fs::path> dirs;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(dp, ec)) {
        if (e.is_directory()) dirs.push_back(e.path());
        else files.push_back(utf8(e.path().filename()));
    }
    std::sort(files.begin(), files.end());
    for (const std::string &n : files) {
        if (!(n.size() > 6 && n.compare(n.size() - 6, 6, ".psarc") == 0) && n != "net18.bin") continue;
#ifdef _WIN32
        struct _stat64 st;
        if (_wstat64((dp / upath(n)).wstring().c_str(), &st)) continue;
#else
        struct stat st;
        if (::stat((dp / upath(n)).c_str(), &st)) continue;
#endif
        sig.push_back(fmt("%s %lld %lld", win_path(utf8(fs::relative(dp / upath(n), top))).c_str(), (long long)st.st_size, (long long)st.st_mtime));
    }
    std::string rel = utf8(fs::relative(dp, top));
    if (std::count(rel.begin(), rel.end(), '/') >= 3) return;
    for (const fs::path &d : dirs) walk_sig(top, d, sig);
}
void drop_stale_ps3_caches() {
    std::vector<std::string> sig, dirs = {g_update};
    for (const std::string &d : dir_list(g_dlcmaps)) dirs.push_back(d);   // one or more DLC folders ('|' between them)
    if (dir_list(g_dlcmaps).empty()) dirs.push_back(g_dlcmaps);
    dirs.push_back(g_disc);
    dirs.push_back(g_data2);
    for (const std::string &f : dirs) {
        sig.push_back(f);
        if (!f.empty() && fs::is_directory(upath(f))) walk_sig(upath(f), upath(f), sig);
    }
    std::string s;
    for (size_t i = 0; i < sig.size(); i++) s += (i ? "\n" : "") + sig[i];
    const std::string h = sha256_hex(Bytes(s.begin(), s.end()));
    const fs::path stamp = g_tmp / ".ps3-inputs";
    if (!fs::exists(stamp) || py_rstrip(text_file(stamp)) != h) {
        std::error_code ec;
        fs::remove_all(g_tmp / "ps3", ec);
        fs::remove_all(g_tmp / "labsrc", ec);
        fs::remove(g_tmp / "ps3idx.tsv", ec);
        fs::create_directories(g_tmp);
        write_text(stamp, h);
    }
}

// ps3idx.tsv: every pak23 level pak of the PS3 archives in source priority (name, prio, archive, entry, size, path)
std::map<std::pair<std::string, std::string>, std::vector<std::string>> ps3_index() {
    const fs::path f = g_tmp / "ps3idx.tsv";
    if (!fs::exists(f)) {
        std::vector<std::pair<std::string, std::string>> arcs = {{"dlc-patch18", g_update + "/dlc-patch18.psarc"}, {"dlc-patch13", g_update + "/dlc-patch13.psarc"}};
        for (int k = 1; k <= 4; k++) {   // each pack from the first DLC folder that has it (missing packs: not listed)
            const std::string a = first_with(g_dlcmaps, "dlc-map" + std::to_string(k) + ".psarc");
            if (!a.empty()) arcs.push_back({"dlc-map" + std::to_string(k), a});
        }
        arcs.push_back({"goty-patch", g_disc + "/goty-patch.psarc"});
        arcs.push_back({"goty-dlc", g_disc + "/goty-dlc.psarc"});
        arcs.push_back({"pak23", g_disc + "/build/main/pak23.psarc"});
        std::vector<std::string> d2;
        for (const std::string &dir : {g_data2 + "/build/main", g_data2 + "/build/main/pak23"}) {
            if (!fs::is_directory(upath(dir))) continue;
            for (const auto &e : fs::directory_iterator(upath(dir))) {
                std::string n = utf8(e.path().filename()), l = n;
                for (char &c : l) c = char(tolower((unsigned char)c));
                if (e.is_regular_file() && l.size() > 6 && l.compare(l.size() - 6, 6, ".psarc") == 0) d2.push_back(dir + "\\" + n);
            }
        }
        std::sort(d2.begin(), d2.end());
        for (const std::string &p : d2) {
            std::string b = p.substr(p.find_last_of("/\\") + 1);
            arcs.push_back({b.substr(0, b.size() - 6), p});
        }
        std::string out = "name\tprio\tarchive\tentry\tsize\tpath\n";
        for (size_t pr = 0; pr < arcs.size(); pr++) {
            const auto &[k, a] = arcs[pr];
            if (!fs::exists(upath(a))) continue;
            Psarc p(upath(a));
            for (size_t i = 0; i < p.names.size(); i++) {
                const std::string &nm = p.names[i];
                if (nm.size() < 4 || nm.compare(nm.size() - 4, 4, ".pak") != 0 || (nm.find("/pak23/") == std::string::npos && nm.find('/') != std::string::npos)) continue;
                std::string b = nm.substr(nm.find_last_of('/') == std::string::npos ? 0 : nm.find_last_of('/') + 1);
                out += fmt("%s\t%zu\t%s\t%zu\t%llu\t%s\n", b.substr(0, b.size() - 4).c_str(), pr, k.c_str(), i + 1, (unsigned long long)p.length(i + 1), a.c_str());
            }
        }
        fs::create_directories(g_tmp);
        write_text(f, out);
    }
    std::map<std::pair<std::string, std::string>, std::vector<std::string>> idx;
    std::string t = text_file(f);
    size_t a = 0;
    for (size_t k = 0; k <= t.size(); k++) {
        if (k < t.size() && t[k] != '\n') continue;
        const std::string l = t.substr(a, k - a);
        a = k + 1;
        if (l.empty()) continue;
        std::vector<std::string> x;
        size_t b = 0;
        for (size_t j; (j = l.find('\t', b)) != std::string::npos; b = j + 1) x.push_back(l.substr(b, j - b));
        x.push_back(l.substr(b));
        if (x[0] != "name" && x.size() >= 6) idx.emplace(std::make_pair(x[0], x[2]), x);   // the first one wins
    }
    return idx;
}

// the Lab level sources ('labsrc', dctools/slicepak.cpp lab_paks)
const std::map<std::string, std::pair<std::string, size_t>> &lab_index() { return slicepak::lab_paks(g_update, g_data2); }

Bytes ps3_entry(const Row &row, const std::map<std::pair<std::string, std::string>, std::vector<std::string>> &idx) {
    const std::string &arch = row.at("archive"), &src = row.at("src");
    if (arch == "labsrc") return slicepak::lab_pak(g_update, g_data2, src);
    if (auto s = g_server.find({arch, src}); s != g_server.end()) return s->second.read();
    auto it = idx.find({src, arch});
    if (it == idx.end() && arch.rfind("dlc-map", 0) == 0) it = idx.find({src, "goty-dlc"});   // a GOTY disc without the DLC map packs
    if (it == idx.end()) throw Stop("PS3 source " + src + " not in " + arch);
    Psarc a(upath(it->second[5]));
    return a.read(size_t(std::stoull(it->second[3])));
}

// the scratch / read cache path of a row's PS3 source (a server's pak: its own folder, never the archive's)
fs::path ps3_path(const Row &row) {
    const std::string &arch = row.at("archive"), &src = row.at("src");
    return g_tmp / "ps3" / upath(g_server.count({arch, src}) ? "server" : arch) / upath(src + ".pak");
}

fs::path ps3_source(const Row &row, const std::map<std::pair<std::string, std::string>, std::vector<std::string>> &idx) {
    const fs::path p = ps3_path(row), d = p.parent_path();
    if (have_read_cache(p)) return p;   // extracted straight into the RAM cache by the prefetcher
    if (!fs::exists(p)) {
        fs::create_directories(d);
        write_file_replace(p, ps3_entry(row, idx));
    }
    return p;
}

// A HUD texture's name: its path below art/, without the file type, in lower case.
std::string hud_name(const std::string &path) {
    std::string name = path;
    const size_t mark = name.find("/art/");
    if (mark != std::string::npos) name = name.substr(mark + 5);
    const size_t cut = name.rfind(".tga/");
    if (cut != std::string::npos) name = name.substr(0, cut);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return name;
}

// One level of a BC1 picture as RGBA (PS3: plain blocks, the levels back to back; PS4: every level tiled and padded).
tc::Img hud_level(const Pak &p, const PakTexture &t, uint32_t want) {
    const Bytes data = p.vram_bytes(t.vramOffset, t.vramSize);
    uint32_t w = t.width, h = t.height;
    size_t at = 0;
    for (uint32_t level = 0;; level++) {
        const auto [bw, bh] = tc::blocks(w, h, true);
        const size_t len = size_t(bw) * bh * 8, tiled = size_t(tc::ps4_tiled_size(w, h, 1, 8));
        if (level == want) {
            if (at + (p.ps3 ? len : tiled) > data.size()) throw Stop("ValueError: HUD texture " + t.path + " is cut short");
            Bytes lin = p.ps3 ? Bytes(data.begin() + std::ptrdiff_t(at), data.begin() + std::ptrdiff_t(at + len))
                              : tc::detile_mip(data.data() + at, tiled, bw, bh, 8);
            lin.resize(len);
            return tc::decode(lin, w, h, "DXT1");
        }
        at += p.ps3 ? len : tiled;
        w = std::max(1u, w >> 1), h = std::max(1u, h >> 1);
    }
}

// A BC1 level at twice the size: each texel becomes 2x2 texels. A block keeps its two colours and only its sixteen
// choices spread over four blocks, so the result holds exactly the texels of the level it was made from.
Bytes hud_double(const uint8_t *lin, uint32_t bw, uint32_t bh) {
    Bytes out(size_t(bw) * 2 * bh * 2 * 8);
    for (uint32_t by = 0; by < bh * 2; by++)
        for (uint32_t bx = 0; bx < bw * 2; bx++) {
            const uint8_t *s = lin + (size_t(by / 2) * bw + bx / 2) * 8;
            uint8_t *d = &out[(size_t(by) * bw * 2 + bx) * 8];
            std::copy(s, s + 4, d);
            for (uint32_t y = 0; y < 4; y++) {
                const uint8_t row = s[4 + (by & 1) * 2 + y / 2];
                uint8_t v = 0;
                for (uint32_t x = 0; x < 4; x++) v |= uint8_t(((row >> (((bx & 1) * 2 + x / 2) * 2)) & 3) << (x * 2));
                d[4 + y] = v;
            }
        }
    return out;
}

// True when the PS4 picture is another drawing than the PS3 one: at the PS3's size, at least one texel in a hundred
// is far off (a colour channel differs by more than 64 of 255). A picture that was only enlarged stays far below that.
bool hud_redrawn(const tc::Img &ps3, const tc::Img &ps4) {
    const size_t n = size_t(ps3.w) * ps3.h;
    size_t off = 0;
    for (size_t i = 0; i < n; i++) {
        int worst = 0;
        for (int c = 0; c < 3; c++) worst = std::max(worst, std::abs(int(ps3.px[4 * i + c]) - int(ps4.px[4 * i + c])));
        off += worst > 64;
    }
    return off * 100 >= n;
}

// overlay-r3 hud.pak: the PS4 game kept small copies of two HUD textures (gun-galil-trans, the distress font); their
// full-size PS3 DXT1 texels are tiled 1:1 as PS4 BC1 and appended to the VRAM in this order. Only the two VRAM_DESC
// records (VRAM offset, size, format 0x47, mips, width, height, flag 3) and the header VRAM size change.
// After them come the multiplayer pictures: every redrawn HUD texture gets a block that holds its PS4 texels and the
// PS3 picture in the same layout (see the loop below); only that record's VRAM offset and size change.
Bytes hud_convert(const fs::path &retail, const fs::path &ps3) {
    const Pak r(retail), p(ps3);
    Bytes d = r.d;
    std::map<uint64_t, Bytes> texels;   // the new texels of the replaced textures, by their place in the retail VRAM
    const std::vector<PakTexture> t4s = r.textures(), t3s = p.textures();
    auto find = [](const std::vector<PakTexture> &ts, const std::string &s) -> const PakTexture & {
        for (const PakTexture &t : ts)
            if (t.path.find("/" + s + "/") != std::string::npos) return t;
        throw Stop("IndexError: no texture " + s);
    };
    auto put32 = [&](uint64_t o, uint32_t v) { for (int i = 0; i < 4; i++) d.at(o + i) = uint8_t(v >> (8 * i)); };
    for (const char *s : {"art/general/hud/guns/gun-galil-trans.tga", "art/general/textures/font/distress.tga"}) {
        const PakTexture &t4 = find(t4s, s), &t3 = find(t3s, s);
        const auto f = tc::ps3_format(t3);
        if (!f || f->kind != "DXT1") throw Stop("AssertionError: " + (f ? f->kind : std::string("None")));
        texels[t4.vramOffset] = tc::ps3_to_ps4_texels(p.vram_bytes(t3.vramOffset, t3.vramSize), t3.width, t3.height, t3.mips, f->bpb);
        const uint64_t b = r.pbase(t4.page) + t4.off + 0x20;
        put32(b + 0x1c, 0x47);
        put32(b + 0x24, t3.mips);
        put32(b + 0x28, t3.width);
        put32(b + 0x2c, t3.height);
        put32(b + 0x34, 3);
    }
    // Multiplayer shows the PS3 game's HUD pictures where the remaster drew new ones (bullets, weapon pictures,
    // ...); the campaign keeps the remaster's. Such a texture gets new texels: {the PS4 picture as it is, the PS3 picture in the same layout, a 512-byte tail}, and the record's size
    // covers all three. The game loads the whole block and shows its first picture; in a net game the helper
    // exchanges the two pictures (the tail tells it that a block is one of these, and which picture is in front).
    // The PS3 picture in the PS4 layout: the PS3 levels are the PS4 levels below the top one, and the top level is the
    // PS3 top level with every texel doubled. Controller button pictures stay the PS4's, and so do the
    // reticles: the remaster's are the same drawings with twice the detail.
    std::map<std::string, const PakTexture *> ps3_by_name;
    for (const PakTexture &t : t3s) ps3_by_name[hud_name(t.path)] = &t;
    for (const PakTexture &t4 : t4s) {
        const std::string name = hud_name(t4.path);
        if (name.rfind("general/hud/", 0) != 0 && name.rfind("general/net/", 0) != 0) continue;
        if (name.rfind("general/hud/buttons/", 0) == 0 || name.rfind("general/hud/reticles/", 0) == 0) continue;
        const auto it = ps3_by_name.find(name);
        if (it == ps3_by_name.end()) continue;
        const PakTexture &t3 = *it->second;
        const auto f = tc::ps3_format(t3);
        if (!f || f->kind != "DXT1" || (t4.format != 0x47 && t4.format != 0x48) || t4.unk34 != 3) continue;
        const bool twice = t4.width == 2 * t3.width && t4.height == 2 * t3.height && t4.mips == t3.mips + 1;
        const bool same = t4.width == t3.width && t4.height == t3.height && t4.mips == t3.mips;
        if ((!twice && !same) || t3.width < 4 || t3.height < 4) continue;
        const uint64_t size = tc::ps4_tiled_size(t4.width, t4.height, t4.mips, 8);
        const uint64_t ps3_size = tc::ps3_linear_size(t3.width, t3.height, t3.mips, 8);
        if (t4.vramSize != size || t3.vramSize < ps3_size) continue;
        if (!hud_redrawn(hud_level(p, t3, 0), hud_level(r, t4, twice ? 1 : 0))) continue;
        const Bytes src = p.vram_bytes(t3.vramOffset, t3.vramSize);
        Bytes lin;
        if (twice) {
            const auto [bw, bh] = tc::blocks(t3.width, t3.height, true);
            lin = hud_double(src.data(), bw, bh);
        }
        lin.insert(lin.end(), src.begin(), src.begin() + std::ptrdiff_t(ps3_size));
        const Bytes other = tc::ps3_to_ps4_texels(lin, t4.width, t4.height, t4.mips, 8);
        if (other.size() != size) throw Stop("AssertionError: HUD picture " + name + " has " + std::to_string(other.size()) + " bytes");
        Bytes both = r.vram_bytes(t4.vramOffset, t4.vramSize);
        Bytes tail(512, 0);
        const char mark[] = "U3HUDPS3";
        std::copy(mark, mark + 8, tail.begin());
        for (int i = 0; i < 4; i++) tail[8 + i] = uint8_t(size >> (8 * i)), tail[12 + i] = uint8_t(t4.hash >> (8 * i));
        both.insert(both.end(), other.begin(), other.end());
        both.insert(both.end(), tail.begin(), tail.end());
        texels[t4.vramOffset] = std::move(both);
    }
    // The VRAM: every texture's texels in the retail order, one directly after the other. No bytes may be left between
    // two textures: the game reads the file in 512 KB pieces, and when a piece begins in such a gap it writes the gap's
    // bytes over the next texture (the treasure icon was noise).
    std::vector<const PakTexture *> order;
    for (const PakTexture &t : t4s) order.push_back(&t);
    std::sort(order.begin(), order.end(), [](const PakTexture *a, const PakTexture *b) { return a->vramOffset < b->vramOffset; });
    Bytes vram;
    uint64_t retail_end = 0;
    for (const PakTexture *t : order) {
        if (t->vramOffset != retail_end) throw Stop("AssertionError: the retail HUD textures are not one after the other");
        retail_end += t->vramSize;
        const auto it = texels.find(t->vramOffset);
        const Bytes now = it != texels.end() ? it->second : r.vram_bytes(t->vramOffset, t->vramSize);
        const uint64_t b = r.pbase(t->page) + t->off + 0x20;
        put32(b + 8, uint32_t(vram.size()));
        put32(b + 12, uint32_t(uint64_t(vram.size()) >> 32));
        put32(b + 0x10, uint32_t(now.size()));
        vram.insert(vram.end(), now.begin(), now.end());
    }
    if (r.vram_base + retail_end != r.d.size()) throw Stop("AssertionError: the retail HUD pak has bytes behind its textures");
    put32(0x20, uint32_t(vram.size()));
    Bytes out(d.begin(), d.begin() + r.vram_base);
    out.insert(out.end(), vram.begin(), vram.end());
    return out;
}

// The short paths of projector-light textures a level names by hash (stage::gobo_hash) without carrying them: on the PS3
// another level of its area has the texture. Looked for in the PS3 level paks whose names begin like the row's, the
// longest common beginning first ("coop-" aside: a co-op level's area is the campaign's), until all are known.
std::map<uint32_t, std::string> gobo_names(const Row &row, std::set<uint32_t> want, const std::map<std::pair<std::string, std::string>, std::vector<std::string>> &idx) {
    auto area = [](const std::string &n) { return n.rfind("coop-", 0) == 0 ? n.substr(5) : n; };
    const std::string own = row.at("src"), me = area(own);
    std::set<std::pair<int64_t, std::pair<std::string, std::string>>> order;   // (-common length, index key)
    for (const auto &[k, v] : idx) {
        const std::string n = area(k.first);
        size_t c = 0;
        while (c < n.size() && c < me.size() && n[c] == me[c]) c++;
        if (k.first != own && c >= me.find('-') && n.find("-ingame") == std::string::npos) order.insert({-int64_t(c), k});
    }
    std::map<uint32_t, std::string> out;
    for (const auto &[c, k] : order) {
        if (want.empty()) break;
        const std::vector<std::string> &e = idx.at(k);
        const Pak q(Psarc(upath(e[5])).read(size_t(std::stoull(e[3]))), k.first + ".pak");
        for (const PakTexture &t : q.textures())
            if (want.erase(stage::gobo_hash(t.path))) {
                const std::string s = t.path.substr(t.path.find("art/"));
                out[stage::gobo_hash(t.path)] = s.substr(0, s.rfind('/'));   // without the '/<hash>.ndb'
            }
    }
    return out;
}

Bytes build(const Row &row, const std::map<std::pair<std::string, std::string>, std::vector<std::string>> &idx) {
    const std::string m = row.at("method"), opts_s = row.at("opts"), ver = version_of(row);
    Env opts;
    std::set<std::string> flags;
    std::vector<std::string> items;
    for (size_t b = 0, j;; b = j + 1) {
        j = opts_s.find(',', b);
        const std::string x = opts_s.substr(b, j == std::string::npos ? std::string::npos : j - b);
        if (!x.empty() && x != "-") items.push_back(x);
        if (j == std::string::npos) break;
    }
    if (opts_s != "" && opts_s != "-")
        for (const std::string &x : items) {
            const size_t eq = x.find('=');
            if (eq != std::string::npos) opts[x.substr(0, eq)] = x.substr(eq + 1);
            else flags.insert(x);
        }
    const fs::path pak4 = ps4main() / "pak23" / "ps4", texdict = ps4main() / "texturedict1" / "ps4" / "TextureDictionaries.csv";
    if (m == "empty") {   // the 248-byte empty level: a login page with an empty login and VRAM table, nothing else
        PakWriter w;
        make_login_and_vram_page(w, w.page(), {}, {});
        const Bytes d = w.build();
        if (d.size() != 248) throw Stop(fmt("AssertionError: %zu", d.size()));
        return d;
    }
    if (m == "hud")   // C++: the retail PS4 hud.pak with two HUD textures replaced by their full-size PS3 versions
        return hud_convert(pak4 / "hud.pak", ps3_source(row, idx));
    if (m == "windoff")   // C++ (dctools/windoff.cpp)
        return windoff_convert(pak4 / upath(row.at("src") + ".pak"), items);
    if (m == "sky") {   // C++ (dctools/ps4stage.cpp sky_convert, the sky converter's version)
        ps3_source(row, idx);
        // the PS3 sky pak: the first extract in archive priority (build_skies.py's order)
        const std::string &lv = row.at("name");
        fs::path sp;
        if (g_server.count({row.at("archive"), row.at("src")})) sp = ps3_path(row);   // the server's pak comes first
        for (const char *a : {"dlc-patch18", "dlc-patch13", "dlc-map1", "dlc-map2", "dlc-map3", "dlc-map4", "goty-patch", "goty-dlc", "pak23"})
            if (sp.empty() && fs::exists(g_tmp / "ps3" / a / upath(lv + ".pak"))) {
                sp = g_tmp / "ps3" / a / upath(lv + ".pak");
                break;
            }
        if (sp.empty() && fs::exists(g_tmp / "ps3" / upath(lv + ".pak"))) sp = g_tmp / "ps3" / upath(lv + ".pak");
        if (sp.empty()) throw Stop("PS3 source " + lv + " not found");
        stage::Options o;
        o.res = res_dir();
        o.pak_dir = pak4;
        o.texdict = texdict;
        o.plan_dir = g_tmp / "sky" / upath(row.at("overlay")) / upath(lv) / "work";
        o.default_lightmaps = default_lightmap_texels();
        return stage::sky_convert(sp, lv, o, upath(g_here + "/data/water_templates.json"));
    }
    if (m == "lights") return stage::lights_convert(ps3_source(row, idx), row.at("name"));   // C++ (dctools/ps4stage.cpp)
    if (m == "vischeat") return vischeat_convert(ps3_source(row, idx));   // C++ (dctools/vischeat.cpp)
    if (m == "copy") {   // another plan row of this overlay built under this name (Lab map 34's stage is map 14's)
        for (const Row &s : g_plan)
            if (s.at("overlay") == row.at("overlay") && s.at("name") == row.at("src") && s.at("method") != "copy") return build(s, idx);
        throw Stop("copy: no plan row " + row.at("src"));
    }
    if (m == "slice" || m == "havok") {   // Lab maps 34 / 37: 'page=N' = the sub-package whose login table is on page N
        const Pak whole(ps3_source(row, idx));
        const Pak part = opts.count("page") ? Pak(slicepak::slice_pages(whole, uint32_t(std::stoul(opts["page"]))), row.at("src") + ".pak")
                                            : whole;
        if (m == "slice") {   // its level data; 'markers=a+b': spawners of these arts become markers (no PS3 file holds them)
            std::set<std::string> markers;
            if (opts.count("markers"))
                for (size_t b = 0, j;; b = j + 1) {
                    j = opts["markers"].find('+', b);
                    markers.insert(opts["markers"].substr(b, j == std::string::npos ? std::string::npos : j - b));
                    if (j == std::string::npos) break;
                }
            return ps4ingame_convert(part, g_anim, {}, false, markers);
        }
        // its background collision alone: the Havok blob in a package of its own
        const auto blobs = havok_bg_blobs(part);
        if (blobs.size() != 1) throw Stop(fmt("AssertionError: %zu Havok background blobs", blobs.size()));
        PakWriter w;
        Page &pg = w.page();
        auto it = pg.item("COLLISION_DATA_HAVOK_BG", blobs[0]);
        make_login_and_vram_page(w, w.page(), {it}, {});
        return w.build();
    }
    if (m == "ingame") {   // C++ (dctools/ps4ingame.cpp); a '<map>-multi-ingame12' row also places the level's wall-emblem spawners
        const std::string &n = row.at("name");
        std::vector<ExtraSpawner> extra;
        if (n.size() > 9 && n.compare(n.size() - 9, 9, "-ingame12") == 0)
            if (auto s = g_emblem_stage.find(n.substr(0, n.size() - 9)); s != g_emblem_stage.end())
                extra = wallemblem::spawners(Pak(ps3_entry(s->second, idx), s->second.at("src") + ".pak"), s->first);
        return ps4ingame_convert(ps3_source(row, idx), g_anim, extra);
    }
    if (m != "stage") throw Stop("method " + m + " is not supported");
    // C++ (dctools/ps4stage.cpp); every row gets paramfix + cubefix ('mb' is still accepted). No converter option sets environment values any more.
    if (!opts.empty()) throw Stop("stage option " + opts.begin()->first + " is not supported");
    stage::Options o;
    o.res = res_dir();
    o.pak_dir = pak4;
    o.texdict = texdict;
    o.plan_dir = g_tmp / "plans" / upath(row.at("overlay")) / upath(ver + opts_s);
    // paramfix + cubefix on every stage row (until recipe 1.20 only on the 40 'mb' rows): a non-exact material keeps no
    // foreign template tint / brightness / incandescence (6335 such values on the other 281 rows, e.g. fort-multi
    // crumbled-brick-plaster-low g_colorBrightness1 16 with a blue tint, sham-rockwall g_colorBrightness2 4.5); values the
    // PS3 material sets itself are never touched
    o.mapbuild = true;
    o.fixes = true;   // the fixes the old cloud / lost batches made (cloud-batches-r3 / lost-batches-r3) are converter rules now
    o.water_templates = upath(g_here + "/data/water_templates.json");
    o.default_lightmaps = default_lightmap_texels();
    o.gobo_names = [&](const std::set<uint32_t> &want) { return gobo_names(row, want, idx); };
    // data/overrides/<overlay>/<name>.json
    const fs::path ovf = upath(g_here + "/data/overrides/" + row.at("overlay") + "/" + row.at("name") + ".json");
    json::Value ov;
    if (fs::exists(ovf)) ov = read_json(ovf);
    // 'templates': {PS3 material: retail template key} the owner approved for a material (kept by the planner)
    if (const json::Value *t = ov.get("templates"))
        for (const auto &[k, v] : t->fields)   // (ASCII names)
            // only the current form, a template key string: the recovered choices removed in 588f910 held [pak, key]
            // lists, and an install updated by hand or from before installed-files.txt can still have those files; read
            // as a pin to "" they turned every template away ("no fallback material" on every map, 2026-11-22)
            if (v.kind == json::Value::String && !v.s.empty()) o.pins[k] = v.s;
    // data/program_twins.tsv: the PS3 materials without an exact twin whose PS3 programs a retail twin runs (the fallback
    // takes a template with that twin's feature set first)
    o.ptwins = program_twins(row.at("name"));
    const fs::path ps3 = ps3_source(row, idx);
    const Bytes p3 = read_file(ps3);
    Bytes lv = stage::stage_convert(ps3, o);
    // a '<map>-multi' level's wall-emblem actors are built here from the finished level when this row is the one the
    // game loads (the level itself keeps its whole walls: the actors are decals in front of them)
    if (auto s = g_emblem_stage.find(row.at("name")); s != g_emblem_stage.end() && s->second.at("overlay") == row.at("overlay")) {
        auto act = wallemblem::actors(Pak(p3, utf8(ps3)), row.at("name"), Pak(lv, row.at("name") + ".pak"), ps4main() / "actor33" / "ps4");
        std::lock_guard<std::mutex> l(g_actor_mu);
        g_actors[{row.at("overlay"), row.at("name")}] = std::move(act);
    }
    return lv;
}

std::set<std::pair<std::string, std::string>> shadowed() {
    std::set<std::pair<std::string, std::string>> s;
    const char *f = std::getenv("RECIPE_SHADOWED");
    if (!f || !*f || !fs::exists(upath(f))) return s;
    std::string t = text_file(upath(f));
    size_t a = 0;
    for (size_t k = 0; k <= t.size(); k++) {
        if (k < t.size() && t[k] != '\n') continue;
        std::string l = t.substr(a, k - a);
        a = k + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back();
        const size_t tab = l.find('\t');
        if (tab != std::string::npos) s.insert({l.substr(0, tab), l.substr(tab + 1)});
    }
    return s;
}

std::map<std::pair<std::string, std::string>, std::string> reference_shas() {
    std::map<std::pair<std::string, std::string>, std::string> out;
    const char *f = std::getenv("RECIPE_MANIFEST");
    if (!f || !*f || !fs::exists(upath(f))) return out;
    const std::string pre = "u3data/build/main/pak23/ps4/";
    // read as it is, each line's "\r" before its "\n" dropped below (text_file's CRLF -> LF one at a time from the start took
    // 6-8 s on the 2.5 MB, 15 500-line manifest, in every run of each level family)
    const Bytes raw = read_file(upath(f));
    const std::string t(raw.begin(), raw.end());
    size_t a = 0;
    for (size_t k = 0; k <= t.size(); k++) {
        if (k < t.size() && t[k] != '\n') continue;
        std::string l = t.substr(a, k - a);
        a = k + 1;
        if (k < t.size())
            while (!l.empty() && l.back() == '\r') l.pop_back();
        std::vector<std::string> x;
        size_t b = 0;
        for (size_t j; (j = l.find('\t', b)) != std::string::npos; b = j + 1) x.push_back(l.substr(b, j - b));
        x.push_back(l.substr(b));
        if (x.size() >= 4 && x[1].rfind(pre, 0) == 0 && x[1].size() > pre.size() + 4 && x[1].compare(x[1].size() - 4, 4, ".pak") == 0)
            out[{x[0], x[1].substr(pre.size(), x[1].size() - pre.size() - 4)}] = x[3];
    }
    return out;
}

}  // namespace

int levels(const std::vector<std::string> &argv) {
    std::vector<std::string> opts;
    std::string family;
    for (size_t i = 0; i < argv.size(); i++) {
        if (argv[i].rfind("--", 0) == 0) {
            opts.push_back(argv[i]);
            if (argv[i] != "--apply" && argv[i] != "--strict" && argv[i] != "--keep-work" && argv[i] != "--rehash" && i + 1 < argv.size()) opts.push_back(argv[++i]);
        } else if (family.empty()) family = argv[i];
        else throw Stop("unexpected argument " + argv[i]);
    }
    const Args a(opts, {"--apply", "--strict", "--keep-work", "--rehash"},
                 {"--project", "--job", "--ps4", "--ps3-disc", "--ps3-update", "--ps3-data2", "--ps3-dlcmaps", "--only", "--jobs", "--cache-mb"});
    if (family.empty()) throw Stop("missing family");
    if (family != "port" && family != "r2" && family != "r3") throw Stop("family " + family + " is not supported (lab and maps-batch are retired)");
    g_project = a.need("--project"); g_here = a.need("--job"); g_ps4 = a.need("--ps4");
    g_disc = a.get("--ps3-disc", ""); g_update = a.get("--ps3-update", ""); g_data2 = a.get("--ps3-data2", ""); g_dlcmaps = a.get("--ps3-dlcmaps", "");
    g_tmp = upath(g_project) / "scratch" / "pak23-levels-work";
    const fs::path work = upath(g_project) / "work";
    const char *lj = std::getenv("RECIPE_LEVELS_JOBS");
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const int jobs = a.val.count("--jobs") ? std::stoi(a.get("--jobs", "1")) : (lj && *lj ? std::atoi(lj) : int(hw));
    const bool apply = a.has("--apply"), strict = a.has("--strict");
    // --rehash (maintainers, after a converter change): every 'identical' row is built again, installed whatever its hash,
    // and its new hash written into plan.tsv; the players' update then rebuilds only the rows whose hash changed
    const bool rehash = a.has("--rehash");
    std::map<std::string, std::string> new_sha;   // overlay TAB name -> built hash

    std::vector<Row> rows;
    const std::regex only(a.get("--only", ""));
    const std::vector<Row> plan = plan_rows();
    g_plan = plan;
    for (const Row &r : plan)   // later rows are higher overlays
        if (r.at("method") == "stage" && wallemblem::emblem_level(r.at("name"))) g_emblem_stage[r.at("name")] = r;
    for (const Row &r : plan)
        if (r.at("family") == family && (!a.val.count("--only") || std::regex_search(r.at("name"), only))) rows.push_back(r);
    if (rows.empty()) {
        std::printf("no plan rows for %s\n", family.c_str());
        return 0;
    }
    const auto hidden = shadowed();
    if (!hidden.empty()) {
        std::vector<Row> keep;
        for (const Row &r : rows)
            if (!hidden.count({r.at("overlay"), "u3data/build/main/pak23/ps4/" + r.at("name") + ".pak"})) keep.push_back(r);
        if (keep.size() != rows.size())
            std::printf("%s: %zu rows skipped (hidden by a higher overlay, the game never loads them)\n", family.c_str(), rows.size() - keep.size());
        rows = keep;
        if (rows.empty()) {
            std::printf("already applied\n");
            return 0;
        }
    }
    fs::create_directories(g_tmp);
    drop_stale_ps3_caches();
    const auto t0 = std::chrono::steady_clock::now();
    const auto ref = reference_shas();
    // the source row of a 'copy' row (the row itself for any other)
    auto source_row = [&](const Row &r) -> const Row & {
        if (r.at("method") == "copy")
            for (const Row &s : g_plan)
                if (s.at("overlay") == r.at("overlay") && s.at("name") == r.at("src") && s.at("method") != "copy") return s;
        return r;
    };
    // the server's level paks (its game data, none without it) that differ from the PS3 source the plan names for them
    const std::map<std::string, serverdata::File> spaks = serverdata::paks(g_data2, "build/main/pak23");
    std::string server_note;   // printed at the end (the import shows a step's last lines)
    if (!spaks.empty()) {
        const auto idx0 = ps3_index();
        std::set<std::pair<std::string, std::string>> same;
        std::set<std::string> used;
        for (const Row &r : g_plan) {
            auto ai = r.find("archive"), si = r.find("src");
            if (r.at("method") == "copy" || ai == r.end() || si == r.end() || ai->second == "labsrc" || ai->second == "-") continue;
            const auto sp = spaks.find(si->second);
            if (sp == spaks.end()) continue;
            used.insert(si->second);
            const std::pair<std::string, std::string> key = {ai->second, si->second};
            if (g_server.count(key) || same.count(key)) continue;
            auto it = idx0.find({si->second, ai->second});
            if (it == idx0.end() && ai->second.rfind("dlc-map", 0) == 0) it = idx0.find({si->second, "goty-dlc"});
            if (it == idx0.end() && (ai->second.rfind("dlc-map", 0) == 0 || ai->second == "goty-dlc")) continue;   // left out below
            if (it != idx0.end() && Psarc(upath(it->second[5])).read(size_t(std::stoull(it->second[3]))) == sp->second.read()) {
                same.insert(key);
                continue;
            }
            g_server[key] = sp->second;
        }
        size_t mine = 0, lab = 0, other = 0, equal = 0, none = 0;
        for (const Row &r : rows)
            if (g_server.count({source_row(r).at("archive"), source_row(r).at("src")})) mine++;
        std::set<std::string> other_names;
        for (const auto &[k, f] : g_server) other_names.insert(k.second);
        std::string unused;
        for (const auto &[n, f] : spaks)   // each pak counted once: Lab, other than one of its rows' sources, same, no row
            if (lab_index().count(n)) lab++;
            else if (other_names.count(n)) other++;
            else if (used.count(n)) equal++;
            else {
                none++;
                unused += " " + n;
            }
        server_note = fmt("%s: the server's data gives %zu level paks: %zu Lab level paks (the Lab rows), %zu other than a plan row's PS3 "
                          "source (%zu rows of this family built from them), %zu the same as the game's own, %zu no plan row takes%s%s\n",
                          family.c_str(), spaks.size(), lab, other, mine, equal, none, unused.empty() ? "" : ":", unused.c_str());
    }
    auto from_server = [&](const Row &r) { return g_server.count({source_row(r).at("archive"), source_row(r).at("src")}) != 0; };
    std::vector<Row> todo;
    int done = 0;
    for (Row &r : rows) {
        const fs::path dst = work / upath(r.at("overlay")) / "u3data" / "build" / "main" / "pak23" / "ps4" / upath(r.at("name") + ".pak");
        r["dst"] = utf8(dst);
        if (from_server(r)) {   // built from the server's pak every time (the plan's hash is the player's own copy's)
            todo.push_back(r);
            continue;
        }
        const bool exists = fs::exists(dst);
        const std::string h = exists ? sha_file(dst) : "";
        if (exists && plan_sha(r, h) && !(rehash && r.at("status") == "identical")) { done++; continue; }
        auto rf = ref.find({r.at("overlay"), r.at("name")});
        if (r.at("status") == "base" && !strict && exists && rf != ref.end() && h != rf->second) {
            r["replace"] = "1";   // an earlier import's build of an older plan row: build it again so the later steps apply
            todo.push_back(r);
            continue;
        }
        if (r.at("status") != "identical" && (strict || exists)) continue;   // never replace an existing file by a non-identical build
        todo.push_back(r);
    }
    std::printf("%s: %zu rows, %d already applied, %zu to build (%d workers)\n", family.c_str(), rows.size(), done, todo.size(), std::max(1, jobs));
    if (todo.empty()) {
        std::fputs(server_note.c_str(), stdout);
        std::printf("already applied\n");
        return 0;
    }
    std::fflush(stdout);
    const auto t_scan = std::chrono::steady_clock::now();
    const char *rc = std::getenv("RECIPE_CACHE_MB");
    const size_t cache_mb = a.val.count("--cache-mb") ? size_t(std::stoul(a.get("--cache-mb", "0")))
                                                      : (rc && *rc ? size_t(std::stoul(rc)) : size_t(3072));
    set_read_cache_mb(cache_mb);
    if (cache_mb) std::printf("read cache: %zu MB\n", cache_mb);
    const auto idx = ps3_index();
    // the levels of a DLC map pack the import did not find (dlc-map<n>; goty-dlc without a Game of the Year disc) are
    // left out: the import goes on without them and the game keeps their maps off
    size_t no_dlc = 0;
    std::string left_out;   // scratch/dlc-left-out-<family>.txt: the level names (world-levels reads them)
    todo.erase(std::remove_if(todo.begin(), todo.end(),
                              [&](const Row &row) {
                                  const Row &r = source_row(row);
                                  auto ai = r.find("archive"), si = r.find("src");
                                  if (ai == r.end() || si == r.end()) return false;
                                  const std::string &arch = ai->second, &src = si->second;
                                  if (arch == "labsrc") {   // the Lab packs (DATA2 / the community server's data) not found
                                      if (lab_index().count(src)) return false;
                                      std::printf("skipped %s/%s: its Lab map pack was not found\n", row.at("overlay").c_str(),
                                                  row.at("name").c_str());
                                      left_out += row.at("name") + "\n";
                                      no_dlc++;
                                      return true;
                                  }
                                  const bool map = arch.rfind("dlc-map", 0) == 0;
                                  if (!map && arch != "goty-dlc") return false;
                                  if (idx.count({src, arch}) || (map && idx.count({src, "goty-dlc"}))) return false;
                                  std::printf("skipped %s/%s: its DLC map pack (%s) was not found\n", row.at("overlay").c_str(),
                                              row.at("name").c_str(), arch.c_str());
                                  left_out += row.at("name") + "\n";
                                  no_dlc++;
                                  return true;
                              }),
               todo.end());
    {
        const fs::path lf = upath(g_project) / "scratch" / ("dlc-left-out-" + family + ".txt");
        std::error_code ec;
        if (no_dlc) {
            fs::create_directories(lf.parent_path(), ec);
            write_text(lf, left_out);
            std::printf("%s: %zu level(s) of DLC map packs not found left out\n", family.c_str(), no_dlc);
        } else
            fs::remove(lf, ec);
    }
    for (const Row &row : todo) {   // PS3 sources first (one reader at a time); with the RAM cache the prefetch pass extracts them
        const std::string &m = row.at("method");
        if ((m == "stage" || m == "lights" || m == "ingame" || m == "vischeat" || m == "hud" || m == "sky") && (!cache_mb || m == "sky"))
            ps3_source(row, idx);
        // the Lab slices and the copies: their sources here, so no two workers write one scratch file
        if (m == "slice" || m == "havok") ps3_source(row, idx);
        if (m == "copy" && &source_row(row) != &row && source_row(row).at("archive") != "-") ps3_source(source_row(row), idx);
    }
    const auto t_extract = std::chrono::steady_clock::now();
    for (const Row &r : todo)
        if (source_row(r).at("method") == "stage" || r.at("method") == "sky") { res_dir(); break; }
    for (const Row &r : todo)
        if (r.at("method") == "ingame" || r.at("method") == "slice" || source_row(r).at("method") == "ingame") {
            g_anim = anim_actor_names(ps4main() / "actor33" / "ps4", upath(g_here + "/data/conv_anim_actors.json"));
            break;
        }
    const auto t_survey = std::chrono::steady_clock::now();
    std::printf("prepared in %.0f s (scan %.0f, extract %.0f, survey %.0f)\n",
                std::chrono::duration<double>(t_survey - t0).count(), std::chrono::duration<double>(t_scan - t0).count(),
                std::chrono::duration<double>(t_extract - t_scan).count(), std::chrono::duration<double>(t_survey - t_extract).count());
    // The longest builds first: the stage rows (about 6 s each, up to 25 s; every other kind well under 1 s), the larger PS3
    // source first. Built in plan order, a batch's last long row kept the other workers waiting for the batch after next
    // (r3, 248 rows on 8 workers: busy 50% of 195 s; this order: about 105 s). Every row is built on its own, so the
    // order changes nothing in the files.
    std::vector<uint64_t> src_bytes(todo.size());
    {
        auto bytes_of = [&](const Row &r) -> uint64_t {
            auto ai = r.find("archive"), si = r.find("src");
            if (ai == r.end() || si == r.end()) return 0;
            auto it = idx.find({si->second, ai->second});
            if (it == idx.end() && ai->second.rfind("dlc-map", 0) == 0) it = idx.find({si->second, "goty-dlc"});
            return it == idx.end() ? 0 : std::stoull(it->second[4]);
        };
        std::vector<size_t> ord(todo.size());
        for (size_t i = 0; i < todo.size(); i++) ord[i] = i, src_bytes[i] = bytes_of(todo[i]);
        std::stable_sort(ord.begin(), ord.end(), [&](size_t x, size_t y) {
            const bool sx = todo[x].at("method") == "stage", sy = todo[y].at("method") == "stage";
            return sx != sy ? sx : src_bytes[x] > src_bytes[y];
        });
        std::vector<Row> sorted;
        std::vector<uint64_t> sb;
        for (size_t i : ord) sorted.push_back(std::move(todo[i])), sb.push_back(src_bytes[i]);
        todo = std::move(sorted);
        src_bytes = std::move(sb);
    }
    std::vector<std::string> error(todo.size());
    int bad = 0, no_file = 0;   // no_file: rows not made that have no earlier file either
    json::Value report;
    report.kind = json::Value::Array;
    const fs::path pak4 = ps4main() / "pak23" / "ps4";
    // Batches of up to jobs + 4 rows whose PS3 sources together stay within a quarter of the read cache (two batches are
    // in memory at a time, their sources pinned): the large sources, now first, go a few at a time
    const size_t batch = std::max<size_t>(8, size_t(std::max(1, jobs)) + 4);
    const uint64_t batch_bytes = cache_mb ? (uint64_t(cache_mb) << 20) / 4 : UINT64_MAX;
    std::vector<size_t> bstart = {0}, bof(todo.size());   // the first row of each batch (and the end); each row's batch
    {
        uint64_t bytes = 0;
        for (size_t i = 0; i < todo.size(); i++) {
            const size_t rows_in = i - bstart.back();
            if (rows_in && (rows_in >= batch || bytes + src_bytes[i] > batch_bytes)) bstart.push_back(i), bytes = 0;
            bytes += src_bytes[i];
            bof[i] = bstart.size() - 1;
        }
    }
    const size_t nbatches = todo.empty() ? 0 : bstart.size();
    bstart.push_back(todo.size());
    auto prefetch_rows = [&](size_t b) -> uint64_t {
        const uint64_t gen = read_cache_new_generation();
        const size_t s = bstart[b], e = bstart[b + 1];
        for (size_t i = s; i < e; i++) {
            const Row &r = todo[i];
            const std::string &m = r.at("method");
            if (m == "stage" || m == "lights" || m == "ingame" || m == "vischeat" || m == "hud") {   // straight from the psarc, no scratch file
                const fs::path p = ps3_path(r);
                // pinned in this batch's generation: the cache never drops it while the batch converts (there is no
                // scratch copy to fall back to); provided again even when an earlier batch has it, since that one's
                // generation is discarded before this batch runs. A pak too big for the cache goes to the scratch file.
                try {
                    Bytes d = ps3_entry(r, idx);
                    if (d.size() > (uint64_t(cache_mb) << 20)) {
                        if (!fs::exists(p)) {
                            fs::create_directories(p.parent_path());
                            write_file_replace(p, d);
                        }
                    } else {
                        provide_read_cache(p, std::move(d), true);
                    }
                } catch (...) {   // a missing source fails its row in ps3_source, with the reason
                }
            } else if (m == "sky") {
                prefetch_read(ps3_path(r));
            }
            if (m == "windoff") prefetch_read(pak4 / upath(r.at("src") + ".pak"));
            else if (m == "hud") prefetch_read(pak4 / "hud.pak");
            else if (m == "stage" || m == "sky") prefetch_read(pak4 / upath(r.at("name") + ".pak"));
        }
        return gen;
    };
    if (cache_mb) {
        prefetch_read(g_tmp / "res" / "ps4mats.jsonl.gz");   // generation 0, kept for the whole step
        prefetch_read(g_tmp / "res" / "ps4tex.tsv");
        prefetch_rows(0);
    }
    // where the time goes (one line at the end): the workers' busy time, the time until the last row was built, the
    // waits for the next batch's reads, the writes
    double busy = 0, batch_secs = 0, pf_wait = 0, write_secs = 0;
    auto secs_since = [](std::chrono::steady_clock::time_point a) {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count();
    };
    // One pool of workers for all batches: a worker takes the next row as soon as its batch's reads are in the cache,
    // so the last long rows of a batch no longer hold the others up. Batch b is written (row order) once all its rows
    // are built; then its cache generation goes. The reads run ahead on a thread of their own: batch c is read as soon
    // as batch c - 3 is written, so three batches (each within a quarter of the read cache) are in memory at most.
    // (Batch b + 2 used to be read only after batch b was written: while b's last long row was still building, the
    // workers ran out of rows. r3 on 12 workers: busy 62-66%.)
    std::vector<Bytes> out(todo.size());
    std::vector<std::string> hashes(todo.size());
    std::vector<size_t> left(nbatches);   // rows of a batch not built yet
    std::vector<uint64_t> gen(nbatches);  // a batch's read cache generation
    for (size_t b = 0; b < nbatches; b++) left[b] = bstart[b + 1] - bstart[b];
    std::mutex m;
    std::condition_variable cv;
    size_t ready = cache_mb ? bstart[std::min<size_t>(1, nbatches)] : todo.size();   // rows [0, ready) may be built
    size_t next = 0;
    size_t written = 0, read_upto = cache_mb ? std::min<size_t>(1, nbatches) : nbatches;   // batches written; [0, read_upto) read
    std::thread reader;
    if (cache_mb && nbatches > 1)
        reader = std::thread([&] {
            for (size_t c = 1; c < nbatches; c++) {
                {
                    std::unique_lock<std::mutex> l(m);
                    cv.wait(l, [&] { return c < written + 3; });
                }
                const uint64_t g = prefetch_rows(c);
                std::lock_guard<std::mutex> l(m);
                gen[c] = g;
                ready = bstart[c + 1];
                read_upto = c + 1;
                cv.notify_all();
            }
        });
    const auto tb = std::chrono::steady_clock::now();
    std::vector<std::thread> pool;
    for (int w = 0; w < std::max(1, jobs); w++)
        pool.emplace_back([&] {
            std::unique_lock<std::mutex> l(m);
            for (;;) {
                cv.wait(l, [&] { return next < ready || next >= todo.size(); });
                if (next >= todo.size()) break;
                const size_t i = next++;
                l.unlock();
                const auto tr = std::chrono::steady_clock::now();
                try {
                    out[i] = build(todo[i], idx);
                    hashes[i] = sha256_hex(out[i]);
                } catch (const std::exception &e) {
                    error[i] = e.what();
                }
                const double t = secs_since(tr);
                l.lock();
                busy += t;
                if (--left[bof[i]] == 0) cv.notify_all();
            }
        });
    for (size_t b = 0; b < nbatches; b++) {
        const size_t start = bstart[b], end = bstart[b + 1];
        {
            std::unique_lock<std::mutex> l(m);
            cv.wait(l, [&] { return left[b] == 0; });
        }
        if (b + 1 == nbatches) batch_secs = secs_since(tb);
        const auto tw = std::chrono::steady_clock::now();
        {   // the next batch's reads done: its generation is known (the ones after it may still be reading)
            std::unique_lock<std::mutex> l(m);
            cv.wait(l, [&] { return read_upto >= std::min(b + 2, nbatches); });
        }
        pf_wait += secs_since(tw);
        const auto tx = std::chrono::steady_clock::now();
        for (size_t i = start; i < end; i++) {   // writes only, in row order
            const Row &r = todo[i];
            const Bytes &data = out[i];
            json::Value e = json::Value::object();
            e.set("overlay", json::Value::text(r.at("overlay")));
            e.set("name", json::Value::text(r.at("name")));
            if (!error[i].empty() || data.empty()) {
                std::printf("FAIL %s/%s: %s\n", r.at("overlay").c_str(), r.at("name").c_str(), error[i].substr(0, 600).c_str());
                bad++;
                if (!fs::exists(upath(r.at("dst")))) no_file++;
                e.set("result", json::Value::text("fail"));
                e.set("error", json::Value::text(error[i].substr(0, 2000)));
                report.items.push_back(e);
                continue;
            }
            const std::string &h = hashes[i];
            if (rehash && r.at("status") == "identical" && !from_server(r)) {
                if (h != r.at("sha256"))
                    std::printf("rehash %s/%s %s -> %s\n", r.at("overlay").c_str(), r.at("name").c_str(), r.at("sha256").substr(0, 12).c_str(), h.substr(0, 12).c_str());
                new_sha[r.at("overlay") + "\t" + r.at("name")] = h;
            }
            const bool same = plan_sha(r, h) || (rehash && r.at("status") == "identical"), server = from_server(r);
            if (!same && r.at("status") == "identical" && !server && !plan_open(r)) {
                std::printf("MISMATCH %s/%s: built %s, plan %s (not installed)\n", r.at("overlay").c_str(), r.at("name").c_str(), h.substr(0, 12).c_str(), r.at("sha256").substr(0, 12).c_str());
                bad++;
                if (!fs::exists(upath(r.at("dst")))) no_file++;
                e.set("result", json::Value::text("mismatch"));
                e.set("sha256", json::Value::text(h));
                report.items.push_back(e);
                continue;
            }
            const std::string tag = server ? "from the server's data (sha " + h.substr(0, 12) + ")"
                                    : same ? "identical"
                                           : "equivalent (sha " + h.substr(0, 12) + ", reference " + r.at("sha256").substr(0, 12) + ")";
            e.set("result", json::Value::text(server ? "server" : same ? "identical" : "equivalent"));
            e.set("sha256", json::Value::text(h));
            report.items.push_back(e);
            if (apply) {
                const fs::path dst = upath(r.at("dst"));
                fs::create_directories(dst.parent_path());
                write_file_replace(dst, data);
                std::printf("installed %s/%s: %s\n", r.at("overlay").c_str(), r.at("name").c_str(), tag.c_str());
                const std::vector<std::pair<std::string, Bytes>> *acts = nullptr;   // its wall-emblem actors
                {
                    std::lock_guard<std::mutex> l(g_actor_mu);   // the workers add the next batch's
                    if (auto ac = g_actors.find({r.at("overlay"), r.at("name")}); ac != g_actors.end()) acts = &ac->second;
                }
                if (acts) {
                    const fs::path ad = work / "overlay-r3" / "u3data" / "build" / "main" / "actor33" / "ps4";
                    fs::create_directories(ad);
                    int n = 0;
                    for (const auto &[art, pak] : *acts) {
                        const fs::path f = ad / upath(art + ".pak");
                        if (!fs::exists(f) || read_file(f) != pak) write_file_replace(f, pak), n++;
                    }
                    std::printf("  %zu wall-emblem actors (%d written)\n", acts->size(), n);
                }
            } else {
                std::printf("ok %s/%s: %s (dry run)\n", r.at("overlay").c_str(), r.at("name").c_str(), tag.c_str());
            }
        }
        for (size_t i = start; i < end; i++) Bytes().swap(out[i]);
        if (cache_mb) {
            if (b + 1 < nbatches) read_cache_discard_before(gen[b + 1]);
            else {
                if (reader.joinable()) reader.join();
                clear_read_cache();
            }
        }
        {
            std::lock_guard<std::mutex> l(m);
            written = b + 1;
            cv.notify_all();
        }
        write_secs += secs_since(tx);
    }
    if (reader.joinable()) reader.join();
    for (auto &t : pool) t.join();
    if (nbatches)
        std::printf("%s: %zu batches: workers busy %.0f%% of %.0f s, reads waited for %.0f s, writes %.0f s\n", family.c_str(), nbatches,
                    batch_secs > 0 ? 100.0 * busy / (batch_secs * std::max(1, jobs)) : 0.0, batch_secs, pf_wait, write_secs);
    write_text(g_tmp / ("report-" + family + ".json"), json_dump_indent1(report));
    if (rehash && !new_sha.empty()) {   // column 9 (sha256) of the rebuilt rows; the rest of the file as it was
        const fs::path pf = upath(g_here + "/plan.tsv");
        const std::string t = text_file(pf);
        std::string o;
        size_t n = 0;
        for (size_t a0 = 0; a0 < t.size();) {
            size_t e = t.find('\n', a0);
            if (e == std::string::npos) e = t.size();
            std::string l = t.substr(a0, e - a0);
            const bool cr = !l.empty() && l.back() == '\r';
            if (cr) l.pop_back();
            if (!l.empty() && l[0] != '#') {
                std::vector<std::string> f;
                for (size_t b = 0;;) {
                    const size_t c = l.find('\t', b);
                    f.push_back(l.substr(b, c == std::string::npos ? std::string::npos : c - b));
                    if (c == std::string::npos) break;
                    b = c + 1;
                }
                if (f.size() > 9)
                    if (auto it = new_sha.find(f[1] + "\t" + f[2]); it != new_sha.end() && f[8] != it->second) {
                        f[8] = it->second;
                        l.clear();
                        for (size_t i = 0; i < f.size(); i++) l += (i ? "\t" : "") + f[i];
                        n++;
                    }
            }
            o += l + (cr ? "\r" : "") + (e < t.size() ? "\n" : "");
            a0 = e + 1;
        }
        write_text(pf, o);
        std::printf("rehash: %zu row(s) of %s updated\n", n, utf8(pf).c_str());
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::fputs(server_note.c_str(), stdout);
    std::printf("%s: %zu built, %d failed/mismatched, %.0f s\n", family.c_str(), todo.size() - size_t(bad), bad, secs);
    if (!a.has("--keep-work")) {
        std::error_code ec;
        fs::remove_all(g_tmp / "out", ec);
        // the PS3 level paks unpacked for this family (plain files; about 100 MB): a later run unpacks what it builds
        // again from the PS3 archives, so they are not left in the import folder (the retail survey res/ stays)
        fs::remove_all(g_tmp / "ps3", ec);
    }
    // older imports kept a copy of every level pak a rebuild replaced (several GB): only an older converter's output,
    // which any run rebuilds from the player's own PS3 / PS4 files, so nothing reads it
    if (apply)
        if (const uint64_t freed = drop_backup_folder(work / "backup-pak23-levels"))
            std::printf("removed the old level pak backups (%.0f MB)\n", double(freed) / (1 << 20));
    return bad ? (no_file ? 1 : EXIT_FILES_KEPT) : 0;
}

}  // namespace u3
