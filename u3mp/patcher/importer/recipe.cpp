// importer/recipe.cpp: the overlay recipe (the former recipe/rebuild_overlays.py and recipe/recipe_lib.py): the four
// game-data overlays (overlay-r3, overlay-r2, overlay-port, overlay-mp) made from the player's own game copies, step by
// step in the order the fixes were applied.
//
// Layout (u3mp/patcher):
//   recipe/steps/NNN-<id>.json   one step per fix / family; recipe/steps/ORDER.txt is the order
//   recipe/lists/*.tsv           copy lists (destination, source archive, entry, size, sha256)
//   recipe/manifest.tsv          reference hashes of the four overlays
//   tools/fixes/<job>/           a script step's job folder, rendered into <out>/scratch/<job> ({{PLACEHOLDERS}} filled)
// Output (<out>): work/overlay-*/u3data/... (the overlays), work/backup-* (the steps' backups), scratch/<job>,
// _recipe/state.json (which steps ran, with the hashes of the files they wrote), _recipe/log.txt.
//
// A step is done when what it uses is unchanged (its fingerprint, step_fp: the step file, the data files of its job
// folders, the code ids of the u3fix steps it runs, its inputs) and its recorded files are as the recipe left them; a
// step whose files are all at the reference hashes needs nothing. Records of the previous fingerprint
// (legacy_fingerprint, also the Python recipe's) are carried over when it covered all the code the step runs.
#include "recipe.hpp"

#include "log_history.h"   // launcher-qt/native/log_history.h
#include "ps3titles.h"   // launcher-qt/native/ps3titles.h: the PS3 releases' installs in dev_hdd0/game
#include "known_builds.h"   // launcher-qt/native/known_builds.h: the game builds by their executables' byte counts
#include "psarc.hpp"   // dctools
#include "serverdata.hpp"   // dctools: the server data the PS3 game reads once online
#include "u3fix.hpp"   // dctools: the PS4 manifest resolver

#ifdef _WIN32
#include <windows.h>
#else
#include "port.h"   // launcher-qt/native/port.h: program names
#endif
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <atomic>
#include <exception>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace u3imp {

namespace {

const std::vector<std::string> OVERLAYS = {"overlay-r3", "overlay-r2", "overlay-port", "overlay-mp"};

bool present(const fs::path &p) {
    std::error_code ec;
    return fs::exists(p, ec);
}
bool is_dir(const fs::path &p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}
bool is_file(const fs::path &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}
std::string win(std::string s) {
    for (char &c : s)
        if (c == '/') c = '\\';
    return s;
}
// os.path.abspath on Windows
fs::path absp(const fs::path &p) {
    std::error_code ec;
    fs::path a = fs::absolute(p, ec);
    return P(win(S(a.lexically_normal())));
}
std::string rstrip_seps(std::string s) {
    while (!s.empty() && (s.back() == '\\' || s.back() == '/')) s.pop_back();
    return s;
}
size_t count_sep(const std::string &s) { return size_t(std::count(s.begin(), s.end(), '\\')); }
std::string text_crlf_to_lf(std::string t) {   // universal newlines on read
    std::string o;
    o.reserve(t.size());
    for (size_t i = 0; i < t.size(); i++) {
        if (t[i] == '\r') {
            o += '\n';
            if (i + 1 < t.size() && t[i + 1] == '\n') i++;
        } else
            o += t[i];
    }
    return o;
}
std::string pad8(const std::string &s) { return s.size() >= 8 ? s : s + std::string(8 - s.size(), ' '); }
std::string first_line(const std::string &s) { return s.substr(0, s.find('\n')); }
std::string vstr(const Value &v) {   // str() of a PARAM.SFO value
    return v.kind == Value::Int ? std::to_string(v.i) : v.kind == Value::String ? v.s : "";
}

// fnmatch.fnmatch on Windows: case-insensitive, '/' and '\' the same, '*' matches across separators
bool fnmatch(const std::string &name, const std::string &pat) {
    auto norm = [](std::string s) {
        for (char &c : s) c = c == '/' ? '\\' : char(std::tolower((unsigned char)c));
        return s;
    };
    const std::string n = norm(name), p = norm(pat);
    std::function<bool(size_t, size_t)> m = [&](size_t i, size_t j) -> bool {
        while (j < p.size()) {
            const char c = p[j];
            if (c == '*') {
                while (j < p.size() && p[j] == '*') j++;
                if (j == p.size()) return true;
                for (size_t k = i; k <= n.size(); k++)
                    if (m(k, j)) return true;
                return false;
            }
            if (i >= n.size()) return false;
            if (c == '?') {
                i++;
                j++;
                continue;
            }
            if (c == '[') {
                size_t e = p.find(']', j + 1);
                if (e != std::string::npos) {
                    bool neg = p[j + 1] == '!', ok = false;
                    for (size_t k = j + 1 + (neg ? 1 : 0); k < e; k++) {
                        if (k + 2 < e && p[k + 1] == '-') {
                            ok = ok || (n[i] >= p[k] && n[i] <= p[k + 2]);
                            k += 2;
                        } else
                            ok = ok || n[i] == p[k];
                    }
                    if (ok == neg) return false;
                    i++;
                    j = e + 1;
                    continue;
                }
            }
            if (n[i] != c) return false;
            i++;
            j++;
        }
        return i == n.size();
    };
    return m(0, 0);
}
bool has_magic(const std::string &s) { return s.find_first_of("*?[") != std::string::npos; }

// glob.glob(os.path.join(base, pat), recursive=True): '*' segments, '**' = any depth (files and folders), hidden
// names (leading '.') not matched by wildcards; results in directory order
std::vector<fs::path> glob(const fs::path &base, const std::string &pat) {
    const std::vector<std::string> segs = split(pat, '/');
    std::vector<fs::path> out;
    std::function<void(const fs::path &, size_t)> go = [&](const fs::path &dir, size_t k) {
        if (k == segs.size()) {
            out.push_back(dir);
            return;
        }
        const std::string &sg = segs[k];
        std::error_code ec;
        if (sg == "**") {
            // the folder itself, then every entry below it, depth first
            std::function<void(const fs::path &)> rl = [&](const fs::path &d) {
                std::error_code e2;
                for (const auto &e : fs::directory_iterator(d, e2)) {
                    const std::string nm = S(e.path().filename());
                    if (!nm.empty() && nm[0] == '.') continue;
                    if (k + 1 == segs.size()) out.push_back(e.path());
                    else go(e.path(), k + 1);
                    std::error_code e3;
                    if (e.is_directory(e3) && !e.is_symlink(e3)) rl(e.path());
                }
            };
            if (k + 1 == segs.size()) out.push_back(dir / "");
            else go(dir, k + 1);
            rl(dir);
            return;
        }
        if (!has_magic(sg)) {
            const fs::path nx = dir / P(sg);
            if (k + 1 == segs.size() ? present(nx) : is_dir(nx)) go(nx, k + 1);
            return;
        }
        for (const auto &e : fs::directory_iterator(dir, ec)) {
            const std::string nm = S(e.path().filename());
            if (!nm.empty() && nm[0] == '.' && sg[0] != '.') continue;
            if (!fnmatch(nm, sg)) continue;
            std::error_code e2;
            if (k + 1 < segs.size() && !e.is_directory(e2)) continue;
            go(e.path(), k + 1);
        }
    };
    go(base, 0);
    return out;
}

std::string rel_of(const fs::path &p, const fs::path &out) {   // os.path.relpath(p, out).replace('\\', '/')
    std::string s = S(p.lexically_relative(out).lexically_normal());
    for (char &c : s)
        if (c == '\\') c = '/';
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

// ------------------------------------------------------------------------------------------------ read recording
std::mutex g_reads_m;
std::vector<std::string> g_read_roots;   // normcase'd, no trailing separator
std::set<std::string> g_read_parents, g_read_seen;
fs::path g_read_log;

}  // namespace

void record_reads(const std::vector<fs::path> &roots, const fs::path &log_path) {
    std::lock_guard<std::mutex> l(g_reads_m);
    g_read_roots.clear();
    g_read_parents.clear();
    for (const fs::path &r : roots) {
        if (!is_dir(r)) continue;
        const std::string a = lower(rstrip_seps(S(absp(r))));
        g_read_roots.push_back(a);
        g_read_parents.insert(S(P(a).parent_path()));
    }
    g_read_log = log_path;
}
void note_read(const fs::path &p) {
    std::lock_guard<std::mutex> l(g_reads_m);
    if (g_read_roots.empty() || g_read_log.empty()) return;
    const std::string a = S(absp(p)), q = lower(a);
    if (g_read_seen.count(q)) return;
    bool under = false;
    for (const std::string &r : g_read_roots) under = under || starts(q, r + "\\");
    if (!under && !g_read_parents.count(S(P(q).parent_path()))) return;
    g_read_seen.insert(q);
    std::ofstream f(g_read_log, std::ios::binary | std::ios::app);
    f << a << "\r\n";
}

// ------------------------------------------------------------------------------------------------ folders
fs::path patcher_dir() {
    // u3import.exe lives in u3mp/bin (package) or next to its sources; the patcher folder holds recipe/
    const fs::path here = exe_dir();
    for (const fs::path &c : {here.parent_path() / "patcher", here.parent_path(), here, here.parent_path().parent_path() / "u3mp" / "patcher"})
        if (is_file(c / "recipe" / "VERSION")) return c;
    if (const char *e = std::getenv("U3MP_PATCHER")) return P(e);
    throw u3::Stop("the multiplayer recipe (u3mp/patcher/recipe) was not found next to " + S(here));
}
fs::path recipe_dir() { return patcher_dir() / "recipe"; }
fs::path tools_dir() { return patcher_dir() / "tools"; }
std::string recipe_version() {
    const fs::path v = recipe_dir() / "VERSION";
    return is_file(v) ? strip(read_text(v)) : "0";
}

// ------------------------------------------------------------------------------------------------ PARAM.SFO
std::map<std::string, Value> parse_sfo(const fs::path &path) {
    note_read(path);
    const Bytes d = read_bytes(path);
    auto u16 = [&](size_t o) { if (o + 2 > d.size()) throw u3::Stop("unpack requires a buffer"); return uint32_t(d[o] | d[o + 1] << 8); };
    auto u32 = [&](size_t o) { if (o + 4 > d.size()) throw u3::Stop("unpack requires a buffer"); return uint32_t(d[o] | d[o + 1] << 8 | d[o + 2] << 16 | uint32_t(d[o + 3]) << 24); };
    if (d.size() < 20 || std::memcmp(d.data(), "\0PSF", 4) != 0) throw u3::Stop("not a PARAM.SFO: " + S(path));
    const uint32_t kto = u32(8), dto = u32(12), n = u32(16);
    std::map<std::string, Value> out;
    for (uint32_t i = 0; i < n; i++) {
        const size_t e = 20 + 16 * size_t(i);
        const uint32_t ko = u16(e), fm = u16(e + 2), ln = u32(e + 4), dof = u32(e + 12);
        size_t k = kto + ko, z = k;
        while (z < d.size() && d[z]) z++;
        if (z >= d.size()) throw u3::Stop("substring not found");
        const std::string key(d.begin() + std::ptrdiff_t(k), d.begin() + std::ptrdiff_t(z));
        const size_t a = std::min<size_t>(size_t(dto) + dof, d.size()), b = std::min<size_t>(a + ln, d.size());
        std::string v(d.begin() + std::ptrdiff_t(a), d.begin() + std::ptrdiff_t(b));
        if (fm == 0x0404) {
            if (v.size() < 4) throw u3::Stop("unpack requires a buffer of 4 bytes");
            out[key] = Value::integer((long long)(uint8_t(v[0]) | uint8_t(v[1]) << 8 | uint8_t(v[2]) << 16 | uint32_t(uint8_t(v[3])) << 24));
        } else {
            while (!v.empty() && v.back() == '\0') v.pop_back();
            out[key] = Value::text(v);
        }
    }
    return out;
}

std::optional<fs::path> find_sfo(const fs::path &folder) {
    for (const fs::path &c : {folder / "PARAM.SFO", folder / "param.sfo", folder / "sce_sys" / "param.sfo", folder.parent_path() / "PARAM.SFO",
                              folder.parent_path() / "param.sfo"})
        if (is_file(c)) return c;
    return std::nullopt;
}

// ------------------------------------------------------------------------------------------------ inputs
namespace {
struct Kind {
    const char *name, *desc;
    std::vector<const char *> markers;
};
const std::vector<Kind> KINDS = {
    {"disc", "U3 PS3 disc / full game data (PS3_GAME/USRDIR)", {"build/main/pak23.psarc", "build/main/actor33.psarc"}},
    {"update", "U3 PS3 title update 1.19 install (USRDIR with dlc-patch13.psarc + dlc-patch18.psarc)", {"dlc-patch18.psarc", "dlc-patch13.psarc"}},
    {"data2", "U3 PS3 game-data install written by the game/server (...DATA2/USRDIR: net18.bin, build/main/*-7.psarc)", {"net18.bin", "build/main/actor-parts-7.psarc"}},
    {"dlcmaps", "U3 PS3 DLC map packs install (USRDIR with dlc-map1..4.psarc)", {"dlc-map1.psarc", "dlc-map2.psarc", "dlc-map3.psarc", "dlc-map4.psarc"}},
};
// the archives of a disc / update folder that every import reads: one of the markers names a folder, all of these make
// it whole (a copy without actor33.psarc was taken, and every character that only the disc has was left out)
std::vector<std::string> folder_problems(const std::string &kind, const fs::path &d) {
    static const std::map<std::string, std::vector<const char *>> ARCHIVES = {
        {"disc", {"build/main/actor33.psarc", "build/main/animstream4.psarc", "build/main/bin.psarc", "build/main/pak23.psarc"}},
        {"update", {"dlc-patch13.psarc", "dlc-patch18.psarc"}},
    };
    std::vector<std::string> out;
    const auto it = ARCHIVES.find(kind);
    if (it == ARCHIVES.end()) return out;
    for (const char *r : it->second) {
        const fs::path f = d / P(r);
        if (!present(f)) {
            out.push_back(S(f) + " is missing");
            continue;
        }
        try {
            if (!u3::Psarc(f).whole()) out.push_back(S(f) + " is cut off");
        } catch (const std::exception &) {
            out.push_back(S(f) + " can't be read");
        }
    }
    return out;
}
bool has_any(const fs::path &d, const std::vector<const char *> &rels) {
    for (const char *r : rels)
        if (present(d / P(r))) return true;
    return false;
}
std::string sfo_title_lower(const std::map<std::string, Value> &info) {
    auto it = info.find("TITLE");
    std::string t = lower(it == info.end() ? "" : vstr(it->second));
    for (size_t k; (k = t.find("\xe2\x80\x99")) != std::string::npos;) t.replace(k, 3, "'");
    return t;
}
std::string sget(const std::map<std::string, Value> &m, const char *k) {
    auto it = m.find(k);
    return it == m.end() ? "" : vstr(it->second);
}
}  // namespace

std::vector<fs::path> scan_dirs(const std::vector<fs::path> &roots, int max_depth) {
    std::vector<fs::path> out;
    static const std::set<std::string> SKIP = {"movie1", "gallery1", "cinema23", "cinema5", "users", "http-cache"};
    for (const fs::path &r0 : roots) {
        const fs::path r = absp(r0);
        if (!is_dir(r)) continue;
        const size_t base = count_sep(rstrip_seps(S(r)));
        std::function<void(const fs::path &)> walk = [&](const fs::path &dp) {
            out.push_back(dp);
            std::vector<fs::path> dirs;
            std::error_code ec;
            for (const auto &e : fs::directory_iterator(dp, ec)) {
                std::error_code e2;
                if (e.is_directory(e2)) dirs.push_back(dp / e.path().filename());
            }
            if (count_sep(S(dp)) - base >= size_t(max_depth)) return;
            std::sort(dirs.begin(), dirs.end());   // NTFS lists names sorted, Linux in no order: the same first match on both
            for (const fs::path &d : dirs) {
                if (SKIP.count(lower(S(d.filename())))) continue;
                std::error_code e3;
                if (fs::is_symlink(d, e3)) continue;
                walk(d);
            }
        };
        walk(r);
    }
    return out;
}

bool g_ps3_elf_119 = false;
void note_ps3_elf(const std::string &path) {
    g_ps3_elf_119 = !path.empty() && known_builds::bytes_of(P(path)) == known_builds::U3_PS3_119_ELF;
}

void Inputs::set_ps4(const fs::path &folder0, const fs::path &update0) {
    const fs::path folder = absp(folder0);
    std::vector<std::string> missing;
    for (const char *n : {"eboot.bin", "sce_sys/param.sfo", "u3data/build/main/pak23_ps4.txt", "u3data/build/main/core.psarc", "u3data/build/main/dc1/ps4",
                          "u3data/build/main/pak23/ps4", "u3data/build/main/actor33/ps4", "u3data/build/main/sound1/streams", "u2data/build/main/sound1/streams"})
        if (!u3::ps4_exists(S(folder / P(n)))) missing.push_back(n);
    if (!missing.empty()) {
        std::string l;
        for (const auto &m : missing) l += (l.empty() ? "" : ", ") + m;
        problems.push_back("PS4 folder " + S(folder) + " is missing: " + l);
        return;
    }
    ps4 = folder;
    if (!update0.empty()) ps4_update = absp(update0);
    try {
        ps4_sfo = parse_sfo(u3::upath(S(folder / "sce_sys" / "param.sfo")));
    } catch (const std::exception &e) {
        problems.push_back(std::string("PS4 param.sfo unreadable: ") + e.what());
    }
    const std::string tid = sget(ps4_sfo, "TITLE_ID");
    bool ok = tid.size() == 9 && starts(tid, "CUSA");
    for (size_t k = 4; ok && k < 9; k++) ok = std::isdigit((unsigned char)tid[k]) != 0;
    if (!ok) problems.push_back("PS4 param.sfo title id '" + tid + "' does not look like a PS4 title (CUSAnnnnn)");
    if (lower(sget(ps4_sfo, "TITLE")).find("uncharted") == std::string::npos)
        notes.push_back("PS4 title is '" + sget(ps4_sfo, "TITLE") + "' (expected an Uncharted collection); continuing");
}

void Inputs::add_ps3_u3(const std::vector<fs::path> &folders, bool scan) {
    std::vector<fs::path> cands;
    if (scan) cands = scan_dirs(folders);
    else
        for (const fs::path &f : folders) cands.push_back(absp(f));
    static const std::vector<const char *> U3_WORDS = {"uncharted 3", "drake's deception", "drakes deception"};
    std::vector<fs::path> dlc_seen;   // every Uncharted 3 folder with a dlc-map<n>.psarc, scan order
    for (const fs::path &d : cands) {
        if (lower(S(d.filename())) != "usrdir" && !has_any(d, {"build/main", "dlc-patch18.psarc", "net18.bin"})) continue;
        for (const Kind &k : KINDS) {
            if (!has_any(d, k.markers)) continue;
            const bool dlc = std::string(k.name) == "dlcmaps";
            // the first folder of a kind, unless it is an incomplete copy and this one is whole
            if (const auto had = ps3.find(k.name); had != ps3.end() && !dlc && (folder_problems(k.name, had->second).empty() || !folder_problems(k.name, d).empty()))
                continue;
            const std::optional<fs::path> sfo = find_sfo(d);
            std::map<std::string, Value> info;
            if (sfo) {
                try {
                    info = parse_sfo(*sfo);
                } catch (const std::exception &) {
                    info.clear();
                }
            }
            const std::string title = sfo_title_lower(info);
            bool u3 = title.empty();
            for (const char *w : U3_WORDS) u3 = u3 || title.find(w) != std::string::npos;
            // a title in another language: a listed Uncharted 3 release (ps3titles.h), or any release when the import's
            // decrypted EBOOT is 1.19 by its exact size (known_builds.h; note_ps3_elf)
            if (!u3) {
                const std::string id = ps3titles::key(sget(info, "TITLE_ID"));
                for (const std::string &k : ps3titles::u3_ids()) u3 = u3 || id == k;
                u3 = u3 || g_ps3_elf_119;
            }
            if (!u3) {
                notes.push_back(S(d) + ": PARAM.SFO title '" + sget(info, "TITLE") + "' is not Uncharted 3, folder skipped");
                continue;
            }
            if (dlc) {
                dlc_seen.push_back(d);
                sfo_of[S(d)] = {{"TITLE_ID", sget(info, "TITLE_ID")}, {"TITLE", sget(info, "TITLE")}, {"APP_VER", sget(info, "APP_VER")}, {"sfo", sfo ? S(*sfo) : ""}};
                continue;
            }
            if (ps3.count(k.name)) notes.push_back(S(ps3[k.name]) + ": an incomplete copy, not used");
            ps3[k.name] = d;
            ps3_sfo[k.name] = {{"TITLE_ID", sget(info, "TITLE_ID")}, {"TITLE", sget(info, "TITLE")}, {"APP_VER", sget(info, "APP_VER")}, {"sfo", sfo ? S(*sfo) : ""}};
        }
    }
    choose_dlc(folders, dlc_seen);
    for (const char *k : {"disc", "update"})
        if (!ps3.count(k))
            for (const Kind &x : KINDS)
                if (std::string(x.name) == k) problems.push_back(std::string("no PS3 Uncharted 3 ") + k + " found (" + x.desc + ")");
    if (!ps3.count("data2")) notes.push_back("no PS3 Uncharted 3 data2 found; the steps that need it will be skipped");
}

std::vector<std::string> Inputs::archive_problems() const {
    std::vector<std::string> out;
    for (const char *k : {"disc", "update"})
        if (const auto it = ps3.find(k); it != ps3.end())
            for (const std::string &p : folder_problems(k, it->second)) out.push_back(p);
    return out;
}

// The DLC map packs (dlc-map1..4.psarc with their language archives beside them, or a Game of the Year disc's
// goty-dlc.psarc with all four). The game folder first: the disc (goty-dlc.psarc), then the install of the disc's own
// title in RPCS3's dev_hdd0/game; then every Uncharted 3 release's install there (ps3titles::u3_ids order: DLC bought
// for another region's release works the same); then the other folders the scan found. Each pack comes from the first
// folder that has it, so none is imported twice. Packs found nowhere are left out: the import goes on without them.
void Inputs::choose_dlc(const std::vector<fs::path> &roots, const std::vector<fs::path> &seen) {
    dlc_dirs.clear();
    dlc_packs = 0;
    dlc_goty = false;
    std::vector<fs::path> order;
    auto add = [&](const fs::path &d) {
        if (!is_dir(d)) return;
        const fs::path a = absp(d);
        if (std::find(order.begin(), order.end(), a) == order.end()) order.push_back(a);
    };
    auto disc = ps3.find("disc");
    if (disc != ps3.end() && present(disc->second / "goty-dlc.psarc")) {
        dlc_goty = true;
        dlc_packs = 0xf;
        dlc_dirs = {disc->second};
        ps3["dlcmaps"] = disc->second;
        ps3_sfo["dlcmaps"] = ps3_sfo["disc"];
        notes.push_back("DLC map packs: all four from the Game of the Year disc (goty-dlc.psarc)");
        return;
    }
    const std::string disc_id = disc == ps3.end() ? std::string() : ps3titles::key(ps3_sfo["disc"]["TITLE_ID"]);
    std::vector<std::string> ids;
    if (!disc_id.empty()) ids.push_back(disc_id);
    for (const std::string &id : ps3titles::u3_ids())
        if (id != disc_id) ids.push_back(id);
    for (const auto &[id, folder] : ps3titles::find(roots, ids)) add(folder / "USRDIR");
    for (const fs::path &d : seen) add(d);
    std::string from;
    for (int n = 1; n <= 4; n++) {
        const std::string name = "dlc-map" + std::to_string(n) + ".psarc";
        for (const fs::path &d : order) {
            if (!present(d / name)) continue;
            dlc_packs |= 1u << (n - 1);
            if (std::find(dlc_dirs.begin(), dlc_dirs.end(), d) == dlc_dirs.end()) dlc_dirs.push_back(d);
            from += (from.empty() ? "" : ", ") + fmt("pack %d from %s", n, S(d).c_str());
            break;
        }
    }
    if (dlc_dirs.empty()) {
        notes.push_back("DLC map packs: none found (no dlc-map1..4.psarc in the game folder or in any Uncharted 3 release's install in "
                        "RPCS3's dev_hdd0/game); the import goes on without them, and their maps stay off");
        return;
    }
    ps3["dlcmaps"] = dlc_dirs.front();
    auto sf = sfo_of.find(S(dlc_dirs.front()));
    if (sf != sfo_of.end()) ps3_sfo["dlcmaps"] = sf->second;
    else if (std::optional<fs::path> sfo = find_sfo(dlc_dirs.front())) {
        std::map<std::string, Value> info;
        try {
            info = parse_sfo(*sfo);
        } catch (const std::exception &) {
        }
        ps3_sfo["dlcmaps"] = {{"TITLE_ID", sget(info, "TITLE_ID")}, {"TITLE", sget(info, "TITLE")}, {"APP_VER", sget(info, "APP_VER")}, {"sfo", S(*sfo)}};
    } else
        ps3_sfo["dlcmaps"] = {{"TITLE_ID", ""}, {"TITLE", ""}, {"APP_VER", ""}, {"sfo", ""}};
    notes.push_back("DLC map packs: " + from);
    std::string missing;
    for (int n = 1; n <= 4; n++)
        if (!(dlc_packs >> (n - 1) & 1)) missing += (missing.empty() ? "" : ", ") + std::to_string(n);
    if (!missing.empty()) notes.push_back("DLC map pack(s) " + missing + " not found: the import goes on without them, and their maps stay off");
}

// PS3_DLCMAPS: the DLC folders, '|' between them (one folder: the folder as before); the steps take each pack from the
// first folder that has it (u3::dir_list)
std::string Inputs::dlc_value() const {
    std::string v;
    for (const fs::path &d : dlc_dirs) v += (v.empty() ? "" : "|") + fwd(d);
    return v;
}

void Inputs::set_ps3_u2(const std::vector<fs::path> &folders, bool scan) {
    std::vector<fs::path> cands;
    if (scan) cands = scan_dirs(folders);
    else
        for (const fs::path &f : folders) cands.push_back(absp(f));
    for (const fs::path &d : cands) {
        if (!has_any(d, {"build/main/pak22.psarc", "build/main/actor27.psarc", "build/main/dc1.psarc"})) continue;
        const std::optional<fs::path> sfo = find_sfo(d);
        std::map<std::string, Value> info;
        if (sfo) {
            try {
                info = parse_sfo(*sfo);
            } catch (const std::exception &) {
                info.clear();
            }
        }
        const std::string title = lower(sget(info, "TITLE"));
        if (!title.empty() && title.find("uncharted 2") == std::string::npos && title.find("among thieves") == std::string::npos) continue;
        u2 = d;
        u2_sfo = {{"TITLE_ID", sget(info, "TITLE_ID")}, {"TITLE", sget(info, "TITLE")}, {"APP_VER", sget(info, "APP_VER")}, {"sfo", sfo ? S(*sfo) : ""}};
        return;
    }
    problems.push_back("no PS3 Uncharted 2 game data found (a PS3_GAME/USRDIR or RPCS3 USRDIR with build/main/pak22.psarc or actor27.psarc)");
}

std::vector<std::string> Inputs::speech_langs() const {
    std::vector<std::string> out;
    auto it = ps3.find("disc");
    if (it == ps3.end()) return out;
    const fs::path sd = it->second / "build" / "main" / "sound1" / "streams" / "speech";
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(sd, ec)) {
        const std::string f = S(e.path().filename());
        if (ends(f, "-mp.psarc")) out.push_back(f.substr(0, f.size() - 9));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> Inputs::ps4_speech_langs() const {
    std::vector<std::string> out;
    if (!ps4) return out;
    for (const auto &e : u3::ps4_dir(S(*ps4 / "u3data" / "build" / "main" / "sound1" / "streams" / "speech"))) {
        const std::string f = S(e.path().filename());
        if (ends(f, "_ps4.psarc")) out.push_back(f.substr(0, f.size() - 10));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::pair<std::string, std::string>> Inputs::placeholders(const fs::path &out0) const {
    const fs::path out = absp(out0);
    auto k = [&](const char *n) { auto it = ps3.find(n); return it == ps3.end() ? std::string() : fwd(it->second); };
    return {{"PROJECT", fwd(out)},
            {"WORK", fwd(out / "work")},
            {"SCRATCH", fwd(out / "scratch")},
            {"PS4", ps4 ? fwd(*ps4) : ""},
            {"PS3_DISC", k("disc")},
            {"PS3_UPDATE", k("update")},
            {"PS3_DATA2", k("data2")},
            {"PS3_DLCMAPS", dlc_value()},
            {"PS3_U2", u2 ? fwd(*u2) : ""},
            {"DCCONV", fwd(tools_dir() / "dcconv")},
            {"RECOVERED", fwd(out / "scratch")}};
}

std::string Inputs::describe() const {
    std::string o = "Inputs:";
    if (ps4) o += "\n  PS4  " + S(*ps4) + "  [" + (ps4_sfo.count("TITLE_ID") ? sget(ps4_sfo, "TITLE_ID") : "CUSA?????") + " " + sget(ps4_sfo, "TITLE") + "]";
    for (const Kind &k : KINDS) {
        auto it = ps3.find(k.name);
        if (it == ps3.end()) continue;
        o += "\n  PS3 U3 " + pad8(k.name) + " " + S(it->second);
        // a folder the import added itself (the data2 stand-in that holds only net18.bin) has no PARAM.SFO
        const auto sf = ps3_sfo.find(k.name);
        if (sf == ps3_sfo.end()) continue;
        const auto &s = sf->second;
        o += "  [" + s.at("TITLE_ID") + " " + first_line(s.at("TITLE")) + " " + s.at("APP_VER") + "]";
    }
    if (u2) o += "\n  PS3 U2 " + pad8("") + " " + S(*u2) + "  [" + u2_sfo.at("TITLE_ID") + " " + first_line(u2_sfo.at("TITLE")) + " " + u2_sfo.at("APP_VER") + "]";
    for (const auto &n : notes) o += "\n  note: " + n;
    for (const auto &p : problems) o += "\n  PROBLEM: " + p;
    return o;
}

// ------------------------------------------------------------------------------------------------ input checks
std::vector<std::string> full_import_problems(Inputs &inp) {
    // (the DLC map packs are not needed: without them, or with only some of them, the import leaves their maps out)
    std::vector<std::string> out;
    auto it = inp.ps3.find("data2");
    if (it == inp.ps3.end()) {
        out.push_back("the Uncharted 3 game data folder (dev_hdd0/game/BCES01670DATA2) was not found. Enter the community server DNS in \"Set up "
                      "multiplayer\" and import again: the import then downloads it, as the game does when it goes online. Or start Uncharted 3 in "
                      "RPCS3 with update 1.19 and go online once, so the game writes it, then add dev_hdd0/game.");
        return out;
    }
    // net18.bin is all a server's game data needs: whatever else it lists and does not have (actor-parts-7.psarc, the
    // Lab packs, map packs) is left out, as the import does without server data (DATA2_OPTIONAL)
    const fs::path d2 = it->second;
    std::vector<std::string> missing;
    for (const char *r : {"net18.bin"})
        if (!present(d2 / P(r))) missing.push_back(r);
    if (!missing.empty()) {
        std::string l;
        for (const auto &m : missing) l += (l.empty() ? "" : ", ") + m;
        out.push_back("the game data folder " + S(d2) + " is incomplete (missing " + l +
                      "): it is written by Uncharted 3 when it goes online in RPCS3 (net tables and map updates). Enter the community server DNS in "
                      "\"Set up multiplayer\" and import again, so the import downloads it; or go online in Uncharted 3 multiplayer once in RPCS3 "
                      "with update 1.19, then import again.");
    }
    return out;   // every version of the server's net18.bin is taken: no step depends on its layout
}

// ------------------------------------------------------------------------------------------------ steps
namespace {

struct Row {
    std::map<std::string, std::string> f;
    const std::string &at(const char *k) const {
        static const std::string empty;
        auto it = f.find(k);
        return it == f.end() ? empty : it->second;
    }
};
std::vector<Row> read_tsv(const fs::path &path) {
    std::vector<Row> rows;
    const std::string t = text_crlf_to_lf(read_text(path));
    const std::vector<std::string> lines = split(t, '\n');
    if (lines.empty()) return rows;
    const std::vector<std::string> head = split(lines[0], '\t');
    for (size_t i = 1; i < lines.size(); i++) {
        if (strip(lines[i]).empty()) continue;
        const std::vector<std::string> c = split(lines[i], '\t');
        Row r;
        for (size_t k = 0; k < head.size() && k < c.size(); k++) r.f[head[k]] = c[k];
        rows.push_back(std::move(r));
    }
    return rows;
}

std::string val_s(const Value &s, const char *k, const std::string &def = "") {
    const Value *v = s.get(k);
    return v && v->kind == Value::String ? v->s : def;
}
bool val_b(const Value &s, const char *k, bool def) {
    const Value *v = s.get(k);
    return v ? v->truthy() : def;
}
std::vector<std::string> val_list(const Value &s, const char *k) {
    std::vector<std::string> out;
    if (const Value *v = s.get(k))
        for (const Value &x : v->items) out.push_back(x.s);
    return out;
}

std::vector<Value> load_steps(const std::function<void(const std::string &)> &print) {
    const fs::path steps = recipe_dir() / "steps";
    std::vector<std::string> order;
    for (const std::string &line : split(text_crlf_to_lf(read_text(steps / "ORDER.txt")), '\n')) {
        const std::string l = strip(line.substr(0, line.find('#')));
        if (!l.empty()) order.push_back(l);
    }
    std::map<std::string, Value> files;
    std::vector<std::string> ids;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(steps, ec)) {
        const std::string f = S(e.path().filename());
        if (!ends(f, ".json")) continue;
        Value s = load_json(e.path());
        s.set("_file", str(f));
        const std::string id = val_s(s, "id");
        if (!files.count(id)) ids.push_back(id);
        files[id] = s;
    }
    std::vector<std::string> missing, unlisted;
    for (const auto &i : order)
        if (!files.count(i)) missing.push_back(i);
    if (!missing.empty()) {
        std::string l;
        for (const auto &m : missing) l += (l.empty() ? "" : ", ") + ("'" + m + "'");
        throw u3::Stop("steps/ORDER.txt names steps without a json file: [" + l + "]");
    }
    for (const auto &i : ids)
        if (std::find(order.begin(), order.end(), i) == order.end()) unlisted.push_back(i);
    if (!unlisted.empty()) {
        std::string l;
        for (const auto &m : unlisted) l += (l.empty() ? "" : ", ") + ("'" + m + "'");
        print("warning: step files not in ORDER.txt (ignored): [" + l + "]");
    }
    std::vector<Value> out;
    for (const auto &i : order) out.push_back(files[i]);
    return out;
}

// step records: <out>/_recipe/state.json
struct State {
    fs::path path;
    Value d;
    explicit State(const fs::path &out) : path(out / "_recipe" / "state.json") {
        if (present(path)) d = load_json(path);
        else d = obj({{"recipe_version", str(recipe_version())}, {"steps", Value::object()}});
        if (!d.get("steps")) d.set("steps", Value::object());
    }
    void save() {
        fs::create_directories(path.parent_path());
        write_text(P(S(path) + ".tmp"), dump_indent1(d));
        fs::rename(P(S(path) + ".tmp"), path);
    }
    Value *done(const std::string &id) { return d.get("steps")->get(id); }
    // fp = the step's fingerprint, parts = what it is made of (FP_VERSION; recipe.cpp before it recorded only "fp",
    // made like legacy_fingerprint)
    // jobs = the step's job folders under <out>/scratch, so they can be deleted once no step uses them
    void mark(const std::string &id, const Value &outputs, const std::string &status, const std::string &note = "", const std::string &fp = "",
              const Value &parts = Value(), const std::vector<std::string> &jobs = {}) {
        Value r = obj({{"status", str(status)},
                       {"when", str(now_text())},
                       {"recipe_version", str(recipe_version())},
                       {"outputs", outputs},
                       {"note", str(note)},
                       {"fp", str(fp)}});
        if (parts.is_object()) {
            r.set("fpv", num(FP_VERSION));
            r.set("parts", parts);
        }
        if (!jobs.empty()) r.set("jobs", strings_of(jobs));
        d.get("steps")->set(id, r);
        save();
    }
    static Value strings_of(const std::vector<std::string> &v) {
        Value a;
        a.kind = Value::Array;
        for (const auto &x : v) a.items.push_back(str(x));
        return a;
    }
    static constexpr long long FP_VERSION = 3;   // 3: a step's DATA2 term covers only the files it reads (DATA2_READS)
};

// a step's job folders (rendered into <out>/scratch/<job>)
std::vector<std::string> step_jobs(const Value &s) {
    std::vector<std::string> j;
    if (!val_s(s, "job").empty()) j.push_back(val_s(s, "job"));
    for (const auto &w : val_list(s, "with_jobs")) j.push_back(w);
    return j;
}

// ------------------------------------------------------------------------------------------------ leftovers
// <out>/<rel> for a path the recipe recorded (state.json "outputs", "jobs") when it lies inside the recipe's own work\ or
// scratch\ folder; anything else is never deleted
std::optional<fs::path> own_path(const fs::path &out, const std::string &rel) {
    const std::vector<std::string> segs = split(rel, '/');
    if (segs.size() < 2 || (segs[0] != "work" && segs[0] != "scratch")) return std::nullopt;
    for (const std::string &s : segs)
        if (s.empty() || s == "." || s == ".." || s.find_first_of("\\:") != std::string::npos) return std::nullopt;
    return out / P(win(rel));
}

// deletes a recorded file and the folders it leaves empty (up to work\ or scratch\); true when it was there
bool remove_own_file(const fs::path &out, const std::string &rel) {
    const auto p = own_path(out, rel);
    if (!p || !is_file(*p)) return false;
    std::error_code ec;
    if (!fs::remove(*p, ec)) return false;
    const std::string top = S(out / P(split(rel, '/')[0]));
    for (fs::path d = p->parent_path(); S(d).size() > top.size() && is_dir(d) && fs::is_empty(d, ec); d = d.parent_path())
        if (!fs::remove(d, ec)) break;
    return true;
}

// the C++ sources built into u3fix.exe (their code counts through the code ids) and notes for people: not step data
bool code_or_notes(const std::string &f) {
    for (const char *x : {".cpp", ".hpp", ".h", ".c", ".md"})
        if (ends(lower(f), x)) return true;
    return false;
}

// sha256 of a tool folder's files (relative path + content; text files with \n line ends); data_only: without
// code_or_notes files (the files a step reads, not the code it runs)
std::map<std::string, std::string> g_tree_fp;
std::string tree_fp(const fs::path &folder, bool data_only = false) {
    const std::string key = S(folder) + (data_only ? "|data" : "");
    if (auto it = g_tree_fp.find(key); it != g_tree_fp.end()) return it->second;
    Sha256 h;
    std::function<void(const fs::path &)> walk = [&](const fs::path &dp) {
        std::vector<std::string> dirs, files;
        std::error_code ec;
        for (const auto &e : fs::directory_iterator(dp, ec)) {
            const std::string n = S(e.path().filename());
            std::error_code e2;
            if (e.is_directory(e2)) {
                if (n != "__pycache__") dirs.push_back(n);
            } else
                files.push_back(n);
        }
        std::sort(dirs.begin(), dirs.end());
        std::sort(files.begin(), files.end());
        for (const std::string &f : files) {
            if (ends(f, ".pyc") || ends(f, ".orig") || (data_only && code_or_notes(f))) continue;
            const fs::path p = dp / P(f);
            std::string b = read_text(p);
            for (const char *x : {".py", ".sh", ".txt", ".json", ".tsv", ".md", ".cmd", ".c"})
                if (ends(f, x)) {
                    std::string o;
                    o.reserve(b.size());
                    for (size_t i = 0; i < b.size(); i++)
                        if (!(b[i] == '\r' && i + 1 < b.size() && b[i + 1] == '\n')) o += b[i];
                    b.swap(o);
                    break;
                }
            const std::string rel = rel_of(p, folder);
            h.update(rel.data(), rel.size());
            h.update("", 1);
            const Bytes dg = sha256_raw(b.data(), b.size());
            h.update(dg.data(), dg.size());
        }
        for (const std::string &d : dirs) walk(dp / P(d));
    };
    if (is_dir(folder)) walk(folder);
    return g_tree_fp[key] = h.hex();
}

std::string lf_sha_raw(const fs::path &p) {
    const std::string b = read_text(p);
    std::string o;
    o.reserve(b.size());
    for (size_t i = 0; i < b.size(); i++)
        if (!(b[i] == '\r' && i + 1 < b.size() && b[i + 1] == '\n')) o += b[i];
    const Bytes d = sha256_raw(o.data(), o.size());
    return std::string(d.begin(), d.end());
}

// "fingerprint_inputs": ["data2/net18.bin", ...]: input files whose content the step's result depends on (kind/path of
// the PS3 input folders); their sha256 joins the fingerprint, so the step runs again when the player's input changes
// (netgame-order-119 and booster-table follow the server's net18.bin: a newer one gives another net game order).
std::string declared_inputs(const Value &s, const Inputs &inp) {
    std::string out;
    for (const auto &x : val_list(s, "fingerprint_inputs")) {
        const size_t k = x.find('/');
        if (k == std::string::npos) continue;
        const auto it = inp.ps3.find(x.substr(0, k));
        const fs::path p = it == inp.ps3.end() ? fs::path() : it->second / P(x.substr(k + 1));
        out += x + "=" + (!p.empty() && present(p) ? sha256_file(p) : std::string("-"));
    }
    return out;
}

// The fingerprint recipe.cpp recorded before FP_VERSION 2 (and the Python recipe): the whole step file and every file
// of its job folders, u3fix.exe's sources included. Only used to carry such a record over (rebuild_overlays).
std::string legacy_fingerprint(const Value &s, const Inputs *inp) {
    Value c = Value::object();
    for (const auto &[k, v] : s.fields)
        if (k.empty() || k[0] != '_') c.set(k, v);
    const std::string j = dumps(c, true);
    Sha256 h;
    h.update(j.data(), j.size());
    if (val_s(s, "kind") == "script") {
        std::vector<std::string> jobs = {val_s(s, "job")};
        for (const auto &w : val_list(s, "with_jobs")) jobs.push_back(w);
        for (const auto &jb : jobs) {
            const std::string t = tree_fp(tools_dir() / "fixes" / P(jb));
            h.update(t.data(), t.size());
        }
    } else if (!val_s(s, "list").empty()) {
        const fs::path p = recipe_dir() / "lists" / P(val_s(s, "list"));
        if (present(p)) {
            const std::string d = lf_sha_raw(p);
            h.update(d.data(), d.size());
        }
    }
    if (inp) {
        const std::string d = declared_inputs(s, *inp);
        h.update(d.data(), d.size());
    }
    return h.hex();
}

// u3fix.exe's code ids: tools/code_ids.cpp writes them into the program when the package is built (the table
// "U3FIX-CODE-IDS 1\n<step> <id> <folder>,...\n...END\n"): per u3fix step, a hash of exactly the compiled code it runs
// and the source folders that code is built from
struct CodeIds {
    std::string exe;   // sha256 of u3fix.exe ("" when it is not next to u3import.exe)
    std::map<std::string, std::pair<std::string, std::vector<std::string>>> ids;   // step -> (id, folders)
};
const CodeIds &u3fix_code_ids() {
    static std::optional<CodeIds> c;
    if (c) return *c;
    c.emplace();
#ifdef _WIN32
    const fs::path p = exe_dir() / "u3fix.exe";
#else
    const fs::path p = exe_dir() / port::program_name("u3fix.exe");
#endif
    if (!is_file(p)) return *c;
    const std::string b = read_text(p);
    c->exe = sha256_hex(b);
    const std::string mark = "U3FIX-CODE-IDS 1\n";
    const size_t at = b.find(mark), end = at == std::string::npos ? at : b.find("END\n", at);
    if (end == std::string::npos) return *c;   // a u3fix.exe built without them: its whole file counts
    for (const std::string &l : split(b.substr(at + mark.size(), end - at - mark.size()), '\n')) {
        const std::vector<std::string> f = split(l, ' ');
        if (f.size() == 3) c->ids[f[0]] = {f[1], split(f[2], ',')};
    }
    return *c;
}

// the u3fix steps a recipe step runs (["u3fix.exe", "<step>", ...] commands)
std::vector<std::string> u3fix_steps(const Value &s) {
    std::vector<std::string> out;
    if (const Value *cs = s.get("commands"))
        for (const Value &c : cs->items)
            if (c.items.size() > 1 && c.items[0].s == "u3fix.exe") out.push_back(c.items[1].s);
    return out;
}

// What a step's result depends on, each part hashed on its own so the log can say what changed:
//   def     the step file without the words for people (title, notes ...)
//   data    the files of its job folders that are not code (plan.tsv, jobs.tsv, data/ ...), tools/dcconv when a
//           command names {{DCCONV}}; a copy step: its list and the speech languages
//   code    for each u3fix.exe command, that u3fix step's code id (only the code it runs; u3fix.exe's own hash when it
//           carries no ids)
//   inputs  "fingerprint_inputs", the PS3 game data (DATA2) when the step reads it, and the paks a higher overlay hides
// A step reruns when one of them changed. Whatever else a step reads is a PS3 / PS4 game file, fixed for a given
// copy of the game (checked by sha256 where it matters).
struct FpEnv {
    std::string data2;      // data2_digest(), "" without DATA2
    fs::path data2_dir;     // the DATA2 USRDIR ("" without DATA2), for data2_part()
    std::string shadowed;   // sha256 of _recipe/shadowed.tsv and recipe/manifest.tsv
    std::string langs;      // the speech languages a copy step copies
};

// What a step reads from the server's game data (DATA2), relative to its USRDIR: only these files join the step's
// fingerprint (FP_VERSION 3), so the same data in another folder, or another server's data that differs only in files a
// step does not read, reruns nothing; the server sets (servers.cpp) depend on it. A step listed here gets the term
// whatever its "needs" say (ps3-values reads net18.bin without needing it); a step that needs ps3_data2 and is not
// listed keeps the digest of the whole folder (FP_VERSION 2). The 'labsrc' rows of plan.tsv (recipe 1.35.0) are the Lab
// level paks, from the packs dctools/slicepak.cpp indexes (lab_paks: every pack net18.bin lists, actor-parts-7.psarc
// holds most of them). netgame-order-119 follows the Lab packs: a Lab level the level step leaves out keeps its map off.
// registry-final takes the Lab level blocks of overlay-r3's registry from lab-trench-v1-7.psarc (its only DATA2 pieces,
// pak23-registry/recipes): with that pack present or not, or another one, its registry differs.
// The level and actor steps (recipe 1.36.0) read every pack the server's net18.bin lists (dctools/serverdata.cpp: the
// map packs' level paks the PS3 game reads before its own once online, the Lab packs) and the actor paks of its actor
// list: a row whose PS3 source the server gives with other bytes is built from the server's (levels.cpp,
// build_actors.cpp). A server's data holds only what it lists.
const std::vector<std::string> NET18_READS = {"net18.bin"};
const std::vector<std::string> LAB_SOURCES = {"build/main/actor-parts-7.psarc", "build/main/lab-multi-01-7.psarc",
                                              "build/main/lab-trench-v1-7.psarc"};
const std::vector<std::string> SERVER_PACKS = {"build/*.psarc"};
const std::map<std::string, std::vector<std::string>> DATA2_READS = {
    {"copy-ps3-vtex1", {"build/main/lab-trench-v1-7.psarc"}},   // the two Lab map pictures it holds
    {"convert-levels-port", SERVER_PACKS},
    {"convert-levels-r2", SERVER_PACKS},
    {"convert-levels-r3", SERVER_PACKS},
    // the 'am' rows' first source, the Lab art groups and the server's other actor paks (actor33/build_actors.cpp)
    {"convert-actors-r3", {SERVER_PACKS[0], "build/main/actor33/*.pak"}},
    {"convert-dc1", NET18_READS},
    // dc-recipes writes the server's changed values into net.bin (dcconv/server_values.hpp), and the steps after it edit
    // that net.bin in place for one server file: a new server file makes dc-recipes write net.bin again, and those steps
    // start from it
    {"dc-recipes", NET18_READS},
    {"lab-registration", NET18_READS},
    {"elim-pic", NET18_READS},
    {"maps-batch-dc", NET18_READS},
    {"eula-pages", {"http-cache/*"}},
    {"registry-final", {"build/main/lab-trench-v1-7.psarc"}},
    {"netgame-order-119", {NET18_READS[0], LAB_SOURCES[0], LAB_SOURCES[1], LAB_SOURCES[2]}},
    {"booster-table", NET18_READS},
    {"ps3-values", NET18_READS},
    // the server's networking text banks, which PS3 reads instead of its own once online (text1-merge --server)
    {"convert-text1", {"build/main/text1/*.networking"}},
};
// Steps that need ps3_data2 but run without it, from the player's own copies: the level and actor conversions leave the
// Lab rows out (as a DLC map pack the import did not find) and take the 'am' parts from the PS3 update; convert-dc1
// takes net.bin from the PS3 1.19 update (dctools/psarc.cpp Ps3Index); dc-recipes writes no server values; convert-text1
// merges the PS4 and PS3 text alone. With the
// server's game data (the server phase in the game) they run again with it, as their DATA2 term changes.
const std::set<std::string> DATA2_OPTIONAL = {"convert-levels-r3", "convert-actors-r3", "convert-dc1", "dc-recipes", "convert-text1"};
// Steps that read only files the server gives (no copy of the player's has them): with the import's stand-in for DATA2
// (net18.bin alone, u3import base_data2) they are skipped and run in the game when the player plays online.
// eula-pages: the Online User Agreement pages of the server's http-cache.
const std::set<std::string> DATA2_SERVER_ONLY = {"eula-pages"};
// sha256 over the DATA2 files matching the patterns: "relative path<TAB>sha256\n" per file, sorted; "" for none
std::string data2_part(const fs::path &usrdir, const std::vector<std::string> &pats) {
    if (usrdir.empty() || pats.empty()) return "";
    std::vector<std::pair<std::string, fs::path>> files;
    std::error_code ec;
    for (auto e = fs::recursive_directory_iterator(usrdir, ec); !ec && e != fs::recursive_directory_iterator(); e.increment(ec)) {
        std::error_code e2;
        if (!e->is_regular_file(e2)) continue;
        const std::string rel = rel_of(e->path(), usrdir);
        // http-cache/toc1: the EULA pages' index with the time each was stored (the pages themselves count)
        if (rel == "http-cache/toc1") continue;
        for (const auto &p : pats)
            if (fnmatch(rel, p)) {
                files.push_back({rel, e->path()});
                break;
            }
    }
    std::sort(files.begin(), files.end());
    Sha256 h;
    for (const auto &[rel, p] : files) {
        const std::string l = rel + "\t" + sha256_cached(p) + "\n";
        h.update(l.data(), l.size());
    }
    return h.hex();
}
struct Fp {
    std::string def, data, code, inputs;
    // the DLC map packs the import found, for the steps that use them ("" for the others). Recorded next to the parts
    // but not in all(): a record made before it was recorded is not a change (no step reruns for it); a record with
    // other packs is (a pack the player added to RPCS3 since, or one that is gone)
    std::string dlc;
    std::string all() const { return sha256_hex(def + "|" + data + "|" + code + "|" + inputs); }
    Value value() const {
        Value v = obj({{"def", str(def)}, {"data", str(data)}, {"code", str(code)}, {"inputs", str(inputs)}});
        if (!dlc.empty()) v.set("dlc", str(dlc));
        return v;
    }
};

// A step that reads the DLC map packs: "uses_dlc": true in its step file (a word for the runner, not part of its
// definition), or a copy step whose list has rows from goty-dlc / dlc-map archives.
bool step_uses_dlc(const Value &s) {
    if (const Value *u = s.get("uses_dlc"); u && u->truthy()) return true;
    const std::string list = val_s(s, "list");
    if (list.empty()) return false;
    static std::map<std::string, bool> lists;
    auto it = lists.find(list);
    if (it == lists.end()) {
        const fs::path p = recipe_dir() / "lists" / P(list);
        const std::string t = present(p) ? read_text(p) : "";
        it = lists.emplace(list, t.find("goty-dlc") != std::string::npos || t.find("dlc-map") != std::string::npos).first;
    }
    return it->second;
}
// legacy_data2: the inputs as FP_VERSION 2 made them (the whole DATA2 folder for every step that needs it), to carry
// such a record over when nothing it covered changed
Fp step_fp(const Value &s, const Inputs *inp, const FpEnv &env, bool legacy_data2 = false) {
    static const std::set<std::string> words = {"title", "notes", "status", "applied", "family", "recipe_version_added", "recipe_version_changed",
                                                "uses_dlc"};
    Fp f;
    Value c = Value::object();
    for (const auto &[k, v] : s.fields)
        if (!k.empty() && k[0] != '_' && !words.count(k)) c.set(k, v);
    f.def = sha256_hex(dumps(c, true));
    std::string data, code, inputs;
    if (val_s(s, "kind") == "script") {
        std::vector<std::string> jobs = {val_s(s, "job")};
        for (const auto &w : val_list(s, "with_jobs")) jobs.push_back(w);
        for (const auto &jb : jobs) data += jb + "=" + tree_fp(tools_dir() / "fixes" / P(jb), true) + ";";
        if (const Value *cs = s.get("commands"); cs && dumps(*cs).find("{{DCCONV}}") != std::string::npos)
            data += "dcconv=" + tree_fp(tools_dir() / "dcconv") + ";";
        const CodeIds &ids = u3fix_code_ids();
        for (const std::string &st : u3fix_steps(s)) {
            const auto it = ids.ids.find(st);
            code += st + "=" + (it != ids.ids.end() ? it->second.first : "exe:" + ids.exe) + ";";
        }
        inputs += "shadowed=" + env.shadowed + ";";
    } else if (!val_s(s, "list").empty()) {
        const fs::path p = recipe_dir() / "lists" / P(val_s(s, "list"));
        if (present(p)) data += "list=" + sha256_hex(lf_sha_raw(p)) + ";";
        data += "langs=" + env.langs + ";";
    }
    if (inp) {
        inputs += declared_inputs(s, *inp);
        const auto needs = val_list(s, "needs");
        const bool needs_data2 = std::find(needs.begin(), needs.end(), "ps3_data2") != needs.end();
        const auto reads = DATA2_READS.find(val_s(s, "id"));
        if (legacy_data2 || reads == DATA2_READS.end()) {
            if (needs_data2) inputs += "data2=" + env.data2 + ";";
        } else
            inputs += "data2-reads=" + data2_part(env.data2_dir, reads->second) + ";";
        if (step_uses_dlc(s)) f.dlc = fmt("packs %02x%s", inp->dlc_packs, inp->dlc_goty ? " goty" : "");
    }
    f.data = sha256_hex(data);
    f.code = sha256_hex(code);
    f.inputs = sha256_hex(inputs);
    return f;
}

// sha256 over the PS3 game data folder (DATA2: the server's data, downloaded again when it changes): every file's
// relative path and sha256; newest = the latest modification time of its files (local time text, as "when")
std::string data2_digest(const Inputs &inp, std::string *newest) {
    const auto it = inp.ps3.find("data2");
    if (it == inp.ps3.end()) return "";
    std::vector<std::pair<std::string, fs::path>> files;
    std::error_code ec;
    for (auto e = fs::recursive_directory_iterator(it->second, ec); !ec && e != fs::recursive_directory_iterator(); e.increment(ec)) {
        std::error_code e2;
        if (e->is_regular_file(e2)) files.push_back({rel_of(e->path(), it->second), e->path()});
    }
    std::sort(files.begin(), files.end());
    Sha256 h;
    std::time_t latest = 0;
    for (const auto &[rel, p] : files) {
        const std::string l = rel + "\t" + sha256_cached(p) + "\n";
        h.update(l.data(), l.size());
#ifdef _WIN32
        struct _stat64 st{};
        if (_wstat64(p.c_str(), &st) == 0) latest = std::max(latest, std::time_t(st.st_mtime));
#else
        struct stat st{};
        if (::stat(p.c_str(), &st) == 0) latest = std::max(latest, std::time_t(st.st_mtime));
#endif
    }
    if (newest) {
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &latest);
#else
        localtime_r(&latest, &tm);
#endif
        char b[32];
        std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &tm);
        *newest = b;
    }
    return h.hex();
}

// a step's recorded files as the recipe left them: the hash the last step writing each file recorded (later steps
// edit files earlier ones made, so an earlier step's own hash is out of date by design); the first differing file
std::optional<std::string> changed_output(const fs::path &out, const Value &rec, const std::map<std::string, Value> &final_hash,
                                          const std::set<std::string> &dirty) {
    if (const Value *o = rec.get("outputs"))
        for (const auto &[rel, own] : o->fields) {
            const auto fh = final_hash.find(rel);
            const Value &hv = fh != final_hash.end() ? fh->second : own;
            const fs::path p = out / P(rel);
            if (dirty.count(rel)) return rel;
            if (hv.kind == Value::Null) {
                if (present(p)) return rel;
                continue;
            }
            if (!present(p) || sha256_cached(p) != hv.s) return rel;
        }
    return std::nullopt;
}

// ------------------------------------------------------------------------------------------------ rendering
bool is_ph_char(char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

std::string fill(const std::string &text, const std::vector<std::pair<std::string, std::string>> &values, const std::string &where,
                 const std::function<void(const std::string &)> &lg) {
    auto value_of = [&](const std::string &k) -> const std::string * {
        for (const auto &[n, v] : values)
            if (n == k) return &v;
        return nullptr;
    };
    // the placeholders it names
    std::set<std::string> unknown;
    struct M {
        size_t a, b;
        std::string k;
    };
    std::vector<M> ms;
    for (size_t i = 0; (i = text.find("{{", i)) != std::string::npos;) {
        size_t j = i + 2;
        while (j < text.size() && is_ph_char(text[j])) j++;
        if (j > i + 2 && text.compare(j, 2, "}}") == 0) {
            ms.push_back({i, j + 2, text.substr(i + 2, j - i - 2)});
            if (!value_of(ms.back().k)) unknown.insert(ms.back().k);
            i = j + 2;
        } else
            i++;
    }
    if (!unknown.empty()) {
        std::string l;
        for (const auto &u : unknown) l += (l.empty() ? "" : ", ") + ("'" + u + "'");
        lg("  warning: " + where + " has unknown placeholders [" + l + "]");
    }
    std::string o;
    size_t last = 0;
    for (const M &m : ms) {
        o.append(text, last, m.a - last);
        last = m.b;
        const std::string *v = value_of(m.k);
        if (!v) {
            o.append(text, m.a, m.b - m.a);
            continue;
        }
        std::string val = *v;
        if (val.find('\'') != std::string::npos) {
            // inside a single-quoted literal an apostrophe in the value is escaped
            const size_t ls = text.rfind('\n', m.a == 0 ? 0 : m.a - 1);
            const size_t line_start = (ls == std::string::npos || (m.a == 0)) ? 0 : ls + 1;
            const std::string before = text.substr(line_start, m.a - line_start);
            const size_t q1 = before.rfind('\''), q2 = before.rfind('"');
            const size_t q = q1 == std::string::npos ? q2 : q2 == std::string::npos ? q1 : std::max(q1, q2);
            if (q != std::string::npos && before[q] == '\'') {
                if (q > 0 && (before[q - 1] == 'r' || before[q - 1] == 'R'))
                    lg("  warning: " + where + ": raw single-quoted literal cannot hold \"" + val + "\"");
                std::string e;
                for (char c : val) e += c == '\'' ? std::string("\\'") : std::string(1, c);
                val = e;
            }
        }
        o += val;
    }
    o.append(text, last, std::string::npos);
    return o;
}

bool render_text(const std::string &f) {
    for (const char *x : {".py", ".sh", ".txt", ".json", ".tsv", ".md", ".cmd"})
        if (ends(f, x)) return true;
    return false;
}

fs::path render_job(const std::string &job, const fs::path &out, const std::vector<std::pair<std::string, std::string>> &values,
                    const std::function<void(const std::string &)> &lg) {
    const fs::path fixes = tools_dir() / "fixes", src = fixes / P(job), dst = out / "scratch" / P(job);
    if (!is_dir(src)) throw u3::Stop("fix job folder missing: " + S(src));
    if (is_dir(dst)) rmtree(dst);
    fs::create_directories(out / "scratch");
    std::function<void(const fs::path &)> walk = [&](const fs::path &dp) {
        const std::string rel = dp == src ? "" : rel_of(dp, src);
        const fs::path dd = rel.empty() ? dst : dst / P(rel);
        fs::create_directories(dd);
        std::vector<fs::path> dirs;
        std::error_code e3;
        for (const auto &e : fs::directory_iterator(dp, e3)) {
            std::error_code e4;
            if (e.is_directory(e4)) {
                dirs.push_back(e.path());
                continue;
            }
            const std::string f = S(e.path().filename());
            if (render_text(f)) write_text(dd / P(f), fill(text_crlf_to_lf(read_text(e.path())), values, job + "/" + (rel.empty() ? "" : rel + "/") + f, lg));
#ifdef _WIN32
            else if (!CopyFileW(e.path().c_str(), (dd / P(f)).c_str(), FALSE))
                throw u3::Stop("cannot copy " + S(e.path()));
#else
            else if (std::error_code e5; !fs::copy_file(e.path(), dd / P(f), fs::copy_options::overwrite_existing, e5))
                throw u3::Stop("cannot copy " + S(e.path()));
#endif
        }
        for (const fs::path &d : dirs) walk(d);
    };
    walk(src);
    return dst;
}

// ------------------------------------------------------------------------------------------------ running a command
struct Captured {
    int code = 0;
    std::string out, err;
};
Captured run_capture(const std::vector<std::string> &argv, const fs::path &cwd, const std::vector<std::pair<std::string, std::string>> &env) {
    Captured c;   // the step's output is shown as stdout + stderr
    c.code = run_split(argv, cwd, env, c.out, c.err);
    return c;
}

std::vector<std::string> py_splitlines(const std::string &s) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < s.size(); i++) {
        const char ch = s[i];
        if (ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f' || ch == '\x1c' || ch == '\x1d' || ch == '\x1e') {
            out.push_back(cur);
            cur.clear();
            if (ch == '\r' && i + 1 < s.size() && s[i + 1] == '\n') i++;
        } else
            cur += ch;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}
std::string cut_chars(const std::string &s, size_t n) {   // the first n code points of UTF-8 text
    size_t i = 0, k = 0;
    while (i < s.size() && k < n) {
        const unsigned char c = (unsigned char)s[i];
        i += c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        k++;
    }
    return s.substr(0, std::min(i, s.size()));
}
std::string pystrip(const std::string &s) {
    size_t a = 0, b = s.size();
    auto sp = [](unsigned char c) { return c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1c && c <= 0x1f); };
    while (a < b && sp((unsigned char)s[a])) a++;
    while (b > a && sp((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
std::string basename_of(const std::string &a) {
    const size_t k = a.find_last_of("/\\");
    return k == std::string::npos ? a : a.substr(k + 1);
}

struct InputMissing : std::runtime_error {
    using std::runtime_error::runtime_error;
};
// a copy-list file only a source the import does not have holds (left out, not an error): a DLC source, or ("data2") a
// pack of the server's game data (DATA2 build/main/*-7.psarc: the Lab map pictures of lab-trench-v1-7.psarc)
struct NotImported : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// A step's outputs (path -> sha256, in the order made): a JSON object built with an index, because Value::set searches
// its fields one by one and a speech step records ~47 000 files
struct OutList {
    Value v = Value::object();
    std::unordered_map<std::string, size_t> at;
    void set(const std::string &rel, Value h) {
        auto it = at.find(rel);
        if (it != at.end()) {
            v.fields[it->second].second = std::move(h);
            return;
        }
        at.emplace(rel, v.fields.size());
        v.fields.push_back({rel, std::move(h)});
    }
    bool empty() const { return v.fields.empty(); }
};

// ------------------------------------------------------------------------------------------------ copy lists
// claimed: every file the list names (lower case), copied or not
Value step_copy_list(const Value &s, const Inputs &inp, const fs::path &out, const std::vector<std::string> &langs,
                     const std::function<void(const std::string &)> &lg, std::set<std::string> &claimed) {
    const std::vector<Row> rows = read_tsv(recipe_dir() / "lists" / P(val_s(s, "list")));
    auto kind = [&](const char *k) -> std::optional<fs::path> {
        auto it = inp.ps3.find(k);
        return it == inp.ps3.end() ? std::nullopt : std::optional<fs::path>(it->second);
    };
    std::vector<fs::path> arch_dirs, roots;
    for (const char *k : {"disc", "update", "data2"})
        if (auto d = kind(k)) roots.push_back(*d);
    for (const fs::path &d : inp.dlc_dirs)   // every DLC folder (each pack from the first one that has it)
        if (std::find(roots.begin(), roots.end(), d) == roots.end()) roots.push_back(d);
    for (const fs::path &d : roots)
        for (const fs::path &x : {d, d / "build" / "main", d / "build" / "main" / "pak23", d / "build" / "main" / "sound1" / "streams",
                                  d / "build" / "main" / "sound1" / "streams" / "speech"})
            arch_dirs.push_back(x);
    // The files are copied by several threads (inflate, hash and write per file; the speech list has ~47 000): each
    // thread takes the next 64 files of the list, so its reads stay together in an archive, and has its own archives
    // open (a Psarc reads through its own stream). The outputs, the problems and the counts are taken in list order
    // afterwards, so the result is the same as one thread's.
    struct Open {
        std::unique_ptr<u3::Psarc> p;
        std::unordered_map<std::string, size_t> at;   // entry name (as listed, and without its leading '/') -> index
    };
    struct Worker {
        std::map<std::string, Open> arch;
        std::set<std::string> no_arch;   // archive names no PS3 input has (other languages: asked once per row)
    };
    auto archive = [&](Worker &w, const std::string &name) -> Open & {
        auto it = w.arch.find(name);
        if (it != w.arch.end()) return it->second;
        if (!w.no_arch.count(name))
            for (const fs::path &d : arch_dirs) {
                const fs::path p = d / P(name);
                if (is_file(p)) {
                    note_read(p);
                    Open &o = w.arch[name];
                    o.p = std::make_unique<u3::Psarc>(p);
                    for (size_t i = 0; i < o.p->names.size(); i++) o.at.emplace(o.p->names[i], i);   // the first one wins
                    return o;
                }
            }
        w.no_arch.insert(name);
        throw std::out_of_range("archive " + name + " not found in any PS3 input");
    };
    OutList outputs;
    size_t no_dlc = 0, no_data2 = 0;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::string> bad;
    // speech: the English files (the reference), then the same files for every other speech language: the languages the
    // PS4 copy offers ("speech_languages": "ps4") and the ones --speech-langs names
    std::vector<std::string> variants = {""};
    if (val_b(s, "speech", false)) {
        std::set<std::string> other(langs.begin(), langs.end());
        if (val_s(s, "speech_languages") == "ps4")
            for (const auto &l : inp.ps4_speech_langs()) other.insert(l);
        for (const auto &l : other)
            if (l != "english") variants.push_back(l);
    }
    std::map<std::string, std::pair<size_t, size_t>> lang_counts;   // language -> (own files, English stand-ins)
    auto replace_all = [](std::string t, const std::string &a, const std::string &b) {
        for (size_t k = 0; (k = t.find(a, k)) != std::string::npos; k += b.size()) t.replace(k, a.size(), b);
        return t;
    };
    auto read_source = [&](Worker &w, const Row &r, const std::string &arc, const std::string &ent) -> Bytes {
        if (arc == "loose") {
            std::optional<fs::path> base;
            if (r.at("source_kind") == "ps3-u3-disc-loose") base = kind("disc");
            else if (r.at("source_kind") == "ps4-retail") base = inp.ps4;
            else throw u3::Stop("KeyError: '" + r.at("source_kind") + "'");
            if (!base) throw u3::Stop("TypeError: no " + r.at("source_kind") + " folder");
            const fs::path src = u3::upath(S(*base) + "/" + ent);
            if (!is_file(src)) throw std::out_of_range("[Errno 2] No such file or directory: '" + S(src) + "'");
            note_read(src);
            return read_bytes(src);
        }
        auto from = [&](const std::string &a) -> Bytes {
            Open &o = archive(w, a);
            auto f = o.at.find(ent);
            if (f == o.at.end()) f = o.at.find("/" + ent);
            if (f == o.at.end()) throw std::out_of_range(a + " has no entry " + ent);
            return o.p->read(f->second + 1);
        };
        // a Lab pack of the server's game data that this import's game data does not have: its files are left out, as
        // the level step leaves out the Lab levels (the Lab packs are optional)
        if (ends(arc, "-7.psarc")) {
            try {
                archive(w, arc);
            } catch (const std::out_of_range &) {
                throw NotImported("data2");
            }
        }
        if (arc != "goty-dlc.psarc") return from(arc);
        // a Game of the Year disc's DLC file: without that disc the same file from a DLC map pack or the 1.19 update
        // (byte for byte the same; the row's sha256 checks it); a file only the GOTY disc has is left out
        try {
            return from(arc);
        } catch (const std::out_of_range &) {
        }
        for (const char *alt : {"dlc-map1.psarc", "dlc-map2.psarc", "dlc-map3.psarc", "dlc-map4.psarc", "dlc-patch18.psarc", "dlc-patch13.psarc"}) {
            try {
                return from(alt);
            } catch (const std::out_of_range &) {
            }
        }
        throw NotImported(ent);
    };
    struct Task {
        const Row *r;
        std::string lv, dest, arc, ent, rel;
        fs::path dp;
        // the result
        enum { NONE, SET, BAD, NOT_IMPORTED } what = NONE;
        std::string h, why;
        int lang = 0;   // 1 this language's own file, 2 the English stand-in
        bool wrote = false;
        bool link = false;   // another language's copy, byte for byte the English file: a hard link to it (below)
    };
    std::vector<Task> tasks;
    for (const Row &r : rows)
        for (const std::string &lv : variants) {
            Task t;
            t.r = &r;
            t.lv = lv;
            t.dest = r.at("dest"), t.arc = r.at("archive"), t.ent = r.at("entry");
            if (!lv.empty()) {
                t.dest = replace_all(t.dest, "/speech/english/", "/speech/" + lv + "/");
                t.arc = replace_all(replace_all(t.arc, "english-mp.psarc", lv + "-mp.psarc"), "goty-speech-english", "goty-speech-" + lv);
                t.ent = replace_all(t.ent, "/speech/english/", "/speech/" + lv + "/");
            }
            t.dp = out / "work" / P(r.at("overlay")) / P(t.dest);
            t.rel = rel_of(t.dp, out);
            claimed.insert(lower(t.rel));
            tasks.push_back(std::move(t));
        }
    auto run = [&](Worker &w, Task &t) {
        const Row &r = *t.r;
        if (t.lv.empty() && present(t.dp) && sha256_cached(t.dp) == r.at("sha256")) {
            t.what = Task::SET;
            t.h = r.at("sha256");
            return;
        }
        Bytes data;
        try {
            data = read_source(w, r, t.arc, t.ent);
            if (!t.lv.empty()) t.lang = 1;
        } catch (const NotImported &e) {
            t.what = Task::NOT_IMPORTED;   // only the Game of the Year disc (or a game-data pack) has it, and the import has none
            t.why = e.what();
            return;
        } catch (const std::out_of_range &e) {
            if (t.lv.empty()) {
                t.what = Task::BAD;
                t.why = e.what();
                return;
            }
            // the PS3 copy lacks this language (or this line in it): the English file, as the reference has it
            try {
                data = read_source(w, r, r.at("archive"), r.at("entry"));
                t.lang = 2;
            } catch (const std::out_of_range &) {
                return;   // reported for English
            }
        }
        const std::string h = sha256_hex(data);
        if (t.lv.empty() && h != r.at("sha256")) {
            t.what = Task::BAD;
            t.why = t.dest + ": content differs from the reference (" + h.substr(0, 12) + ")";
            return;
        }
        t.what = Task::SET;
        t.h = h;
        if (!t.lv.empty() && h == r.at("sha256")) {
            t.link = true;   // made once every English file is written
            return;
        }
        if (!t.lv.empty() && present(t.dp) && sha256_cached(t.dp) == h) return;
        std::error_code ec;
        fs::create_directories(t.dp.parent_path(), ec);   // another thread may be making the same folder
        write_bytes(P(S(t.dp) + ".tmp"), data);
        fs::rename(P(S(t.dp) + ".tmp"), t.dp);
        sha256_remember(t.dp, h);   // the later steps' checks of this file need not read it again
        t.wrote = true;
    };
    const size_t CHUNK = 64;
    const unsigned threads = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
    std::atomic<size_t> next{0}, written{0};
    std::mutex log_m;
    std::exception_ptr failure;
    std::vector<std::thread> pool;
    for (unsigned k = 0; k < threads; k++)
        pool.emplace_back([&] {
            Worker w;
            for (size_t c; (c = next.fetch_add(CHUNK)) < tasks.size();) {
                for (size_t i = c; i < std::min(tasks.size(), c + CHUNK); i++) {
                    try {
                        run(w, tasks[i]);
                    } catch (...) {
                        std::lock_guard<std::mutex> l(log_m);
                        if (!failure) failure = std::current_exception();
                        next = tasks.size();   // the others stop at their next chunk
                        return;
                    }
                    if (tasks[i].wrote && ++written % 1000 == 0) {
                        std::lock_guard<std::mutex> l(log_m);
                        lg(fmt("        %zu files, %.0f s", size_t(written), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()));
                    }
                }
            }
        });
    for (auto &t : pool) t.join();
    if (failure) std::rethrow_exception(failure);
    // Speech lines another language has byte for byte as the English file (its own copy of the same recording, or the
    // English stand-in): one file on the drive with a name in each language folder (a hard link), so every language stays
    // complete without storing the same bytes again. The writers of these folders put a new file in place by renaming
    // it over the old name, so a later change to one language's file never reaches another's. Where the drive has no hard
    // links (FAT, exFAT), or the English file is missing, a copy as before. The same threads make them (each link is a
    // name of its own; about 28 000 of them took 40 s on one thread).
    std::atomic<size_t> linked{0};
    std::atomic<uint64_t> linked_bytes{0};
    const size_t per_row = variants.size();
    auto link = [&](Worker &w, size_t i) {
        Task &t = tasks[i];
        if (!t.link) return;
        const Task &en = tasks[i - i % per_row];   // the row's English file
        const bool have_en = en.what == Task::SET && present(en.dp);
        std::error_code ec;
        if (have_en && present(t.dp) && fs::equivalent(t.dp, en.dp, ec)) return;   // already the same file
        const fs::path tmp = P(S(t.dp) + ".tmp");
        fs::create_directories(t.dp.parent_path(), ec);
        fs::remove(tmp, ec);
        bool done = false;
        if (have_en) {
            ec.clear();
            fs::create_hard_link(en.dp, tmp, ec);
            if (!ec) {
                done = true;
                linked++;
                linked_bytes += fs::file_size(en.dp, ec);
            }
        }
        if (!done) {
            const Bytes data = t.lang == 1 ? read_source(w, *t.r, t.arc, t.ent) : read_source(w, *t.r, t.r->at("archive"), t.r->at("entry"));
            write_bytes(tmp, data);
        }
        fs::rename(tmp, t.dp);
        sha256_remember(t.dp, t.h);
        t.wrote = true;
    };
    next = 0;
    pool.clear();
    for (unsigned k = 0; k < threads; k++)
        pool.emplace_back([&] {
            Worker w;
            for (size_t c; (c = next.fetch_add(CHUNK)) < tasks.size();)
                for (size_t i = c; i < std::min(tasks.size(), c + CHUNK); i++) {
                    try {
                        link(w, i);
                    } catch (...) {
                        std::lock_guard<std::mutex> l(log_m);
                        if (!failure) failure = std::current_exception();
                        next = tasks.size();
                        return;
                    }
                }
        });
    for (auto &t : pool) t.join();
    if (failure) std::rethrow_exception(failure);
    if (linked)
        lg(fmt("        %zu speech files of other languages equal the English file: stored once (hard links, %.0f MB saved)", size_t(linked),
               double(linked_bytes) / 1e6));
    for (const Task &t : tasks) {
        if (t.lang == 1) lang_counts[t.lv].first++;
        else if (t.lang == 2) lang_counts[t.lv].second++;
        if (t.what == Task::SET) outputs.set(t.rel, str(t.h));
        else if (t.what == Task::BAD) bad.push_back(t.why);
        else if (t.what == Task::NOT_IMPORTED) (t.why == "data2" ? no_data2 : no_dlc)++;
    }
    for (const auto &[l, c] : lang_counts)
        lg(fmt("        speech %s: %zu files from the PS3 %s archives, %zu English (the PS3 copy lacks them)", l.c_str(), c.first,
               l.c_str(), c.second));
    if (no_dlc) lg(fmt("        %zu DLC file(s) only the Game of the Year disc has: left out", no_dlc));
    if (no_data2) lg(fmt("        %zu file(s) of a Lab pack the game data does not have: left out", no_data2));
    if (!bad.empty()) {
        lg(fmt("        %zu file(s) could not be copied:", bad.size()));
        for (size_t i = 0; i < bad.size() && i < 20; i++) lg("          " + bad[i]);
        const Value *tol = s.get("tolerate_missing");
        const double t = tol ? (tol->kind == Value::Float ? tol->f : double(tol->i)) : 0.0;
        if (double(bad.size()) > double(rows.size()) * t) throw u3::Stop(fmt("%zu of %zu files missing or different", bad.size(), rows.size()));
    }
    return std::move(outputs.v);
}

// ------------------------------------------------------------------------------------------------ script steps
Value step_script(const Value &s, const Inputs &inp, const fs::path &out, const std::vector<std::pair<std::string, std::string>> &values,
                  const std::vector<std::pair<std::string, std::string>> &base_env, const std::function<void(const std::string &)> &lg) {
    const std::string job = val_s(s, "job");
    const fs::path jd = render_job(job, out, values, lg);
    std::vector<std::string> extra;
    for (const auto &j : val_list(s, "with_jobs")) extra.push_back(S(render_job(j, out, values, lg)));
    const std::vector<std::string> writes = val_list(s, "writes");
    std::map<std::string, std::string> before;
    std::vector<std::string> before_order;
    for (const auto &pat : writes)
        for (const fs::path &p : glob(out, pat))
            if (is_file(p)) {
                const std::string k = S(p);
                if (!before.count(k)) before_order.push_back(k);
                before[k] = sha256_cached(p);
            }
    auto vget = [&](const char *k) {
        for (const auto &[n, v] : values)
            if (n == k) return v;
        return std::string();
    };
    std::vector<std::pair<std::string, std::string>> env = base_env;
    env.push_back({"DCCONV", vget("DCCONV")});
    for (const auto &[k, v] : values) env.push_back({"RECIPE_" + k, v});
    const std::string jds = fwd(jd);
    for (const Value &cmdv : s.get("commands")->items) {
        std::vector<std::string> argv;
        for (const Value &c0 : cmdv.items) {
            std::string c = c0.s;
            auto rep = [&](const std::string &a, const std::string &b) {
                for (size_t k = 0; (k = c.find(a, k)) != std::string::npos; k += b.size()) c.replace(k, a.size(), b);
            };
            rep("{{OUT}}", S(out));
            rep("{{JOB}}", S(jd));
            for (const auto &[k, v] : values) rep("{{" + k + "}}", v);
            if (!c.empty() && c[0] == '@' && is_file(P(c.substr(1)))) c = strip(text_crlf_to_lf(read_text(P(c.substr(1)))));
            argv.push_back(c);
        }
        std::string joined;
        for (const auto &x : argv) joined += (joined.empty() ? "" : " ") + x;
        if (joined.size() >= 300) {
            joined.clear();
            for (size_t i = 0; i < argv.size() && i < 4; i++) joined += (joined.empty() ? "" : " ") + argv[i];
            joined += " ...";
        }
        lg("        $ " + joined);
        // the step programs: u3fix.exe and u3import.exe itself, next to u3import.exe (the package's u3mp/bin), else on PATH
#ifndef _WIN32
        // Linux: the recipe names them as on Windows ("u3fix.exe"); the program here has no ".exe" (the step data, and
        // so its fingerprint, stay as they are)
        if (!argv.empty()) argv[0] = port::program_name(argv[0]);
        if (!argv.empty() && (argv[0] == "u3fix" || argv[0] == "u3import") && is_file(exe_dir() / argv[0]))
            argv[0] = S(exe_dir() / argv[0]);
#else
        if (!argv.empty() && (argv[0] == "u3fix.exe" || argv[0] == "u3import.exe") && is_file(exe_dir() / argv[0]))
            argv[0] = S(exe_dir() / argv[0]);
#endif
        fs::path cwd = jd;
        if (!val_s(s, "cwd").empty()) {
            std::string c = val_s(s, "cwd");
            for (const auto &[a, b] : {std::pair<std::string, std::string>{"{{OUT}}", S(out)}, {"{{JOB}}", S(jd)}})
                for (size_t k = 0; (k = c.find(a, k)) != std::string::npos; k += b.size()) c.replace(k, a.size(), b);
            cwd = P(c);
        }
        const Captured r = run_capture(argv, cwd, env);
        std::vector<std::string> tail = py_splitlines(pystrip(r.out + r.err));
        const Value *ll = s.get("log_lines");
        const size_t keep = ll ? size_t(ll->i) : 8;
        const size_t shown = tail.size() > keep ? tail.size() - keep : 0;
        if (r.code) {   // why it failed: its first FAIL lines, which the last lines rarely hold
            size_t n = 0;
            for (size_t i = 0; i < shown; i++)
                if (starts(tail[i], "FAIL") && ++n <= 12) lg("          | " + cut_chars(tail[i], 400));
            if (n > 12) lg(fmt("          | ... and %zu more FAIL lines", n - 12));
        }
        for (size_t i = shown; i < tail.size(); i++) lg("          | " + cut_chars(tail[i], 220));
        std::vector<long long> ok_codes = {0};
        if (const Value *oc = s.get("ok_codes")) {
            ok_codes.clear();
            for (const Value &x : oc->items) ok_codes.push_back(x.i);
        }
        const std::string who = basename_of(argv.size() > 1 ? argv[1] : argv[0]);
        if (r.code == u3::EXIT_FILES_KEPT) throw u3::Stop(fmt("%s exited %d, %s", who.c_str(), r.code, FILES_KEPT));
        if (std::find(ok_codes.begin(), ok_codes.end(), (long long)r.code) == ok_codes.end()) throw u3::Stop(fmt("%s exited %d", who.c_str(), r.code));
        if (r.code) throw InputMissing(fmt("%s exited %d", who.c_str(), r.code));
        const std::string expect = val_s(s, "expect");
        if (!expect.empty()) {
            bool found = false;
            for (const auto &l : tail) found = found || l.find(expect) != std::string::npos;
            if (!found) {
                std::string a12;
                for (size_t i = 1; i < argv.size() && i < 3; i++) a12 += (a12.empty() ? "" : ", ") + ("'" + argv[i] + "'");
                throw u3::Stop("expected '" + expect + "' in the output of [" + a12 + "]");
            }
        }
    }
    OutList outputs;
    for (const auto &pat : writes)
        for (const fs::path &p : glob(out, pat))
            if (is_file(p)) {
                const std::string h = sha256_cached(p);
                auto b = before.find(S(p));
                if (b == before.end() || b->second != h) outputs.set(rel_of(p, out), str(h));
            }
    if (val_b(s, "must_write", false) && outputs.empty()) {
        std::string l;
        for (const auto &w : writes) l += (l.empty() ? "" : ", ") + ("'" + w + "'");
        throw u3::Stop("the step changed no file under [" + l + "]");
    }
    if (outputs.empty()) {
        // exit 0 without a change: remember the current hashes of the files the step owns
        for (const auto &pat : writes)
            for (const fs::path &p : glob(out, pat))
                if (is_file(p) && before.count(S(p))) outputs.set(rel_of(p, out), str(before[S(p)]));
        lg("        no change (already applied)");
    }
    return std::move(outputs.v);
}

}  // namespace

// ------------------------------------------------------------------------------------------------ the recipe
int rebuild_overlays(const RecipeArgs &a, const std::function<void(const std::string &)> &print) {
    const auto t_start = std::chrono::steady_clock::now();
    const std::vector<Value> steps = load_steps(print);
    if (a.ps4.empty() || a.ps3_u3.empty() || a.out.empty()) throw u3::Stop("--ps4, --ps3-u3 and --out are required");
    Inputs inp;
    inp.set_ps4(P(a.ps4), a.ps4_update.empty() ? fs::path() : P(a.ps4_update));
    std::vector<fs::path> u3f, u2f;
    for (const auto &f : a.ps3_u3) u3f.push_back(P(f));
    for (const auto &f : a.ps3_u2) u2f.push_back(P(f));
    inp.add_ps3_u3(u3f);
    if (!u2f.empty()) inp.set_ps3_u2(u2f);
    else if (!a.allow_missing_u2) inp.problems.push_back("--ps3-u2 is required: point it at your PS3 Uncharted 2 game data");
    for (const auto &l : split(inp.describe(), '\n')) print(l);
    bool base = false;   // DATA2 is the import's stand-in (net18.bin only), not the server's game data
    if (a.no_server_data) {
        // the import reads nothing the server gave: a DATA2 folder found among the PS3 folders is left alone
        if (inp.ps3.erase("data2")) print("  note: the server's game data found on this PC is not read (the game converts it when you play online)");
        if (!a.data2.empty()) {
            inp.ps3["data2"] = P(a.data2);
            base = true;
            print("  PS3 U3 data2    " + a.data2 + "  [net18.bin = the PS3 1.19 update's own net.bin; no server data]");
        }
    } else if (a.only.empty() && inp.ps3.count("data2")) {
        // The server's game data (DATA2) is optional: the import makes everything from the player's own copies, and the
        // steps that read the server's data run in the game when the player plays online (u3import --server-only). A
        // DATA2 folder that is incomplete is not used.
        if (const std::vector<std::string> extra = full_import_problems(inp); !extra.empty()) {
            for (const auto &p : extra) print("  note: the server's game data is not used: " + p);
            inp.ps3.erase("data2");
        }
    }
    if (!inp.ps3.count("data2"))
        print("  note: no server game data: the steps that read it run in the game when you play online");
    if (!inp.problems.empty()) {
        print("");
        print("Cannot start: fix the problems above.");
        return 2;
    }
    const fs::path out = absp(P(a.out));
    fs::create_directories(out / "_recipe");
    // the file hashes of earlier runs (only what is still unchanged counts), saved again however the run ends
    hash_cache_load(out / "_recipe" / "hashes.tsv", out);
    struct SaveHashes {
        fs::path out;
        bool on;
        ~SaveHashes() {
            if (on) hash_cache_save(out / "_recipe" / "hashes.tsv", out);
        }
    } save_hashes{out, !a.dry_run};
    // a full run starts the log afresh, the earlier ones kept LOG_DAYS days as log.<date>.txt; a selection (--only, --from) or a
    // dry run adds
    const bool full_run = a.only.empty() && a.from.empty() && !a.dry_run;
    if (full_run) keep_log_history(out / "_recipe" / "log.txt");
    std::ofstream logf(out / "_recipe" / "log.txt", std::ios::binary | (full_run ? std::ios::trunc : std::ios::app));
    auto lg = [&](const std::string &msg) {
        print(msg);
        std::string m = msg;
        for (size_t k = 0; (k = m.find('\n', k)) != std::string::npos; k += 2) m.replace(k, 1, "\r\n");
        logf << m << "\r\n";
        logf.flush();
    };
    lg("");
    lg("=== rebuild_overlays recipe " + recipe_version() + "  " + now_text());
    lg(inp.describe());
    auto values = inp.placeholders(out);
    std::vector<std::string> langs;
    if (a.speech_langs == "all") langs = inp.speech_langs();
    else
        for (const auto &l : split(a.speech_langs, ','))
            if (!strip(l).empty()) langs.push_back(strip(l));
    std::string sl;
    for (const auto &l : langs) sl += (sl.empty() ? "" : ",") + l;
    values.push_back({"SPEECH_LANGS", sl});
    State state(out);
    const std::vector<Row> man_rows = read_tsv(recipe_dir() / "manifest.tsv");
    std::vector<std::pair<std::string, std::string>> manifest;   // rel -> sha256 (first position, last value)
    std::map<std::string, size_t> man_at;
    for (const Row &m : man_rows) {
        const std::string rel = "work/" + m.at("overlay") + "/" + m.at("path");
        auto it = man_at.find(rel);
        if (it == man_at.end()) {
            man_at[rel] = manifest.size();
            manifest.push_back({rel, m.at("sha256")});
        } else
            manifest[it->second].second = m.at("sha256");
    }
    // level / actor paks a higher overlay hides: never loaded by the game, so the builders skip them (RECIPE_SHADOWED)
    std::set<std::pair<std::string, std::string>> hidden;
    if (!a.all_files) {
        std::map<std::string, std::set<std::string>> have;
        for (const Row &m : man_rows) have[m.at("overlay")].insert(lower(m.at("path")));
        for (const Row &m : man_rows) {
            const std::string &p = m.at("path");
            if (!starts(p, "u3data/build/main/pak23/ps4/") && !starts(p, "u3data/build/main/actor33/ps4/")) continue;
            auto oi = std::find(OVERLAYS.begin(), OVERLAYS.end(), m.at("overlay"));
            if (oi == OVERLAYS.end()) continue;
            for (auto hi = OVERLAYS.begin(); hi != oi; ++hi)
                if (have[*hi].count(lower(p))) {
                    hidden.insert({m.at("overlay"), p});
                    break;
                }
        }
    }
    const fs::path sf = out / "_recipe" / "shadowed.tsv";
    {
        std::string t;
        for (const auto &[o, p] : hidden) t += o + "\t" + p + "\n";
        write_text(sf, t);
    }
    std::vector<std::pair<std::string, std::string>> env = a.env;
    env.push_back({"RECIPE_SHADOWED", S(sf)});
    env.push_back({"RECIPE_MANIFEST", S(recipe_dir() / "manifest.tsv")});
    if (!hidden.empty()) lg(fmt("%zu level/actor paks hidden by a higher overlay are not built (--all-files builds them too)", hidden.size()));
    std::set<std::string> hidden_rel;
    for (const auto &[o, p] : hidden) hidden_rel.insert("work/" + o + "/" + p);
    const int cores = int(std::thread::hardware_concurrency());
    const std::string jobs = std::to_string(a.jobs > 0 ? a.jobs : std::max(1, (cores ? cores : 3) - 2));
    env.push_back({"RECIPE_JOBS", jobs});
    lg("parallel steps use " + jobs + " worker processes");
    std::set<std::string> only, skip;
    if (!a.only.empty())
        for (const auto &x : split(a.only, ',')) only.insert(x);
    if (!a.skip.empty())
        for (const auto &x : split(a.skip, ',')) skip.insert(x);
    // ---- before anything runs: what each step depends on (step_fp) and why a step runs again
    FpEnv fenv;
    std::string data2_newest;
    fenv.data2 = data2_digest(inp, &data2_newest);
    if (const auto d2 = inp.ps3.find("data2"); d2 != inp.ps3.end()) fenv.data2_dir = d2->second;
    fenv.shadowed = sha256_hex(read_text(sf) + "|" + (present(recipe_dir() / "manifest.tsv") ? sha256_file(recipe_dir() / "manifest.tsv") : std::string()));
    fenv.langs = sl;
    const Value records = *state.d.get("steps");   // as the last run left them
    // every recorded file: the steps that wrote it (recipe order) and the hash the last of them recorded
    std::map<std::string, std::vector<size_t>> writers;
    std::map<std::string, Value> final_hash;
    for (size_t i = 0; i < steps.size(); i++) {
        const Value *rec = records.get(val_s(steps[i], "id"));
        if (!rec || val_s(*rec, "status") != "ok") continue;
        if (const Value *o = rec->get("outputs"))
            for (const auto &[rel, hv] : o->fields) {
                writers[rel].push_back(i);
                final_hash[rel] = hv;
            }
    }
    // Steps no longer in steps/ORDER.txt: the files only they recorded are deleted; a file one of them changed that a
    // current step records too is made again by its first writer (and the later steps see it changed); their job
    // folders that no current step uses and their records go. Only recorded paths inside work\ and scratch\ are touched.
    std::map<size_t, std::string> remake;   // first writer -> why it runs again
    if (!steps.empty()) {
        std::set<std::string> current, current_jobs, current_files;   // current_files: lower case
        for (const Value &s : steps) {
            current.insert(val_s(s, "id"));
            for (const auto &j : step_jobs(s)) current_jobs.insert(j);
        }
        std::map<std::string, size_t> first_writer;   // lower case rel -> step
        for (const auto &[id, rec] : records.fields)
            if (current.count(id))
                if (const Value *o = rec.get("outputs"))
                    for (const auto &[rel, hv] : o->fields) current_files.insert(lower(rel));
        for (const auto &[rel, ws] : writers) first_writer.emplace(lower(rel), ws.front());
        std::vector<std::string> gone;
        for (const auto &[id, rec] : records.fields)
            if (!current.count(id)) gone.push_back(id);
        size_t n_files = 0, n_jobs = 0;
        for (const std::string &id : gone) {
            const Value &rec = *records.get(id);
            if (const Value *o = rec.get("outputs"))
                for (const auto &[rel, hv] : o->fields) {
                    if (current_files.count(lower(rel))) {
                        const auto w = first_writer.find(lower(rel));
                        if (w != first_writer.end() && !remake.count(w->second))
                            remake[w->second] = "it makes " + rel + ", which the removed step " + id + " changed";
                    } else if (a.dry_run) {
                        const auto p = own_path(out, rel);
                        if (p && is_file(*p)) n_files++;
                    } else if (remove_own_file(out, rel))
                        n_files++;
                }
            for (const std::string &j : val_list(rec, "jobs")) {
                const auto p = own_path(out, "scratch/" + j);
                if (current_jobs.count(j) || !p || !is_dir(*p)) continue;
                if (!a.dry_run) rmtree(*p);
                n_jobs++;
            }
            if (!a.dry_run) state.d.get("steps")->remove(id);
        }
        if (!gone.empty()) {
            if (!a.dry_run) state.save();
            std::string l;
            for (const auto &g : gone) l += (l.empty() ? "" : ", ") + g;
            lg(fmt("steps no longer in the recipe: %zu (%s): %zu of their files and %zu job folder(s) %s; %zu step(s) make their files again", gone.size(),
                   l.c_str(), n_files, n_jobs, a.dry_run ? "would be removed" : "removed", remake.size()));
        }
    }
    auto missing_inputs = [&](const Value &s) {
        std::string l;
        for (const auto &n : val_list(s, "needs")) {
            bool ok = false;
            if (n == "ps3_data2" && DATA2_OPTIONAL.count(val_s(s, "id"))) ok = true;
            else if (n == "ps3_data2" && base && DATA2_SERVER_ONLY.count(val_s(s, "id"))) ok = false;   // server files only
            else if (n == "ps4") ok = inp.ps4.has_value();
            else if (n == "ps3_u2") ok = inp.u2.has_value();
            else if (n == "ps3_dlcmaps") ok = true;   // optional: the step leaves out the levels of the packs not found
            else if (starts(n, "ps3_")) ok = inp.ps3.count(n.substr(4)) != 0;
            else if (starts(n, "tool:")) ok = present(tools_dir() / P(n.substr(5)));
            if (!ok) l += (l.empty() ? "" : ", ") + n;
        }
        return l;
    };
    struct Plan {
        Fp fp;
        std::string reason;   // why it runs again ("" = unchanged)
        bool carried = false;   // a record of the previous fingerprint that still holds
    };
    std::vector<Plan> plan(steps.size());
    for (size_t i = 0; i < steps.size(); i++) {
        const Value &s = steps[i];
        if (val_s(s, "kind") == "unavailable" || !missing_inputs(s).empty()) continue;
        Plan &pl = plan[i];
        pl.fp = step_fp(s, &inp, fenv);
        const Value *rec = records.get(val_s(s, "id"));
        const std::string status = rec ? val_s(*rec, "status") : "";
        if (a.force) pl.reason = "--force";
        else if (!rec) pl.reason = "it has not run in this folder before";
        else if (status != "ok") pl.reason = "its last run ended '" + status + "'";
        else if (val_s(*rec, "note") == "files already at the reference state" && !(rec->get("outputs") && rec->get("outputs")->truthy()))
            pl.reason = "recorded without its files (recipe 1.9.6 or older)";
        else if (const Value *v = rec->get("fpv"); v && v->i >= State::FP_VERSION) {
            if (val_s(*rec, "fp") != pl.fp.all()) {
                const Value *pp = rec->get("parts");
                std::string what;
                auto part = [&](const char *k, const std::string &now, const std::string &words) {
                    if (!pp || val_s(*pp, k) != now) what += (what.empty() ? "" : ", ") + words;
                };
                std::string code = "its code changed (u3fix";
                for (const std::string &st : u3fix_steps(s)) code += " " + st;
                part("def", pl.fp.def, "its step definition changed");
                part("data", pl.fp.data, "its job data changed");
                part("code", pl.fp.code, code + ")");
                part("inputs", pl.fp.inputs, "its input files changed");
                pl.reason = what.empty() ? "its fingerprint changed" : what;
            }
        } else if (v && v->i == 2) {
            // a record of FP_VERSION 2 (the whole DATA2 folder for every step that needs it): carried over when it still
            // matches that fingerprint, so only a real change reruns a step
            const Fp old = step_fp(s, &inp, fenv, true);
            if (val_s(*rec, "fp") == old.all()) pl.carried = true;
            else {
                const Value *pp = rec->get("parts");
                std::string what;
                for (const auto &[k, now, words] : std::vector<std::tuple<const char *, std::string, std::string>>{
                         {"def", old.def, "its step definition changed"}, {"data", old.data, "its job data changed"},
                         {"code", old.code, "its code changed"}, {"inputs", old.inputs, "its input files changed"}})
                    if (!pp || val_s(*pp, k) != now) what += (what.empty() ? "" : ", ") + words;
                pl.reason = what.empty() ? "its fingerprint changed" : what;
            }
        } else if (rec->get("fp") && val_s(*rec, "fp") != legacy_fingerprint(s, &inp)) {
            pl.reason = "updated since it last ran";
        } else {
            // a record of the previous fingerprint (step file + all files of its job folders) that still matches: it is
            // carried over when that fingerprint covered what the step uses now; otherwise the step runs once
            std::set<std::string> jobs = {val_s(s, "job")};
            for (const auto &w : val_list(s, "with_jobs")) jobs.insert(w);
            const CodeIds &ids = u3fix_code_ids();
            for (const std::string &st : u3fix_steps(s))
                if (const auto it = ids.ids.find(st); it != ids.ids.end())
                    for (const std::string &f : it->second.second)
                        // folders outside tools/fixes (launcher-qt/native: the JSON and inflate headers) were not covered
                        // either, but have not changed since 2026-11-10, before the first C++ (u3fix) record
                        if (f.find('/') == std::string::npos && !jobs.count(f) && pl.reason.empty())
                            pl.reason = "first run with the new fingerprints: its code also comes from tools/fixes/" + f + ", which the old one did not cover";
            const auto needs = val_list(s, "needs");
            if (pl.reason.empty() && std::find(needs.begin(), needs.end(), "ps3_data2") != needs.end() && data2_newest > val_s(*rec, "when"))
                pl.reason = "first run with the new fingerprints: the PS3 game data (DATA2) is newer than its last run";
            pl.carried = pl.reason.empty();
        }
        // the DLC map packs found since its last run (an added RPCS3 install, a pack gone): only the steps that use them
        if (pl.reason.empty() && rec && !pl.fp.dlc.empty())
            if (const Value *pp = rec->get("parts"); pp && pp->get("dlc") && val_s(*pp, "dlc") != pl.fp.dlc) {
                pl.reason = "the DLC map packs found changed (" + val_s(*pp, "dlc") + " -> " + pl.fp.dlc + ")";
                pl.carried = false;
            }
    }
    // A step that runs again works on fresh copies of the files it wrote: the first step that writes each of them runs
    // again too (and the steps in between, when they find the file changed). Unchanged steps rerun safely: each one
    // finds its own edit already made.
    // A file every writer recorded with the same hash was never edited after the first writer made it: it already is
    // the fresh copy, so it forces nothing. (A script step that changes nothing records every file its "writes"
    // patterns match: coop-voice-fort's speech/*/* named all ~47 000 speech files, and each rerun of it re-copied
    // them all through copy-ps3-speech. Whether the file on disk still has that hash is checked as before:
    // changed_output reruns the first writer when it does not.)
    auto never_edited = [&](const std::string &rel) {
        const Value *first = nullptr;
        for (const size_t w : writers[rel]) {
            const Value *r = records.get(val_s(steps[w], "id"));
            const Value *o = r ? r->get("outputs") : nullptr;
            const Value *h = o ? o->get(rel) : nullptr;
            if (!h || h->kind != Value::String) return false;
            if (!first) first = h;
            else if (h->s != first->s) return false;
        }
        return first != nullptr;
    };
    std::map<size_t, std::string> forced;
    for (size_t i = 0; i < steps.size(); i++) {
        if (plan[i].reason.empty()) continue;
        const Value *rec = records.get(val_s(steps[i], "id"));
        if (const Value *o = rec ? rec->get("outputs") : nullptr)
            for (const auto &[rel, hv] : o->fields) {
                const size_t w = writers[rel].front();
                if (w != i && plan[w].reason.empty() && !forced.count(w) && !never_edited(rel))
                    forced[w] = "it makes " + rel + ", which " + val_s(steps[i], "id") + " (running again) edits";
            }
    }
    for (const auto &[w, why] : remake)
        if (plan[w].reason.empty() && !forced.count(w)) forced[w] = why;
    std::set<std::string> dirty;   // --dry-run: the recorded files of the steps that would run
    bool started = a.from.empty();
    int c_ok = 0, c_skipped = 0, c_already = 0, c_failed = 0, c_unavail = 0;
    bool jobs_added = false;   // records made before they listed their job folders: added
    double copy_secs = 0;      // the copy-ps3-* steps: PS3 files copied as they are (speech and sound streams, textures)
    const auto t_all = std::chrono::steady_clock::now();
    if (!a.dry_run) lg(fmt("timing: recipe checks %.1f s", std::chrono::duration<double>(t_all - t_start).count()));
    for (size_t i = 0; i < steps.size(); i++) {
        const Value &s = steps[i];
        const std::string sid = val_s(s, "id"), kind = val_s(s, "kind");
        if (!started) {
            if (sid == a.from) started = true;
            else continue;
        }
        const std::string head = fmt("[%2zu/%zu] ", i + 1, steps.size()) + sid + " - " + val_s(s, "title");
        if ((!only.empty() && !only.count(sid)) || skip.count(sid)) {
            lg(head + ": skipped (selection)");
            c_skipped++;
            continue;
        }
        if (const std::string m = missing_inputs(s); m == "ps3_data2") {
            // only the server's game data is missing: the step runs in the game when the player plays online
            lg(head + ": SKIP, server game data: made in the game when you play online");
            c_unavail++;
            continue;
        } else if (!m.empty()) {
            lg(head + ": SKIP, input not available: " + m);
            c_unavail++;
            continue;
        }
        if (kind == "unavailable") {
            lg(head + ": NOT REPRODUCIBLE HERE - " + val_s(s, "reason"));
            c_unavail++;
            continue;
        }
        const Plan &pl = plan[i];
        const std::string fp = pl.fp.all();
        const Value parts = pl.fp.value();
        std::string why = pl.reason;
        if (why.empty() && forced.count(i)) why = forced[i];
        Value *rec = state.done(sid);
        if (why.empty())
            if (const auto ch = changed_output(out, *rec, final_hash, dirty)) why = "its file " + *ch + " is not as the last run left it";
        if (why.empty()) {
            if (!a.dry_run && (pl.carried || !rec->get("fpv"))) {   // recorded with the previous fingerprint: now with this one
                rec->set("fp", str(fp));
                rec->set("fpv", num(State::FP_VERSION));
                rec->set("parts", parts);
                state.save();
                rec = state.done(sid);
            }
            if (!a.dry_run && !rec->get("jobs") && !step_jobs(s).empty()) {
                rec->set("jobs", State::strings_of(step_jobs(s)));
                jobs_added = true;
            }
            // a record made before the DLC map packs were recorded: the packs it was made with are the ones found now
            if (!a.dry_run && !pl.fp.dlc.empty())
                if (Value *pp = rec->get("parts"); pp && pp->is_object() && !pp->get("dlc")) {
                    pp->set("dlc", str(pl.fp.dlc));
                    state.save();
                    rec = state.done(sid);
                }
            lg(head + ": already applied, unchanged since " + val_s(*rec, "when") + (pl.carried ? " (fingerprint carried over)" : ""));
            c_already++;
            continue;
        }
        // "reference_check": false = a step newer than manifest.tsv: its files at the reference state still need it
        if (kind == "script" && !a.force && val_b(s, "reference_check", true)) {
            const std::vector<std::string> pats = val_list(s, "writes");
            Value ref = Value::object();
            bool okref = !pats.empty();
            if (okref) {
                std::vector<const std::pair<std::string, std::string> *> covered;
                for (const auto &m : manifest) {
                    if (hidden_rel.count(m.first)) continue;
                    for (const auto &pt : pats)
                        if (fnmatch(m.first, pt)) {
                            covered.push_back(&m);
                            break;
                        }
                }
                okref = !covered.empty();
                for (const auto *m : covered) {
                    const fs::path p = out / P(m->first);
                    if (!okref) break;
                    if (!present(p) || sha256_cached(p) != m->second) okref = false;
                    else ref.set(m->first, str(m->second));
                }
            }
            if (okref) {
                if (!a.dry_run) state.mark(sid, ref, "ok", "files already at the reference state", fp, parts, step_jobs(s));
                lg(head + ": already at the reference state (manifest hashes match)");
                c_already++;
                continue;
            }
        }
        if (a.dry_run) {
            lg(head + ": would run, because " + why);
            if (rec)
                if (const Value *o = rec->get("outputs"))
                    for (const auto &[rel, hv] : o->fields) dirty.insert(rel);
            continue;
        }
        const auto t0 = std::chrono::steady_clock::now();
        lg(head + " ...");
        lg("        runs because " + why);
        const Value before = rec && rec->get("outputs") ? *rec->get("outputs") : Value::object();   // its last run's files
        try {
            Value outputs;
            std::set<std::string> claimed;   // copy-list: every file the list names (lower case)
            if (kind == "copy-list") outputs = step_copy_list(s, inp, out, langs, lg, claimed);
            else if (kind == "script") outputs = step_script(s, inp, out, values, env, lg);
            else throw u3::Stop("unknown step kind '" + kind + "'");
            state.mark(sid, outputs, "ok", "", fp, parts, step_jobs(s));
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (starts(sid, "copy-ps3-")) copy_secs += secs;
            lg(fmt("        ok  %zu file(s)  %.1f s", outputs.fields.size(), secs));
            // Files its last run recorded that the step no longer makes (a copy-list row or speech language gone, a
            // "writes" pattern gone) and that no other step records are deleted. A file still named by the list or
            // matched by a "writes" pattern stays even when this run left it out (a script records only what it changed).
            const std::vector<std::string> pats = val_list(s, "writes");
            std::set<std::string> others;   // lower case, filled on first need
            bool others_read = false;
            size_t dropped = 0;
            std::unordered_set<std::string> made;   // this run's outputs (a set: ~47 000 speech files on both sides)
            for (const auto &[rel, hv] : outputs.fields) made.insert(rel);
            for (const auto &[rel, hv] : before.fields) {
                if (made.count(rel)) continue;
                const bool still = kind == "copy-list" ? claimed.count(lower(rel)) != 0
                                                       : std::any_of(pats.begin(), pats.end(), [&](const std::string &pt) { return fnmatch(rel, pt); });
                if (still) continue;
                if (!others_read) {
                    others_read = true;
                    for (const auto &[id, r] : state.d.get("steps")->fields)
                        if (id != sid)
                            if (const Value *o = r.get("outputs"))
                                for (const auto &[orel, ohv] : o->fields) others.insert(lower(orel));
                }
                if (!others.count(lower(rel)) && remove_own_file(out, rel)) dropped++;
            }
            if (dropped) lg(fmt("        removed %zu file(s) its last run made that it no longer makes", dropped));
            c_ok++;
        } catch (const InputMissing &e) {
            // an accepted non-zero exit (an input such as the decrypted EBOOT.elf is not there yet): runs again next time
            state.mark(sid, Value::object(), "unavailable", std::string(e.what()).substr(0, 500), "", Value(), step_jobs(s));
            lg(std::string("        SKIP, script found an input missing (") + e.what() + ")");
            c_unavail++;
        } catch (const std::exception &e) {
            state.mark(sid, Value::object(), "failed", std::string(e.what()).substr(0, 500), "", Value(), step_jobs(s));
            lg(fmt("        FAILED after %.1f s: ", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()) + e.what());
            c_failed++;
            if (!a.continue_on_error) {
                lg("stopping (use --continue-on-error to go on)");
                break;
            }
        }
    }
    if (jobs_added) state.save();
    lg(fmt("done in %.0f s: ok %d, skipped %d, already %d, failed %d, unavailable %d", std::chrono::duration<double>(std::chrono::steady_clock::now() - t_all).count(),
           c_ok, c_skipped, c_already, c_failed, c_unavail));
    if (!a.dry_run) lg(fmt("timing: ps3-streams-copy %.1f s", copy_secs));
    return c_failed ? 1 : 0;
}

}  // namespace u3imp

namespace u3imp {
std::vector<std::pair<std::string, std::string>> step_fingerprints() {
    std::vector<std::pair<std::string, std::string>> out;
    for (const Value &s : load_steps([](const std::string &) {})) out.push_back({val_s(s, "id"), step_fp(s, nullptr, FpEnv{}).all()});
    return out;
}
}  // namespace u3imp

namespace u3imp {
// verify_output: a rebuilt output folder against manifest.tsv (the reference overlays' sha256), per overlay / family:
// files in the manifest, matched, differing, missing, hidden (a higher overlay has the same file), and extra files;
// the full list goes to <out>/_recipe/verify.tsv (or `report`)
int verify_output(const fs::path &out0, const fs::path &report0) {
    const fs::path out = absp(out0), report = report0.empty() ? out / "_recipe" / "verify.tsv" : report0;
    const std::vector<Row> man = read_tsv(recipe_dir() / "manifest.tsv");
    std::map<std::pair<std::string, std::string>, std::string> prov;
    if (is_file(recipe_dir() / "provenance.tsv"))
        for (const Row &r : read_tsv(recipe_dir() / "provenance.tsv")) prov[{r.at("overlay"), r.at("path")}] = r.at("class");
    std::set<std::pair<std::string, std::string>> hidden;
    {
        std::map<std::string, std::set<std::string>> have;
        for (const Row &m : man) have[m.at("overlay")].insert(lower(m.at("path")));
        for (const Row &m : man) {
            const std::string &p = m.at("path");
            if (!starts(p, "u3data/build/main/pak23/ps4/") && !starts(p, "u3data/build/main/actor33/ps4/")) continue;
            auto oi = std::find(OVERLAYS.begin(), OVERLAYS.end(), m.at("overlay"));
            if (oi == OVERLAYS.end()) continue;
            for (auto hi = OVERLAYS.begin(); hi != oi; ++hi)
                if (have[*hi].count(lower(p))) {
                    hidden.insert({m.at("overlay"), p});
                    break;
                }
        }
    }
    struct C {
        int match = 0, differs = 0, missing = 0, hidden = 0;
        int n() const { return match + differs + missing + hidden; }
    };
    std::map<std::string, C> stats;
    std::vector<std::array<std::string, 4>> rows;
    std::set<std::string> known;
    for (const Row &m : man) {
        const std::vector<std::string> parts = split(m.at("path"), '/');
        std::string fam = m.at("overlay") + "/";
        for (size_t k = 2; k < 4 && k < parts.size(); k++) fam += (k > 2 ? "/" : "") + parts[k];
        const fs::path p = out / "work" / P(m.at("overlay")) / P(m.at("path"));
        known.insert(lower(S(absp(p))));
        std::string st;
        if (!present(p)) st = hidden.count({m.at("overlay"), m.at("path")}) ? "hidden" : "missing";
        else st = sha256_file(p) == m.at("sha256") ? "match" : "differs";
        const auto pc = prov.find({m.at("overlay"), m.at("path")});
        const std::string cls = pc == prov.end() ? "" : pc->second;
        for (C *c : {&stats[fam], &stats["class:" + cls]})
            (st == "match" ? c->match : st == "differs" ? c->differs : st == "missing" ? c->missing : c->hidden)++;
        rows.push_back({m.at("overlay"), m.at("path"), st, cls});
    }
    std::vector<std::string> extra;
    for (const std::string &ov : OVERLAYS) {
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(out / "work" / P(ov), ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2) || known.count(lower(S(absp(it->path()))))) continue;
            extra.push_back(rel_of(it->path(), out / "work"));
        }
    }
    fs::create_directories(report.parent_path());
    std::string t = "overlay\tpath\tstatus\tprovenance_class\n";
    for (const auto &r : rows) t += r[0] + "\t" + r[1] + "\t" + r[2] + "\t" + r[3] + "\n";
    for (const auto &e : extra) {
        const size_t k = e.find('/');
        t += e.substr(0, k) + "\t" + (k == std::string::npos ? "" : e.substr(k + 1)) + "\textra\t\n";
    }
    write_text(report, t);
    std::printf("%-50s %7s %7s %7s %7s %7s\n", "family", "files", "match", "differ", "missing", "hidden");
    C tot;
    for (const auto &[fam, c] : stats) {
        std::printf("%-50s %7d %7d %7d %7d %7d\n", fam.c_str(), c.n(), c.match, c.differs, c.missing, c.hidden);
        if (!starts(fam, "class:")) {
            tot.match += c.match;
            tot.differs += c.differs;
            tot.missing += c.missing;
            tot.hidden += c.hidden;
        }
    }
    int loaded = 0, lm = 0;
    for (const auto &r : rows)
        if (!hidden.count({r[0], r[1]})) {
            loaded++;
            lm += r[2] == "match";
        }
    std::printf("%-50s %7d %7d %7d %7d %7d   match rate %.1f%% (%d of the %d files the game loads)\n", "TOTAL", tot.n(), tot.match, tot.differs, tot.missing,
                tot.hidden, 100.0 * lm / std::max(loaded, 1), lm, loaded);
    std::printf("hidden: not built, a higher overlay has the same file so the game never loads it (rebuild with --all-files to build them)\n");
    std::printf("extra files not in the manifest: %zu\n", extra.size());
    for (size_t i = 0; i < extra.size() && i < 15; i++) std::printf("    %s\n", extra[i].c_str());
    std::printf("report: %s\n", S(report).c_str());
    return 0;
}
}  // namespace u3imp

namespace u3imp {
void recipe_list() {
    for (const Value &s : load_steps([](const std::string &l) { log(l); }))
        log(fmt("%-34s %-10s %-24s %s", val_s(s, "id").c_str(), val_s(s, "kind").c_str(), val_s(s, "status").c_str(), val_s(s, "title").c_str()));
}
}  // namespace u3imp

namespace u3imp {
// The server's part of an import (servers.cpp). Steps: the ones with a DATA2 term (DATA2_READS with files, or the whole
// folder), then every step that writes a file one of them writes (the edits of net.bin, modules.bin, menu.bin ... that
// follow dc-recipes), until none is added; never a copy-list step (PS3 / PS4 files as they are: a rerun copies the same
// bytes, and none of their files a later step left as it was), never a step whose DATA2 term is empty and never one of
// the PARTIAL steps, which take only a few of their files from DATA2: those files are in the part (present or not) and
// the step's record goes with them:
//   convert-actors-r3  its paks whose PS3 source (by name) a known server's data gives (actor33 of the packs its net18.bin
//                      lists, its actor list's paks: the 'am' rows' first source, actor-parts-7.psarc, among them) and
//                      its Lab art groups (jobs.tsv source 'labsrc'),
//   convert-levels-*   (port, r2, r3) its level paks whose PS3 source a known server's data gives (the map packs'
//                      updated level paks), the Lab level paks (archive 'labsrc') and the 'copy' rows made from them,
//   copy-ps3-vtex1     the files its list takes from a game-data pack (build/main/*-7.psarc: the Lab map pictures).
// The server's files come from the packs its net18.bin lists (dctools/serverdata.cpp, slicepak.cpp); a server without
// one has those rows built from the player's own PS3 files or left out (Lab), so its set records them that way. Files:
// what those steps recorded (relative to `out`), the PARTIAL steps' files above and everything in the steps' backup
// folders. Known servers: the data of every server set (servers/<id>/data2) and the folders of `actor_parts`.
const std::set<std::string> PARTIAL = {"copy-ps3-vtex1", "convert-levels-port", "convert-levels-r2", "convert-levels-r3", "convert-actors-r3"};

// a tools/fixes table (plan.tsv, jobs.tsv): the first line that is not a '# ' comment names the columns
std::vector<Row> read_table(const fs::path &path) {
    std::vector<Row> rows;
    if (!present(path)) return rows;
    std::vector<std::string> head;
    for (const std::string &l : split(text_crlf_to_lf(read_text(path)), '\n')) {
        if (strip(l).empty() || starts(l, "# ")) continue;
        const std::vector<std::string> c = split(l, '\t');
        if (head.empty()) {
            head = c;
            continue;
        }
        Row r;
        for (size_t k = 0; k < head.size() && k < c.size(); k++) r.f[head[k]] = c[k];
        rows.push_back(std::move(r));
    }
    return rows;
}

ServerPart server_part(const fs::path &out, const std::vector<fs::path> &actor_parts) {
    ServerPart sp;
    const std::vector<Value> steps = load_steps([](const std::string &) {});
    const State st(out);
    const Value &records = *st.d.get("steps");
    auto outputs = [&](const std::string &id) {
        std::vector<std::string> o;
        if (const Value *rec = records.get(id); rec && val_s(*rec, "status") == "ok")
            if (const Value *x = rec->get("outputs"))
                for (const auto &f : x->fields) o.push_back(f.first);
        return o;
    };
    std::set<std::string> in, files;
    std::vector<std::string> order;
    std::set<std::string> copies;   // copy-list steps: PS3 / PS4 files as they are (copy-ps3-vtex1's DATA2 rows: below)
    for (const Value &s : steps) {
        const std::string id = val_s(s, "id");
        const auto r = DATA2_READS.find(id);
        const auto needs = val_list(s, "needs");
        bool seed = r != DATA2_READS.end() ? !r->second.empty() : std::find(needs.begin(), needs.end(), "ps3_data2") != needs.end();
        for (const auto &x : val_list(s, "fingerprint_inputs")) seed = seed || starts(x, "data2/");
        if (PARTIAL.count(id)) seed = false;
        if (seed) in.insert(id);
        if (val_s(s, "kind") == "copy-list") copies.insert(id);
        order.push_back(id);
    }
    // a file a copy-list step made that no later step changed (its last recorded hash is the copy's) is the PS3 / PS4
    // file as it is, whichever step also records it (imports made before recipe 1.34.10: coop-voice-fort recorded every
    // speech stream)
    std::map<std::string, std::string> copied, last;
    auto hash_of = [](const Value &h) { return h.kind == Value::String ? h.s : std::string("-"); };
    for (const std::string &id : order)
        if (const Value *rec = records.get(id); rec && val_s(*rec, "status") == "ok")
            if (const Value *x = rec->get("outputs"))
                for (const auto &[f, h] : x->fields) {
                    last[f] = hash_of(h);
                    if (copies.count(id)) copied[f] = hash_of(h);
                }
    auto plain_copy = [&](const std::string &f) {
        const auto c = copied.find(f);
        return c != copied.end() && last[f] == c->second;
    };
    for (bool grew = true; grew;) {
        grew = false;
        for (const std::string &id : order)
            if (in.count(id))
                for (const auto &f : outputs(id)) if (!plain_copy(f)) grew |= files.insert(f).second;
        for (const std::string &id : order) {
            const auto r = DATA2_READS.find(id);
            if (in.count(id) || copies.count(id) || PARTIAL.count(id) || (r != DATA2_READS.end() && r->second.empty())) continue;
            for (const auto &f : outputs(id))
                if (files.count(f)) {
                    in.insert(id);
                    grew = true;
                    break;
                }
        }
    }
    for (const std::string &id : order)
        if (in.count(id)) sp.steps.push_back(id);
    // the level and actor paks every known server's data gives (by name, without ".pak")
    std::set<std::string> level_names, actor_names;
    {
        std::set<fs::path> usrdirs;
        for (const fs::path &a : actor_parts) usrdirs.insert(a.parent_path().parent_path().parent_path());   // build/main/x
        std::error_code ec;
        for (const auto &s : fs::directory_iterator(out.parent_path() / "servers", ec)) {
            std::error_code e2;
            for (const auto &d : fs::directory_iterator(s.path() / "data2", e2))
                if (is_file(d.path() / "USRDIR" / "net18.bin")) usrdirs.insert(d.path() / "USRDIR");
        }
        for (const fs::path &u : usrdirs) {
            for (const auto &[n, f] : u3::serverdata::paks(S(u), "build/main/pak23")) level_names.insert(n);
            for (const auto &[n, f] : u3::serverdata::paks(S(u), "build/main/actor33")) actor_names.insert(n);
        }
    }
    // the actors job's rows built from such a pak (its own name or the one its source names) and the Lab art groups
    bool actors = false;
    auto stem = [](const std::string &n) { return n.size() > 4 && n.compare(n.size() - 4, 4, ".pak") == 0 ? n.substr(0, n.size() - 4) : n; };
    for (const Row &r : read_tsv(tools_dir() / "fixes" / "actor33" / "jobs.tsv")) {
        const std::string &src = r.at("source");
        const size_t slash = src.find('/');
        const std::string other = slash == std::string::npos ? r.at("name") : src.substr(slash + 1);
        if (src == "labsrc" || actor_names.count(stem(r.at("name"))) || actor_names.count(stem(other))) {
            files.insert("work/" + r.at("#overlay") + "/u3data/build/main/actor33/ps4/" + r.at("name"));
            actors = true;
        }
    }
    if (actors) sp.steps.push_back("convert-actors-r3");
    // the level rows built from such a pak, and the Lab level paks (a 'copy' row takes its bytes from the row it names)
    {
        const std::vector<Row> plan = read_table(tools_dir() / "fixes" / "pak23-levels" / "plan.tsv");
        auto source_row = [&](const Row &r) -> const Row & {
            if (r.at("method") == "copy")
                for (const Row &s : plan)
                    if (s.at("overlay") == r.at("overlay") && s.at("name") == r.at("src") && s.at("method") != "copy") return s;
            return r;
        };
        std::set<std::string> fams;
        for (const Row &r : plan) {
            const Row &s = source_row(r);
            if (s.f.count("archive") && (s.at("archive") == "labsrc" || (s.at("archive") != "-" && level_names.count(s.at("src"))))) {
                files.insert("work/" + r.at("overlay") + "/u3data/build/main/pak23/ps4/" + r.at("name") + ".pak");
                fams.insert(r.at("family"));
            }
        }
        for (const char *f : {"port", "r2", "r3"})
            if (fams.count(f)) sp.steps.push_back(std::string("convert-levels-") + f);
    }
    // the files copy-ps3-vtex1 takes from a game-data pack (the Lab map pictures)
    {
        bool pics = false;
        for (const Value &s : steps)
            if (val_s(s, "id") == "copy-ps3-vtex1")
                for (const Row &r : read_tsv(recipe_dir() / "lists" / P(val_s(s, "list"))))
                    if (ends(r.at("archive"), "-7.psarc")) {
                        files.insert("work/" + r.at("overlay") + "/" + r.at("dest"));
                        pics = true;
                    }
        if (pics) sp.steps.push_back("copy-ps3-vtex1");
    }
    // the steps' own copies of the files they edit (work/backup-*, about 12 MB, not recorded as outputs): a step that runs
    // again for another server rewrites them
    std::error_code ec;
    for (const auto &d : fs::directory_iterator(out / "work", ec)) {
        std::error_code e2;
        if (!d.is_directory(e2) || !starts(S(d.path().filename()), "backup-")) continue;
        for (auto e = fs::recursive_directory_iterator(d.path(), e2); !e2 && e != fs::recursive_directory_iterator(); e.increment(e2)) {
            std::error_code e3;
            if (e->is_regular_file(e3)) files.insert(rel_of(e->path(), out));
        }
    }
    sp.files.assign(files.begin(), files.end());
    return sp;
}

// the step records of these steps as _recipe/state.json holds them (missing ones: null)
Value step_records(const fs::path &out, const std::vector<std::string> &ids) {
    const State st(out);
    Value v = Value::object();
    for (const std::string &id : ids) v.set(id, st.d.get("steps")->get(id) ? *st.d.get("steps")->get(id) : Value::null());
    return v;
}
// puts these records into _recipe/state.json (null: the record is removed)
void put_step_records(const fs::path &out, const Value &recs) {
    State st(out);
    for (const auto &[id, r] : recs.fields) {
        if (r.kind == Value::Null) st.d.get("steps")->remove(id);
        else st.d.get("steps")->set(id, r);
    }
    st.save();
}
}  // namespace u3imp

namespace u3imp {
// The server's game data that can change what the import makes: net18.bin, the EULA pages and the archives under
// build/ (not the player's own files a DATA2 folder also holds: profiles, cinema, users)
std::string server_data_digest(const fs::path &usrdir) {
    return data2_part(usrdir, {"net18.bin", "http-cache/*", "build/*"});
}
}  // namespace u3imp
