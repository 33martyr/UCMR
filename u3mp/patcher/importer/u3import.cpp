// importer/u3import.cpp: u3import.exe, Uncharted 3 multiplayer prepared on this PC from the player's own game copies.
// Run by the launcher (MULTIPLAYER tab -> Import) in the background; can also be run by hand:
//
//   u3import --ps4 <PS4 Collection folder> --ps3-u3 <folder> [--ps3-u3 <folder> ...] [--ps3-u2 <folder>]
//            --data <multiplayer data folder> --port <port root> [--ps3-elf <EBOOT.elf>] [--image-only] [--dns <IPv4>]
//            [--server-only [--no-check]]
//
//   --server-only: the server phase, no full import: the set of the server the DNS names (servers.hpp) is put in place,
//   made first when there is none or its game data changed (only the steps that read the server's data run again).
//   --no-check: that server's game data was checked since the launcher started (nothing is asked from it).
//
//   0. PS3 game data (BCES01670DATA2): the player's own, or with --dns downloaded by the online library
//      (online/u3_online.dll, --fetch-game-data)                  -> <data>/servers/<id>/data2/BCES01670DATA2/USRDIR
//      and the import's files that depend on it, kept per server  -> <data>/servers/<id>/out
//   1. multiplayer image (mpimage.cpp; every stage checked by sha256)   -> <data>/image/boot-linked.bin
//   2. overlays: the overlay recipe (recipe.cpp, steps in recipe/steps/ORDER.txt) on the PS3 / PS4 copies, continuing
//      after a failing step                                             -> <data>/recipe/work/overlay-{r3,r2,port,mp}
//   3. <data>/state.json: what was made, which steps failed; the launcher starts Uncharted 3 with it.
//
// Updates: when the shipped recipe differs from the one an import was made with (state.json recipe_id), the recipe runs
// again into <data>/recipe-next, which starts as a copy of the current files and step records (the caches in
// recipe/scratch move along): only the steps whose fingerprint changed run again, and the steps whose files they change.
// When it ends no worse than the import it replaces, the two folders are swapped (if the game holds the files open, the
// swap waits for the next run: <data>/recipe-next/.ready). The replaced folder is deleted after the swap (a part locked
// then is deleted at the next run), and an update that is not applied deletes <data>/recipe-next again (its caches go
// back to <data>/recipe/scratch). Without room for a second work folder, or with --in-place, the recipe runs on
// <data>/recipe itself.
//
// Existing files are always reused: an import that failed, was stopped, or has no state.json any more runs the recipe
// on <data>/recipe again (only the steps not done or changed run), and a data folder copied from another folder or PC
// gets its state.json paths rewritten to this folder (made_in) and is updated in place.
//
// Progress for the launcher: lines "@U3MP <json>". Nothing is written outside --data.
#include "mpimage.hpp"
#include "ps3keep.hpp"
#include "recipe.hpp"
#include "servers.hpp"
#include "u3fix.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <sys/stat.h>
#endif
#include "port.h"   // launcher-qt/native/port.h: replace, program and library names

#include <chrono>
#include <cstdio>
#include <functional>
#include <regex>
#include <map>
#include <thread>

using namespace u3imp;

namespace {

const std::vector<std::string> OVERLAYS = {"overlay-r3", "overlay-r2", "overlay-port", "overlay-mp"};   // first wins
// the decrypted PS3 1.19 EBOOT the reference tables were made from
const std::string PS3_ELF_SHA256 = "aac4faa63ab1387e8aaa0b8e9e80ee87ac4ae61e0b40292f7aa7401df7b3f50a";
const char *DATA2_ID = "BCES01670DATA2";   // <data>/servers/<id>/data2/BCES01670DATA2/USRDIR
// steps without which the overlays crash Uncharted 3 at boot (dc1 modules and their reserved sizes in modules.bin)
const std::vector<std::string> CRITICAL_STEPS = {"convert-dc1", "dc-recipes"};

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
void ev(const Value &v) { event(v); }
void lg(const std::string &s) { log(s); }
std::string join(const std::vector<std::string> &v, const std::string &sep) {
    std::string o;
    for (const auto &x : v) o += (o.empty() ? "" : sep) + x;
    return o;
}
std::string cut(const std::string &s, size_t n) { return s.size() > n ? s.substr(0, n) : s; }

struct Args {
    std::string ps4, ps4_update, ps3_u2, ps3_elf, speech_langs = "english", only, dns;
    std::vector<std::string> ps3_u3;
    fs::path data, port;
    bool image_only = false, in_place = false, keep_ps3 = false, keep_ps3_only = false, keep_ps3_off = false;
    bool server_only = false;   // --server-only: the server phase (activate or build this DNS's server set)
    bool no_check = false;      // --no-check: the server's game data was checked since the launcher started
    std::string server_data;    // --server-data-from <folder> (tests): a local game-data folder stands in for the download
};

// ------------------------------------------------------------------------------------------------ programs
std::vector<fs::path> bin_dirs(const fs::path &port) {
    // folders with the import's helper programs (ffmpeg, objdump): the launcher package's u3mp/bin first
    std::vector<fs::path> dirs;
    for (const fs::path &d : {port / "u3mp" / "bin", patcher_dir() / "bin"}) {
        if (!is_dir(d)) continue;
        dirs.push_back(d);
        std::vector<fs::path> sub;
        std::error_code ec;
        for (const auto &e : fs::directory_iterator(d, ec)) {
            std::error_code e2;
            if (e.is_directory(e2)) sub.push_back(e.path());
        }
        std::sort(sub.begin(), sub.end());
        dirs.insert(dirs.end(), sub.begin(), sub.end());
    }
    return dirs;
}

// The decrypted PS3 1.19 EBOOT.elf: the one given, else one in the PS3 folders, 4 levels deep: an .elf with the tested
// 1.19 hash (the EU, UK, US and Asia Game of the Year 1.19 EBOOTs decrypt to the same file), else an EBOOT.elf
std::string find_ps3_elf(const std::vector<std::string> &folders, const std::string &given) {
    if (!given.empty() && is_file(P(given))) return given;
    std::string best;
    for (const std::string &rs : folders) {
        const fs::path root = P(rs);
        if (!is_dir(root)) continue;
        for (int depth = 0; depth < 5; depth++) {
            std::function<void(const fs::path &, int)> walk;
            std::string found;
            walk = [&](const fs::path &d, int left) {
                std::error_code ec;
                for (const auto &e : fs::directory_iterator(d, ec)) {
                    if (!found.empty()) return;
                    std::error_code e2;
                    if (left > 0) {
                        if (e.is_directory(e2)) walk(e.path(), left - 1);
                        continue;
                    }
                    const std::string n = S(e.path().filename());
                    if (!ends(lower(n), ".elf") || !e.is_regular_file(e2)) continue;
#ifdef _WIN32
                    FILE *f = _wfopen(e.path().c_str(), L"rb");
#else
                    FILE *f = std::fopen(e.path().c_str(), "rb");
#endif
                    if (!f) continue;
                    char m[4] = {};
                    const size_t got = std::fread(m, 1, 4, f);
                    std::fclose(f);
                    if (got != 4 || std::memcmp(m, "\x7f" "ELF", 4) != 0) continue;
                    if (sha256_file(e.path()) == PS3_ELF_SHA256) {
                        found = S(e.path());
                        return;
                    }
                    if (lower(n) == "eboot.elf" && best.empty()) best = S(e.path());
                }
            };
            walk(root, depth);
            if (!found.empty()) return found;
        }
    }
    return best;
}

// ------------------------------------------------------------------------------------------------ game data
std::vector<std::string> data2_problems(const std::vector<std::string> &folders) {
    Inputs inp;
    std::vector<fs::path> f;
    for (const auto &x : folders) f.push_back(P(x));
    inp.add_ps3_u3(f);
    return full_import_problems(inp);
}

// the USRDIR of a usable game-data folder among these folders (the one the recipe would read), else empty
fs::path usable_data2(const std::vector<std::string> &folders) {
    Inputs inp;
    std::vector<fs::path> f;
    for (const auto &x : folders) f.push_back(P(x));
    inp.add_ps3_u3(f);
    const auto it = inp.ps3.find("data2");
    if (it == inp.ps3.end() || !full_import_problems(inp).empty()) return {};
    return it->second;
}

// The online library's game-data download (online/u3_online.dll: `--fetch-game-data <dns> <target> <EBOOT.elf>`) writes
// <target>/USRDIR/... as Uncharted 3 would when it goes online (where the files come from is the online library's
// business). Its progress lines: start, get <path> <got> <total>, file <path> <bytes>, note <path> <text>, fail <path>
// <text>, error <text>, done <files> <bytes> <failed>; exit 0 = complete. With same_as (a USRDIR) the program first
// compares that copy's net18.bin with the server's and, when they are the same, fetches nothing else and prints "same
// net18.bin" (*same set; issue 50: one small request instead of ~26 MB per import). Returns "" or what went wrong (no
// addresses: the program prints none, and the DNS value is not logged).
std::string fetch_data2(const std::string &dns, const std::string &ps3_elf, const fs::path &target, const fs::path &same_as = {},
                        bool *same = nullptr) {
    const fs::path lib = patcher_dir() / "online" / port::library_name("u3_online");
    if (!is_file(lib)) return "the online library is missing (" + S(lib) + ")";
    std::vector<std::string> fails;
    long long files = 0, done = 0;
    int rc;
    std::string why;
    try {
        std::vector<std::string> cmd = {"--fetch-game-data", dns, S(target), ps3_elf};
        if (!same_as.empty()) {
            cmd.push_back("--same-as");
            cmd.push_back(S(same_as));
        }
        rc = online_fetch(lib, cmd, [&](const std::string &raw) {
            const std::string line = strip(raw);
            const size_t sp = line.find(' ');
            const std::string kind = line.substr(0, sp), rest = sp == std::string::npos ? "" : line.substr(sp + 1);
            auto digits = [](const std::string &s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }); };
            if (kind == "get") {
                const std::vector<std::string> parts = split(rest, ' ');
                if (parts.size() == 3 && digits(parts[1]) && digits(parts[2])) {
                    const long long total = std::stoll(parts[2]) >> 20;
                    const std::string nm = parts[0].substr(parts[0].rfind('/') == std::string::npos ? 0 : parts[0].rfind('/') + 1);
                    ev(obj({{"phase", str("data2")},
                            {"status", str("running")},
                            {"note", str(fmt("Downloading the game data: %s, %lld%s MB", nm.c_str(), std::stoll(parts[1]) >> 20,
                                             total ? fmt(" of %lld", total).c_str() : ""))}}));
                }
            } else if (kind == "file") {
                const size_t k = rest.rfind(' ');
                const std::string path = k == std::string::npos ? "" : rest.substr(0, k), size = k == std::string::npos ? rest : rest.substr(k + 1);
                files++;
                done += digits(size) ? std::stoll(size) : 0;
                log("game data: downloaded " + path + " (" + size + " bytes)");
                ev(obj({{"phase", str("data2")}, {"status", str("running")}, {"note", str(fmt("Downloading the game data: %lld files, %lld MB", files, done >> 20))}}));
            } else if (kind == "fail" || kind == "error") {
                fails.push_back(rest);
                log("game data: " + line);
            } else if (kind == "same") {
                if (same) *same = true;
            } else if (kind == "note" || kind == "start" || kind == "done")
                log("game data: " + line);
        }, why);
    } catch (const std::exception &e) {
        return std::string("the game-data download failed (") + e.what() + ")";
    }
    if (rc == 0) return "";
    if (rc < 0) return why;
    const std::string f = cut(explain_fetch_fails(fails), 600);
    return f.empty() ? fmt("the game-data download ended with code %d", rc) : f;
}

// The game-data folder (net18.bin, the Lab maps, text, EULA pages: what Uncharted 3 writes to
// dev_hdd0/game/BCES01670DATA2 when it goes online in RPCS3). With a community server DNS (--dns: the "Set up
// multiplayer" DNS field, shared with the RPCN section) the online library downloads the server's current one at every
// import and update, as the game reads it each time it goes online, into that server's folder: every PC then converts the
// same version and gets the same net game order (an RPCS3 folder or an earlier download may hold an older one: issue
// 92). It goes to a new folder that replaces the old copy only when it is usable. Without a DNS, or when the download
// fails, the copy in that folder or the player's RPCS3 folder is used; a missing, incomplete or unknown one is
// reported by the recipe's input check, which tells the player what to do. Returns "" (the import goes on), or why
// there is no usable folder although a download was tried.
//
// Each server has its own folder, <data>/servers/<id>/data2 (servers.hpp), so another DNS never replaces the game data
// of the previous one. --no-check: the folder was checked against its server since the launcher started (no request).
// --server-data-from <folder> (tests): that folder stands in for the server's download (servers.cpp, copy_data2).
std::string copy_data2(const fs::path &from, const fs::path &target, const fs::path &same_as, bool *same);
void copytree(const fs::path &src, const fs::path &dst);
fs::path data2_in_use(const std::vector<std::string> &folders);

// the only problems are a net18.bin version this release does not know (full_import_problems' words)
bool only_unknown_net18(const std::vector<std::string> &problems) {
    if (problems.empty()) return false;
    for (const auto &p : problems)
        if (p.find("does not know") == std::string::npos) return false;
    return true;
}

// the known net18.bin versions on this PC a new layout can be adapted from (net18adapt.cpp known_net18_bases), with the
// player's RPCS3 game data when the recipe can use it
std::vector<fs::path> adapt_bases(const fs::path &data, const fs::path &own_usrdir, const std::vector<std::string> &ps3_u3) {
    return known_net18_bases(data, own_usrdir, usable_data2(ps3_u3));
}

// The player's game data in `from` (a USRDIR, e.g. RPCS3's) with a net18.bin version this release does not know, adapted
// in a copy that becomes this server's folder `own` (the player's folder is never written). Only net18.bin is copied to
// try; when it adapts, the files the recipe reads from the game data follow (build/, http-cache/: what
// server_data_digest covers). True when `own` now holds a folder the recipe can use.
bool adapt_copy(const fs::path &from, const fs::path &own, const std::vector<fs::path> &bases) {
    const fs::path fresh = P(S(own) + "-new"), nu = fresh / DATA2_ID / "USRDIR";
    std::error_code ec;
    fs::remove_all(fresh, ec);
    try {
        fs::create_directories(nu);
        fs::copy_file(from / "net18.bin", nu / "net18.bin");
        const std::string why = adapt_net18(nu, bases);
        if (!why.empty()) {
            log("game data: the net18.bin in " + S(from) + " could not be adapted on this PC (" + why + ")");
            fs::remove_all(fresh, ec);
            return false;
        }
        for (const char *d : {"build", "http-cache"})
            if (is_dir(from / d)) copytree(from / d, nu / d);
        if (!data2_problems({S(fresh)}).empty()) {
            fs::remove_all(fresh, ec);
            return false;
        }
        fs::remove_all(own / DATA2_ID, ec);
        fs::create_directories(own);
        fs::rename(fresh / DATA2_ID, own / DATA2_ID);
        fs::remove_all(fresh, ec);
        return true;
    } catch (const std::exception &e) {
        log(std::string("game data: the adapted copy could not be made: ") + e.what());
        fs::remove_all(fresh, ec);
        return false;
    }
}

std::string ensure_data2(Args &a, const fs::path &data, const std::string &ps3_elf) {
    const std::string dns = strip(a.dns);
    const fs::path own = servers::folder(data, servers::id_of(dns)) / "data2", usrdir = own / DATA2_ID / "USRDIR";
    std::string failed;   // why the download gave no usable folder
    if (!dns.empty() && a.no_check && present(usrdir / "net18.bin") && data2_problems({S(own)}).empty()) {
        a.ps3_u3.insert(a.ps3_u3.begin(), S(own));
        log("game data: this server's copy was checked since the launcher started: nothing asked");
        return "";
    }
    if (!dns.empty()) {
        log("game data: downloading the server's current game data through the community server DNS, as Uncharted 3 "
            "does when it goes online");
        ev(obj({{"phase", str("data2")}, {"status", str("running")}, {"note", str("Downloading the game data...")}}));
        const fs::path fresh = P(S(own) + "-new"), got = fresh / DATA2_ID / "USRDIR" / "net18.bin";
        std::error_code ec;
        fs::remove_all(fresh, ec);
        // the copy the import would read without a download: kept as it is when the server's net18.bin is the same
        // (its files and their times stay, so nothing is converted again for nothing)
        const bool own_ok = present(usrdir / "net18.bin") && data2_problems({S(own)}).empty();
        fs::path have = own_ok ? usrdir : usable_data2(a.ps3_u3);
        // no known game data on this PC, but this server's copy of a version this release does not know (kept below): not
        // downloaded again while the server still has the same net18.bin
        if (have.empty() && present(usrdir / "net18.bin") && only_unknown_net18(data2_problems({S(own)}))) have = usrdir;
        bool same = false;
        const std::string why = !a.server_data.empty() ? copy_data2(P(a.server_data), fresh / DATA2_ID, have, &same)
                                                       : fetch_data2(dns, ps3_elf, fresh / DATA2_ID, have, &same);
        const bool same_unknown = same && why.empty() && !own_ok && have == usrdir;
        if (same_unknown) {
            fs::remove_all(fresh, ec);
            log("game data: the server's net18.bin is still the one in " + S(usrdir) + ", a version this release does not know");
            // the copy on this PC is used below (adapted there when a known version is on this PC now)
        } else if (same && why.empty()) {
            fs::remove_all(fresh, ec);
            if (own_ok) a.ps3_u3.insert(a.ps3_u3.begin(), S(own));
            ev(obj({{"phase", str("data2")}, {"status", str("ok")}, {"note", str("Game data is current.")}}));
            log("game data: " + S(have) + " is the server's current game data (same net18.bin): nothing downloaded");
            return "";
        }
        if (!same_unknown) {
            std::vector<std::string> left =
                present(got) ? data2_problems({S(fresh)}) : std::vector<std::string>{"no net18.bin was downloaded"};
            // a net18.bin layout this release does not know yet: adapted on this PC from a known version that is here
            // (adapt_bases), when every byte the recipes read can be placed
            if (present(got) && only_unknown_net18(left)) {
                const std::string not_adapted = adapt_net18(got.parent_path(), adapt_bases(data, usrdir, a.ps3_u3));
                if (not_adapted.empty()) left = data2_problems({S(fresh)});
                else log("game data: the new net18.bin could not be adapted on this PC (" + not_adapted + ")");
            }
            // still a version this release does not know, and no known game data on this PC to use instead: the download
            // is kept as this server's copy all the same. The import then holds only the steps that depend on net18.bin
            // (recipe.cpp held_steps) and makes everything else from it.
            const bool keep_unknown = present(got) && only_unknown_net18(left) && !own_ok && usable_data2(a.ps3_u3).empty();
            if (present(got) && (left.empty() || keep_unknown)) {
                ec.clear();
                fs::remove_all(own / DATA2_ID, ec);
                fs::create_directories(own, ec);
                ec.clear();
                fs::rename(fresh / DATA2_ID, own / DATA2_ID, ec);
                if (!ec && present(usrdir / "net18.bin")) {
                    std::error_code e2;
                    fs::remove_all(fresh, e2);
                    a.ps3_u3.insert(a.ps3_u3.begin(), S(own));
                    ev(obj({{"phase", str("data2")},
                            {"status", str("ok")},
                            {"note", str(keep_unknown ? "Game data downloaded (a net18.bin version this release does not know)." : "Game data downloaded.")}}));
                    log("game data: downloaded to " + S(usrdir) + (why.empty() ? "" : " (but: " + why + ")") +
                        (keep_unknown ? "; a net18.bin version this release does not know: the steps that depend on it are held" : ""));
                    return "";
                }
                failed = "the download could not replace " + S(own / DATA2_ID) + (ec ? " (" + ec.message() + ")" : "");
            } else {
                std::vector<std::string> parts;
                if (!why.empty()) parts.push_back(why);
                parts.insert(parts.end(), left.begin(), left.end());
                failed = join(parts, " / ");
            }
            fs::remove_all(fresh, ec);
            ev(obj({{"phase", str("data2")}, {"status", str("failed")}, {"note", str(cut(failed, 300))}}));
            log("game data: the download gave no usable folder (" + cut(failed, 700) + "); using what is on this PC");
        }
    }
    if (present(usrdir / "net18.bin")) {
        std::vector<std::string> stale = data2_problems({S(own)});
        // a version this release does not know: adapted in place (this server's own copy) when a known version is on
        // this PC
        if (only_unknown_net18(stale)) {
            const std::string not_adapted = adapt_net18(usrdir, adapt_bases(data, usrdir, a.ps3_u3));
            if (not_adapted.empty()) stale = data2_problems({S(own)});
            else log("game data: the net18.bin in " + S(usrdir) + " could not be adapted on this PC (" + not_adapted + ")");
        }
        if (stale.empty()) {
            a.ps3_u3.insert(a.ps3_u3.begin(), S(own));   // downloaded earlier (or left by an earlier launcher version)
            log("game data: using the copy already on this PC (" + S(usrdir) + ")");
            return "";
        }
        // an earlier download the recipe cannot use (for example a net18.bin version it does not know)
        log("game data: the copy on this PC is not used yet: " + join(stale, " / "));
    }
    std::vector<std::string> problems = data2_problems(a.ps3_u3);
    if (problems.empty()) return "";
    if (only_unknown_net18(problems)) {
        // the player's RPCS3 game data holds a version this release does not know: adapted in a copy in this server's
        // folder (never in the player's own folder) when a known version is on this PC
        const fs::path rp = data2_in_use(a.ps3_u3);
        if (!rp.empty() && rp != usrdir && adapt_copy(rp, own, adapt_bases(data, usrdir, a.ps3_u3))) {
            a.ps3_u3.insert(a.ps3_u3.begin(), S(own));
            log("game data: using " + S(usrdir) + ", the RPCS3 game data adapted on this PC");
            return "";
        }
        // still unknown: this server's own copy (the newer one when there is a DNS) before the RPCS3 one; the import holds
        // the steps that depend on net18.bin
        if (present(usrdir / "net18.bin") && only_unknown_net18(data2_problems({S(own)}))) a.ps3_u3.insert(a.ps3_u3.begin(), S(own));
        problems = data2_problems(a.ps3_u3);
        log("game data: " + join(problems, " / ") + "; the steps that depend on net18.bin are held, everything else is imported");
        return "";
    }
    log("game data: " + join(problems, " / "));
    if (dns.empty()) return "";
    return "the game data download through the community server DNS did not give a usable folder (" + cut(failed, 700) +
           "). Check the DNS in \"Set up multiplayer\" and import again";
}

// ------------------------------------------------------------------------------------------------ staged updates
#ifndef _WIN32
// Linux: CopyFileW's counterpart, the file and its modification time
bool copy_file_time(const fs::path &src, const fs::path &dst) {
    std::error_code ec;
    if (!fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec)) return false;
    fs::last_write_time(dst, fs::last_write_time(src, ec), ec);
    return true;
}
// MoveFileExW(from, to, 0) whose result nobody checks
void rename_quietly(const fs::path &from, const fs::path &to) {
    std::error_code ec;
    fs::rename(from, to, ec);
}
#endif

// The drive and file number of a file that has more than one name (hard links); false for a file with one name
using FileId = std::pair<uint64_t, uint64_t>;
#ifdef _WIN32
bool linked_id(const fs::path &p, FileId &id) {
    const HANDLE h = CreateFileW(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS, nullptr);   // no read access: only its record
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION fi;
    const bool linked = GetFileInformationByHandle(h, &fi) && fi.nNumberOfLinks > 1;
    CloseHandle(h);
    if (linked) id = {fi.dwVolumeSerialNumber, (uint64_t(fi.nFileIndexHigh) << 32) | fi.nFileIndexLow};
    return linked;
}
#else
bool linked_id(const fs::path &p, FileId &id) {
    struct stat st;
    if (stat(p.c_str(), &st) != 0 || st.st_nlink < 2) return false;
    id = {uint64_t(st.st_dev), uint64_t(st.st_ino)};
    return true;
}
#endif

// shutil.copytree: files with their times. A file with several names in the tree (the speech lines that several languages
// share, see step_copy_list) is copied once and gets the same names in the copy (hard links), so the copy is no bigger.
void copytree_in(const fs::path &src, const fs::path &dst, std::map<FileId, fs::path> &copied) {
    fs::create_directories(dst);
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(src, ec)) {
        const fs::path d = dst / e.path().filename();
        std::error_code e2;
        if (e.is_directory(e2)) {
            copytree_in(e.path(), d, copied);
            continue;
        }
        FileId id;
        const bool linked = linked_id(e.path(), id);
        if (linked) {
            auto it = copied.find(id);
            if (it != copied.end()) {
                fs::create_hard_link(it->second, d, e2);
                if (!e2) continue;   // else (a drive without hard links) a copy
            }
        }
#ifdef _WIN32
        if (!CopyFileW(e.path().c_str(), d.c_str(), FALSE)) throw u3::Stop("cannot copy " + S(e.path()));
#else
        if (!copy_file_time(e.path(), d)) throw u3::Stop("cannot copy " + S(e.path()));
#endif
        if (linked) copied.emplace(id, d);
    }
}
void copytree(const fs::path &src, const fs::path &dst) {
    std::map<FileId, fs::path> copied;
    copytree_in(src, dst, copied);
}

// Tests: a game-data folder on this PC (holding USRDIR) as the server's download. Like the download with --same-as: the
// same net18.bin as same_as copies nothing.
std::string copy_data2(const fs::path &from, const fs::path &target, const fs::path &same_as, bool *same) {
    const fs::path n18 = from / "USRDIR" / "net18.bin";
    if (!is_file(n18)) return "the test game data has no USRDIR/net18.bin (" + S(from) + ")";
    if (!same_as.empty() && is_file(same_as / "net18.bin") && sha256_file(same_as / "net18.bin") == sha256_file(n18)) {
        log("game data: (test copy) same net18.bin");
        if (same) *same = true;
        return "";
    }
    log("game data: (test copy) copying the test game data instead of a download");
    copytree(from, target);
    return "";
}

// Earlier launchers kept one game-data folder, <data>/ps3-data2: it becomes the folder of the server the DNS names now
// ("local" without a DNS), as it was downloaded through it, so nothing is downloaded again.
void migrate_data2(const fs::path &data, const std::string &id) {
    const fs::path old = data / "ps3-data2" / DATA2_ID, own = servers::folder(data, id) / "data2" / DATA2_ID;
    if (!is_dir(old) || present(own)) return;
    std::error_code ec;
    fs::create_directories(own.parent_path(), ec);
    fs::rename(old, own, ec);
    if (ec) {
        log("game data: could not move " + S(old) + " to " + S(own) + " (" + ec.message() + ")");
        return;
    }
    fs::remove(data / "ps3-data2", ec);   // only when empty
    log("game data: the game data of this import is now server " + id + "'s (" + S(own) + ")");
}

double secs_since(std::chrono::steady_clock::time_point t0) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); }

// The work folder of a staged update: every file of the current import under a second name (a hard link: no copy, no
// space). Nothing writes into a file of the work folder: every writer (the copy-list steps, dctools write_file_replace
// and copy2) makes a new file and renames it over the name, so the current import keeps its files while the update
// replaces them in its own folder; the game opens its files so that this may happen while it runs. A file that cannot
// be linked (a drive without hard links) is copied.
void link_tree(const fs::path &src, const fs::path &dst, size_t &linked, size_t &copied) {
    fs::create_directories(dst);
    std::error_code ec;
    fs::directory_iterator it(src, ec);
    if (ec) throw u3::Stop("cannot list " + S(src) + ": " + ec.message());
    for (const auto &e : it) {
        const fs::path d = dst / e.path().filename();
        std::error_code e2;
        if (e.is_directory(e2)) {
            link_tree(e.path(), d, linked, copied);
            continue;
        }
        fs::create_hard_link(e.path(), d, e2);
        if (!e2) {
            linked++;
            continue;
        }
#ifdef _WIN32
        if (!CopyFileW(e.path().c_str(), d.c_str(), FALSE)) throw u3::Stop("cannot copy " + S(e.path()));
#else
        if (!copy_file_time(e.path(), d)) throw u3::Stop("cannot copy " + S(e.path()));
#endif
        copied++;
    }
}

// A staged update starts from the current import (work files, backups and the step records in _recipe/state.json), so
// the recipe reruns only the steps whose fingerprint changed and those whose files they change. The work folder is
// linked (link_tree) to work.seed first and renamed when complete; the step records (copied) come last: an interrupted
// start is made again, never used half.
bool seed_next(const fs::path &cur, const fs::path &nxt) {
    if (present(nxt / "_recipe") || !is_dir(cur / "work") || !present(cur / "_recipe" / "state.json")) return false;
    const fs::path seed = nxt / "work.seed";
    if (present(nxt / "work")) rmtree(nxt / "work");   // a start interrupted after the rename, before the records
    if (present(seed)) rmtree(seed);
    const auto t0 = std::chrono::steady_clock::now();
    log("update: linking the current files into " + S(nxt) + " so only the changed steps run again ...");
    size_t linked = 0, copied = 0;
    link_tree(cur / "work", seed, linked, copied);
    fs::rename(seed, nxt / "work");
    copytree(cur / "_recipe", nxt / "_recipe");
    log(fmt("update: %zu files linked, %zu copied (no hard links there), in %.0f s", linked, copied, secs_since(t0)));
    return true;
}

void remove_leftovers(const fs::path &data) {
    // old copies of the import that an earlier swap could not delete (files in use then): recipe-old-*
    std::vector<fs::path> olds;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(data, ec)) {
        std::error_code e2;
        if (starts(S(e.path().filename()), "recipe-old-") && e.is_directory(e2)) olds.push_back(e.path());
    }
    std::sort(olds.begin(), olds.end());
    for (const fs::path &old : olds) {
        const uint64_t size = tree_size(old);
        if (rmtree_retry(old)) log(fmt("removed an old copy of the import: %s (%.1f GB)", S(old.filename()).c_str(), size / 1e9));
        else log("could not remove the old copy " + S(old.filename()) + " yet (files in use); it is removed at the next run");
    }
}

bool try_swap(const fs::path &data) {
    // put a finished <data>/recipe-next in place of <data>/recipe; false while the files are in use (game running)
    const fs::path nxt = data / "recipe-next", cur = data / "recipe";
    if (!present(nxt / ".ready")) return false;
    const fs::path old = data / P(fmt("recipe-old-%lld", (long long)std::time(nullptr)));
#ifdef _WIN32
    if (present(cur) && !MoveFileExW(cur.c_str(), old.c_str(), 0)) {
        log(fmt("update ready, waiting to swap it in (files in use: [WinError %lu])", GetLastError()));
        return false;
    }
    if (!MoveFileExW(nxt.c_str(), cur.c_str(), 0)) {
        const DWORD e = GetLastError();
        MoveFileExW(old.c_str(), cur.c_str(), 0);   // put the playable import back
        log(fmt("update ready, waiting to swap it in ([WinError %lu])", e));
        return false;
    }
#else
    std::error_code moved;   // Linux renames folders with open files, so this only fails on a real problem
    if (present(cur)) fs::rename(cur, old, moved);
    if (moved) {
        log("update ready, waiting to swap it in (" + moved.message() + ")");
        return false;
    }
    fs::rename(nxt, cur, moved);
    if (moved) {
        std::error_code back;
        fs::rename(old, cur, back);   // put the playable import back
        log("update ready, waiting to swap it in (" + moved.message() + ")");
        return false;
    }
#endif
    std::error_code ec;
    fs::remove(cur / ".ready", ec);
    log("update swapped in: " + S(cur));
    remove_leftovers(data);   // the replaced copy (and any older one a locked file kept)
    return true;
}

// ------------------------------------------------------------------------------------------------ an import made elsewhere
// state.json names its files by full path (the image, the overlays, the kept PS3 files). A data folder copied from
// another PC or folder still names the old place, so the launcher finds no image or overlays there although the files
// are all here: those paths are made to name this folder, and the import reuses the files (the recipe's step records in
// recipe/_recipe/state.json name files relative to recipe/, so they hold wherever the folder is).
std::string path_text(const fs::path &p) {   // the folder's path without a trailing separator
    std::string s = S(p.lexically_normal());
    while (s.size() > 3 && (s.back() == '\\' || s.back() == '/')) s.pop_back();
    return s;
}
std::string path_key(const fs::path &p) { return lower(path_text(p)); }
fs::path made_in(const Value &s) {   // the data folder an import's state.json was written for, "" when it names no file
    if (const Value *im = s.get("image"))
        if (const Value *p = im->get("path"); p && p->kind == Value::String && !p->s.empty())
            return P(p->s).parent_path().parent_path();   // <data>\image\boot-linked.bin
    if (const Value *o = s.get("overlays"))
        for (const Value &x : o->items)
            if (x.kind == Value::String && !x.s.empty()) return P(x.s).parent_path().parent_path().parent_path();   // <data>\recipe\work\overlay-*
    return {};
}
void rebase(Value &v, const std::string &from, const std::string &to) {   // from: path_key of the old folder
    if (v.kind == Value::String) {
        const std::string low = lower(v.s);
        if (low.compare(0, from.size(), from) == 0 && (low.size() == from.size() || low[from.size()] == '\\' || low[from.size()] == '/'))
            v.s = to + v.s.substr(from.size());
    }
    for (auto &x : v.items) rebase(x, from, to);
    for (auto &f : v.fields) rebase(f.second, from, to);
}

void discard_next(const fs::path &data) {
    // an update that is not applied: delete <data>/recipe-next (a full copy of the import), keeping its caches
    const fs::path nxt = data / "recipe-next", cur = data / "recipe";
    if (!is_dir(nxt)) return;
#ifdef _WIN32
    if (is_dir(nxt / "scratch") && !present(cur / "scratch") && is_dir(cur)) MoveFileExW((nxt / "scratch").c_str(), (cur / "scratch").c_str(), 0);
#else
    if (is_dir(nxt / "scratch") && !present(cur / "scratch") && is_dir(cur)) rename_quietly(nxt / "scratch", cur / "scratch");
#endif
    const uint64_t size = tree_size(nxt);
    if (rmtree_retry(nxt)) log(fmt("update not applied: its copy %s was deleted (%.1f GB)", S(nxt.filename()).c_str(), size / 1e9));
    else log("update not applied: " + S(nxt.filename()) + " could not be deleted yet (files in use); it is reused or removed later");
}

// ------------------------------------------------------------------------------------------------ the PS4 update list
// The PS4 game as the recipe reads it. With update 1.02 in a folder of its own (--ps4-update) the recipe must read the
// updated files: every path a step uses under the game folder resolves with the update laid over it (u3::upath and
// u3::ps4_dir, dctools/fixlib.cpp), from the list of the update's files and folders made here (<data>/ps4-manifest.tsv,
// names only, made again at each run). Nothing is linked or copied: the folders can be on any drive or file system,
// and only the update (a few thousand names) is listed. Without an update folder there is no list: the steps read the
// game folder as it is.
fs::path ps4_manifest(const Args &a, const fs::path &data) {
    const fs::path manifest = data / "ps4-manifest.tsv";
    std::error_code ec;
    if (present(data / "ps4-view")) {   // the hard-link view of earlier versions (rmtree removes its junctions, never what they link)
        rmtree(data / "ps4-view");
        log("PS4 game: the hard-link view of an earlier version was removed");
    }
    fs::remove(data / "ps4-view.txt", ec);
    fs::remove(manifest, ec);
    if (a.ps4_update.empty()) return {};
    const fs::path update = P(a.ps4_update);
    std::string text = "U3PS4V3\nupdate\t" + S(update) + "\n";
    size_t files = 0;
    std::function<void(const fs::path &, const std::string &)> walk = [&](const fs::path &dir, const std::string &rel) {
        std::error_code e;
        for (fs::directory_iterator it(dir, e), end; !e && it != end; it.increment(e)) {
            const std::string r = rel.empty() ? S(it->path().filename()) : rel + "/" + S(it->path().filename());
            std::error_code e2;
            if (it->is_directory(e2)) {
                text += "D\t" + r + "\n";
                walk(it->path(), r);
            } else if (it->is_regular_file(e2)) {
                text += "F\t" + r + "\n";
                files++;
            }
        }
    };
    walk(update, "");
    write_text(manifest, text);
    log(fmt("PS4 game for the recipe: %s with update %s laid over it (%zu files of the update, listed in %s)", S(P(a.ps4)).c_str(),
            S(update).c_str(), files, S(manifest).c_str()));
    return manifest;
}

// ------------------------------------------------------------------------------------------------ the recipe run
struct StepInfo {
    long long n = 0;
    std::string title, status;
    std::optional<std::string> note;   // set by a result line, or when a step failed or found an input missing
};
struct RecipeResult {
    int exit = 0;
    std::vector<std::pair<std::string, StepInfo>> steps;
    std::vector<std::string> overlays, problems;
    std::string recipe_version;
    std::string hold;   // why steps were held (the recipe's "HOLD:" line: a net18.bin version this release does not know)
    StepInfo *get(const std::string &id) {
        for (auto &[k, s] : steps)
            if (k == id) return &s;
        return nullptr;
    }
    StepInfo &put(const std::string &id, StepInfo s) {
        if (StepInfo *x = get(id)) return *x = s;
        steps.push_back({id, s});
        return steps.back().second;
    }
};

RecipeResult run_recipe(const Args &a, const fs::path &data, const fs::path &ps4_elf, const std::string &ps3_elf, std::optional<fs::path> out_opt) {
    const fs::path out = out_opt ? *out_opt : data / "recipe";
    fs::create_directories(out);
    RecipeArgs ra;
    const fs::path manifest = ps4_manifest(a, data);
    ra.ps4 = a.ps4;   // the game folder; with an update, the steps resolve its paths through the list
    ra.ps4_update = a.ps4_update;
    ra.out = S(out);
    u3::ps4_view_set(P(a.ps4), manifest);   // the steps that run in this process (an empty list: none)
    ra.continue_on_error = true;
    ra.speech_langs = a.speech_langs;
    ra.ps3_u3 = a.ps3_u3;
    ra.only = a.only;
    if (!a.ps3_u2.empty()) ra.ps3_u2 = {a.ps3_u2};
    else ra.allow_missing_u2 = true;   // no step reads Uncharted 2 (recipe/RECIPE.md): optional here
    std::vector<fs::path> bins = bin_dirs(a.port);
    std::string path;
#ifdef _WIN32
    for (const auto &d : bins) path += S(d) + ";";
#else
    for (const auto &d : bins) path += S(d) + ":";
#endif
    if (const char *p = std::getenv("PATH")) path += p;
    ra.env.push_back({"PATH", path});
    if (!manifest.empty()) {   // the steps run as their own programs (u3fix.exe ...): the same list
        ra.env.push_back({"U3_PS4_ROOT", S(P(a.ps4))});
        ra.env.push_back({"U3_PS4_MANIFEST", S(manifest)});
    }
    if (!ps4_elf.empty()) ra.env.push_back({"RECIPE_PS4_ELF", S(ps4_elf)});
    if (!ps3_elf.empty()) {
        ra.env.push_back({"RECIPE_PS3_ELF", ps3_elf});
        ra.env.push_back({"U3_PS3_ELF", ps3_elf});
    }
#ifdef _WIN32
    const std::string ffmpeg = find_program(bins, "ffmpeg", {"C:\\msys64\\clang64\\bin\\ffmpeg.exe", "C:\\msys64\\ucrt64\\bin\\ffmpeg.exe"});
#else
    const std::string ffmpeg = find_program(bins, "ffmpeg");   // the package's, else the system's
#endif
    if (!ffmpeg.empty()) ra.env.push_back({"RECIPE_FFMPEG", ffmpeg});
    const std::string objdump = find_program(bins, "objdump");
    log("ffmpeg: " + (ffmpeg.empty() ? std::string("not found (EULA pages are written without it; banks with MP3 samples are skipped)") : ffmpeg));
    log("objdump: " + (objdump.empty() ? std::string("not found (the Havok tables step will report it)") : objdump));
    RecipeResult r;
    // the recipe's step lines: "[ n/N] id - title ..." (starts) or "[ n/N] id - title: <result>" (did not run)
    static const std::regex step_re(R"(^\[\s*(\d+)/(\d+)\] (\S+) - (.*)$)");
    static const std::regex result_re(R"(^(.*): ((?:skipped \(selection\)|SKIP, |NOT REPRODUCIBLE HERE|already |held, ).*)$)");
    std::string current;
    const auto t0 = std::chrono::steady_clock::now();
    auto on_line = [&](const std::string &line) {
        log(line);
        if (starts(line, "  PROBLEM: ")) r.problems.push_back(line.substr(11));
        if (starts(line, "  HOLD: ")) r.hold = line.substr(8);
        std::smatch m;
        if (std::regex_match(line, m, step_re)) {
            const long long n = std::stoll(m[1]), total = std::stoll(m[2]);
            const std::string sid = m[3], rest = m[4];
            std::smatch rm;
            const bool running = ends(rest, " ...");
            if (running || !std::regex_match(rest, rm, result_re)) {
                const std::string title = running ? rest.substr(0, rest.size() - 4) : rest;
                current = sid;
                r.put(sid, StepInfo{n, title, "running", std::nullopt});
                ev(obj({{"phase", str("recipe")}, {"step", num(n)}, {"total", num(total)}, {"id", str(sid)}, {"title", str(title)}, {"status", str("running")}}));
            } else {
                current.clear();
                const std::string title = rm[1], result = rm[2];
                const std::string status = starts(result, "already") ? "already"
                                           : starts(result, "skipped") ? "skipped"
                                           : starts(result, "held")    ? "held"
                                                                       : "unavailable";
                r.put(sid, StepInfo{n, title, status, cut(result, 300)});
                ev(obj({{"phase", str("recipe")},
                        {"step", num(n)},
                        {"total", num(total)},
                        {"id", str(sid)},
                        {"title", str(title)},
                        {"status", str(status)},
                        {"note", str(cut(result, 300))}}));
            }
            return;
        }
        const std::string s = strip(line);
        if (!current.empty() && starts(s, "ok ")) {
            r.get(current)->status = "ok";
            ev(obj({{"phase", str("recipe")}, {"id", str(current)}, {"status", str("ok")}, {"note", str(s)}}));
            current.clear();
        } else if (!current.empty() && starts(s, "SKIP, script found an input missing")) {
            // the step's program found an input missing (e.g. no decrypted EBOOT.elf): it runs again at the next import
            r.get(current)->status = "unavailable";
            r.get(current)->note = cut(s, 300);
            ev(obj({{"phase", str("recipe")}, {"id", str(current)}, {"status", str("unavailable")}, {"note", str(cut(s, 300))}}));
            current.clear();
        } else if (!current.empty() && starts(s, "FAILED")) {
            r.get(current)->status = "failed";
            r.get(current)->note = cut(s, 500);
            ev(obj({{"phase", str("recipe")}, {"id", str(current)}, {"status", str("failed")}, {"note", str(cut(s, 500))}}));
            current.clear();
        }
    };
    try {
        r.exit = rebuild_overlays(ra, on_line);
    } catch (const std::exception &e) {
        on_line(std::string("Error: ") + e.what());
        r.exit = 1;
    }
    log(fmt("recipe finished in %.0f s (exit %d)", secs_since(t0), r.exit));
    for (const auto &o : OVERLAYS)
        if (is_dir(out / "work" / P(o))) r.overlays.push_back(S(out / "work" / P(o)));
    r.recipe_version = recipe_version();
    return r;
}

Value steps_value(const RecipeResult &r) {
    Value v = Value::object();
    for (const auto &[id, s] : r.steps) {
        Value x = obj({{"n", num(s.n)}, {"title", str(s.title)}, {"status", str(s.status)}});
        if (s.note) x.set("note", str(*s.note));
        v.set(id, x);
    }
    return v;
}
Value strings(const std::vector<std::string> &v) {
    Value a;
    a.kind = Value::Array;
    for (const auto &x : v) a.items.push_back(str(x));
    return a;
}

std::string recipe_fingerprint();

// the recipe fingerprint of the installed files: recipe/CONTENT_ID (the release build writes it, so the launcher does
// not hash 1 500 files at every start), else computed
std::string shipped_id() {
    const fs::path cid = recipe_dir() / "CONTENT_ID";
    if (is_file(cid)) {
        const std::string v = strip(read_text(cid));
        if (v.size() == 64) return v;
    }
    return recipe_fingerprint();
}

// sha256 over recipe/ and tools/: relative path + NUL + sha256 of the content (text files with \n line ends, so a
// checkout with CRLF gives the release zip's value), folders and files sorted
std::string recipe_fingerprint() {
    Sha256 h;
    const fs::path pat = patcher_dir();
    for (const char *part : {"recipe", "tools"}) {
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
            for (const auto &f : files) {
                if (ends(f, ".pyc") || ends(f, ".orig") || f == "CONTENT_ID") continue;
                std::string b;
                try {
                    b = read_text(dp / P(f));
                } catch (const std::exception &) {
                    continue;
                }
                for (const char *x : {".py", ".sh", ".txt", ".json", ".tsv", ".md", ".cmd", ".c"})
                    if (ends(f, x)) {
                        std::string o;
                        for (size_t i = 0; i < b.size(); i++)
                            if (!(b[i] == '\r' && i + 1 < b.size() && b[i + 1] == '\n')) o += b[i];
                        b.swap(o);
                        break;
                    }
                std::string rel = S((dp / P(f)).lexically_relative(pat));
                for (char &c : rel)
                    if (c == '\\') c = '/';
                h.update(rel.data(), rel.size());
                h.update("", 1);
                const Bytes d = sha256_raw(b.data(), b.size());
                h.update(d.data(), d.size());
            }
            for (const auto &d : dirs) walk(dp / P(d));
        };
        walk(pat / part);
    }
    return h.hex();
}

// ------------------------------------------------------------------------------------------------ server sets
// The import's server part (recipe.cpp server_part: the files that depend on the community server's game data, with
// their step records) is kept per server in <data>/servers/<id> (servers.hpp). A full import keeps the set of the
// server it was made for; --server-only puts another server's set in place, or builds it first: that server's game
// data, then the recipe on the import itself, where only the steps whose inputs differ run again (seconds; never the
// level steps, which read no server file), then its set.

// the game data (USRDIR) the recipe reads among these folders ("" none)
fs::path data2_in_use(const std::vector<std::string> &folders) {
    Inputs inp;
    std::vector<fs::path> f;
    for (const auto &x : folders) f.push_back(P(x));
    inp.add_ps3_u3(f);
    const auto it = inp.ps3.find("data2");
    return it == inp.ps3.end() ? fs::path() : it->second;
}

// every known server's actor-parts-7.psarc (the 'am' actor paks it holds can differ between servers), this one's first
std::vector<fs::path> known_actor_parts(const fs::path &data, const fs::path &usrdir) {
    std::vector<fs::path> v;
    const fs::path rel = fs::path("build") / "main" / "actor-parts-7.psarc";
    if (!usrdir.empty() && is_file(usrdir / rel)) v.push_back(usrdir / rel);
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(data / "servers", ec)) {
        const fs::path p = e.path() / "data2" / DATA2_ID / "USRDIR" / rel;
        if (is_file(p) && std::find(v.begin(), v.end(), p) == v.end()) v.push_back(p);
    }
    return v;
}

// a set fits the import when it was made for its recipe, from this game data, and holds every file of the server part
bool set_fits(const std::optional<servers::Set> &s, const std::string &recipe_id, const std::string &digest, const ServerPart &part,
              std::string &why) {
    if (!s) why = "no set yet";
    else if (s->recipe != recipe_id) why = "made for another recipe";
    else if (s->data != digest) why = "the server's game data changed";
    else
        for (const std::string &f : part.files)
            if (!s->has(f)) {
                why = "it lacks " + f;
                break;
            }
    return why.empty();
}

// the set's files and step records into the import
void activate(const fs::path &data, const servers::Set &s) {
    servers::activate(data, data / "recipe", s, [&](const Value &recs) { put_step_records(data / "recipe", recs); });
}

// the set of the import as it is now (made from the game data in usrdir), when no set is in place yet
servers::Set capture_now(const fs::path &data, const std::string &id, const std::string &recipe_id, const fs::path &usrdir) {
    const ServerPart part = server_part(data / "recipe", known_actor_parts(data, usrdir));
    servers::Set s = servers::capture(data, id, data / "recipe", part.files, recipe_id, server_data_digest(usrdir), step_records(data / "recipe", part.steps));
    servers::set_active(data, id, "active");
    log(fmt("server set %s kept: %zu files of %zu steps", id.c_str(), s.files.size(), part.steps.size()));
    return s;
}

// u3import --server-only (the launcher: before the game starts, when the DNS changed, once per launcher start): the
// set of the server the DNS names in place. Exit 0: in place; 1: failed (the import keeps the set it had); 3: no
// import yet or an update of the import is due (the launcher runs the import instead).
int server_main(Args a) {
    const fs::path data = fs::absolute(a.data).lexically_normal();
    const fs::path state_file = data / "state.json";
    Value state = Value::object();
    if (auto v = try_json(state_file); v && v->is_object()) state = *v;
    auto st = [&](const char *k) {
        const Value *v = state.get(k);
        return v && v->kind == Value::String ? v->s : std::string();
    };
    const std::string id = servers::id_of(a.dns), recipe_id = st("recipe_id");
    auto done = [&](const std::string &status, const std::string &note) {
        if (status == "ok") {
            state.set("server", str(id));
            // the known net18.bin the set was made from: a base a later layout change is adapted from
            if (const fs::path u = data2_in_use(a.ps3_u3); !u.empty() && data2_problems(a.ps3_u3).empty()) remember_net18(known_net18_store(data), u);
        }
        state.set("server_note", str(note));
        write_text(state_file, dump_indent1(state));
        ev(obj({{"phase", str("server")}, {"status", str(status)}, {"id", str(id)}, {"note", str(note)}}));
        log("server phase: " + status + ": " + note);
        return status == "ok" ? 0 : status == "later" ? 3 : 1;
    };
    if (st("status") != "imported" && st("status") != "partial") return done("later", "no finished import yet");
    if (recipe_id != shipped_id() || present(data / "recipe-next"))
        return done("later", "an update of the import is due first: the import runs it");
    ev(obj({{"phase", str("server")}, {"status", str("running")}, {"id", str(id)}, {"note", str("Server data " + id + ": checking...")}}));
    // the PS3 folders as the import takes them (the kept PS3 files after the player's own)
    std::vector<std::string> own_ps3;
    for (const auto &f : a.ps3_u3)
        if (is_dir(P(f))) own_ps3.push_back(f);
    a.ps3_u3 = own_ps3;
    for (const fs::path &k : ps3keep_roots(data))
        if (std::find(own_ps3.begin(), own_ps3.end(), S(k)) == own_ps3.end()) a.ps3_u3.push_back(S(k));
    const std::string ps3_elf = find_ps3_elf(a.ps3_u3, a.ps3_elf);
    if (ps3_elf.empty()) return done("failed", "no decrypted PS3 1.19 EBOOT.elf");
    const fs::path out = data / "recipe";
    // an import of an earlier launcher has no set: its files are the set of the game data it was made from (its
    // ps3-data2 folder, now this server's, or the player's own)
    migrate_data2(data, id);
    servers::Active act = servers::active(data);
    if (act.id.empty()) {
        std::vector<std::string> folders = a.ps3_u3;
        const fs::path mine = servers::folder(data, id) / "data2";
        if (is_dir(mine / DATA2_ID)) folders.insert(folders.begin(), S(mine));
        if (const fs::path used = data2_in_use(folders); !used.empty()) {
            // first the recipe on that same data: it reruns nothing and carries the step records of the earlier importer
            // over to this one's fingerprints (FP_VERSION 3), so the set of another server later reruns only what its
            // data changes (an earlier record compared with other data would rerun every step that needs DATA2)
            Args same = a;
            same.ps3_u3 = folders;
            const RecipeResult r0 = run_recipe(same, data, data / "tools" / "u3_ps4.elf", ps3_elf, std::nullopt);
            if (r0.exit == 2) return done("failed", "the import's own game data could not be read (" + join(r0.problems, " / ") + ")");
            capture_now(data, id, recipe_id, used);
            act = servers::active(data);
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    const std::string pending = ensure_data2(a, data, ps3_elf);
    log(fmt("timing: server game data %.1f s", secs_since(t0)));
    const fs::path usrdir = data2_in_use(a.ps3_u3);
    if (usrdir.empty() || !data2_problems(a.ps3_u3).empty())
        return done("failed", pending.empty() ? "no usable game data for this server (" + join(data2_problems(a.ps3_u3), " / ") + ")" : pending);
    const std::string digest = server_data_digest(usrdir);
    const ServerPart part = server_part(out, known_actor_parts(data, usrdir));
    log(fmt("timing: server part %.1f s", secs_since(t0)));
    const std::optional<servers::Set> have = servers::load(data, id);
    std::string why;
    if (set_fits(have, recipe_id, digest, part, why)) {
        if (act.id == id && act.state == "active") return done("ok", "server set " + id + " is in place");
        try {
            activate(data, *have);
        } catch (const std::exception &e) {
            return done("failed", std::string("the server set could not be put in place: ") + e.what());
        }
        return done("ok", fmt("server set %s put in place in %.1f s", id.c_str(), secs_since(t0)));
    }
    log("server phase: the set of " + id + " is made now (" + why + ")");
    ev(obj({{"phase", str("server")}, {"status", str("running")}, {"id", str(id)}, {"note", str("Server data " + id + ": converting...")}}));
    // the recipe on the import itself: only the steps whose inputs differ run again
    const servers::Build b = servers::build_begin(data, out, out / "work", id, part.files);
    const RecipeResult r = run_recipe(a, data, data / "tools" / "u3_ps4.elf", ps3_elf, std::nullopt);
    std::vector<std::string> failed;
    for (const auto &[sid, s] : r.steps)
        if (s.status == "failed") failed.push_back(sid);
    bool crit = r.exit == 2;
    for (const auto &c : CRITICAL_STEPS) crit = crit || std::find(failed.begin(), failed.end(), c) != failed.end();
    if (crit) {
        // the import would not start with this server's game data: the previous set goes back
        if (const auto prev = b.prev.empty() ? std::nullopt : servers::load(data, b.prev)) activate(data, *prev);
        return done("failed", "the recipe failed for this server's game data (" + (failed.empty() ? std::string("inputs") : join(failed, ", ")) + ")");
    }
    const ServerPart now = server_part(out, known_actor_parts(data, usrdir));
    std::vector<std::string> files = now.files, steps = now.steps;
    files.insert(files.end(), part.files.begin(), part.files.end());
    for (const auto &s : part.steps)
        if (std::find(steps.begin(), steps.end(), s) == steps.end()) steps.push_back(s);
    servers::build_end(data, out, id, b, files, recipe_id, digest, step_records(out, steps));
    state.set("failed", strings(failed));
    return done("ok", fmt("server set %s made in %.1f s%s", id.c_str(), secs_since(t0), failed.empty() ? "" : " (some steps failed)"));
}


// ------------------------------------------------------------------------------------------------ main
int import_main(Args a) {
    std::error_code ec;
    const fs::path data = fs::absolute(a.data).lexically_normal();
    fs::create_directories(data);
    const fs::path state_file = data / "state.json";
    Value old = Value::object();
    if (auto v = try_json(state_file); v && v->is_object()) old = *v;
    // an import copied here from another folder or PC: its paths now name this folder (see made_in)
    const fs::path was = made_in(old);
    const bool moved = !was.empty() && path_key(was) != path_key(data);
    if (moved) {
        log("this import was made in " + S(was) + ": its files are reused here, state.json now names " + S(data));
        rebase(old, path_key(was), path_text(data));
    }
    std::vector<std::string> own_ps3;   // the player's PS3 folders that still exist
    for (const auto &f : a.ps3_u3)
        if (is_dir(P(f))) own_ps3.push_back(f);
    std::vector<fs::path> own_paths;
    for (const auto &f : own_ps3) own_paths.push_back(P(f));
    auto save = [&](const Value &v) { write_text(state_file, dump_indent1(v)); };
    if (a.keep_ps3_off || a.keep_ps3_only) {
        if (a.keep_ps3_off) {
            ps3keep_drop(data, lg);
            old.remove("ps3_kept");
        } else
            old.set("ps3_kept", ps3keep_keep(data, own_paths, find_ps3_elf(own_ps3, a.ps3_elf), lg, ev));
        save(old);
        return a.keep_ps3_off || (old.get("ps3_kept")->get("complete") && old.get("ps3_kept")->get("complete")->truthy()) ? 0 : 1;
    }
    // the kept PS3 files come after the player's own folders: those win while they exist; once they are deleted the
    // import reads the kept copy
    a.ps3_u3 = own_ps3;
    for (const fs::path &k : ps3keep_roots(data))
        if (std::find(own_ps3.begin(), own_ps3.end(), S(k)) == own_ps3.end()) a.ps3_u3.push_back(S(k));
    if (a.ps3_u3.size() > own_ps3.size()) log("PS3 files: using the kept copy in " + S(data / "ps3-kept") + " after your PS3 folders");
    {
        std::vector<fs::path> rec = own_paths;
        if (!a.ps3_elf.empty() && is_file(P(a.ps3_elf))) rec.push_back(fs::absolute(P(a.ps3_elf)).parent_path());
        ps3keep_record(rec, data);
    }
    Value state = old;
    state.set("status", str("running"));
#ifdef _WIN32
    state.set("pid", num((long long)GetCurrentProcessId()));
#else
    state.set("pid", num((long long)port::process_id()));
#endif
    state.set("started", str(now_text()));
    state.set("inputs", obj({{"ps4", str(a.ps4)}, {"ps3_u3", strings(a.ps3_u3)}, {"ps3_u2", str(a.ps3_u2)}}));
    state.remove("error");
    state.remove("staging");   // left by a run stopped part-way; set again below when this run stages an update
    save(state);
    remove_leftovers(data);
    auto old_s = [&](const char *k) {
        const Value *v = old.get(k);
        return v && v->kind == Value::String ? v->s : std::string();
    };
    // a run whose recipe result is now the import (not an update left waiting or not applied): the set of the server
    // whose game data it read is kept (servers.hpp)
    bool keep_set = false;
    // steps held for a net18.bin version this release does not know: the files of the server part are partly the last
    // import's, so no set is kept for this game data (the set in place stays), and its net18.bin is not remembered
    bool held_any = false;
    std::string set_recipe;
    const std::string server_id = servers::id_of(a.dns);
    auto finish = [&](const std::string &status, std::initializer_list<std::pair<std::string, Value>> kw = {}) {
        if (a.keep_ps3 && (status == "imported" || status == "partial") && a.only.empty() && !a.image_only) {
            try {
                state.set("ps3_kept", ps3keep_keep(data, own_paths, find_ps3_elf(own_ps3, a.ps3_elf), lg, ev));
            } catch (const std::exception &e) {   // the import itself is done; reported
                Value st = ps3keep_manifest(data).get("state") ? *ps3keep_manifest(data).get("state") : Value::object();
                st.set("error", str(std::string("Error: ") + e.what()));
                state.set("ps3_kept", st);
                log("PS3 files: could not keep them: Error: " + std::string(e.what()));
            }
        }
        for (const auto &[k, v] : kw) state.set(k, v);
        if (keep_set && !held_any && (status == "imported" || status == "partial") && a.only.empty() && !a.image_only) {
            try {
                const fs::path used = data2_in_use(a.ps3_u3);
                if (!used.empty()) {
                    // a known version (or one adapted on this PC): the base a later layout change is adapted from
                    if (data2_problems(a.ps3_u3).empty()) remember_net18(known_net18_store(data), used);
                    capture_now(data, server_id, set_recipe, used);
                    state.set("server", str(server_id));
                }
            } catch (const std::exception &e) {
                log(std::string("server set: not kept: ") + e.what());
            }
        }
        state.set("status", str(status));
        state.set("last_status", str(status));   // stays when a later run is stopped part-way (status "running")
        state.set("finished", str(now_text()));
        save(state);
        const Value *e = state.get("error");
        ev(obj({{"phase", str("done")}, {"status", str(status)}, {"error", str(e && e->kind == Value::String ? e->s : "")}}));
        return status == "imported" || status == "partial" ? 0 : 1;
    };
    // the status the import had when its last run finished: a staged update stopped part-way (cancelled, the PC switched
    // off) left "running" behind, but it built only in <data>/recipe-next, so the import itself is as that run found it
    const bool interrupted = old_s("status") == "running";
    const std::string old_status = interrupted && old.get("staging") ? old_s("last_status") : old_s("status");
    const bool old_ok = old_status == "imported" || old_status == "partial";

    // 1. the multiplayer image (seconds): a mismatching game or port version is reported before the long part
    ev(obj({{"phase", str("image")}, {"status", str("running")}}));
    const fs::path ps4_elf = data / "tools" / "u3_ps4.elf";
    Value image;
    auto t_phase = std::chrono::steady_clock::now();   // "timing:" lines in import.log: where a slow import spends its time
    try {
        // the helper's online profile keys come from the player's own decrypted 1.19 EBOOT.elf
        image = build_image(patcher_dir(), P(a.ps4), data / "image", lg, ps4_elf, a.ps4_update.empty() ? std::nullopt : std::optional<fs::path>(P(a.ps4_update)),
                            find_ps3_elf(a.ps3_u3, a.ps3_elf));
    } catch (const KeysMissing &e) {
        log(std::string("ERROR: ") + e.what());
        if (old_ok)   // an update of a working import: not applied, the current image stays
            return finish(old_status, {{"error", str(std::string("Update not applied: ") + e.what())}, {"failed_at", str("image")}});
        return finish("failed", {{"error", str(std::string("Multiplayer image: ") + e.what())}, {"failed_at", str("image")}});
    } catch (const std::exception &e) {
        log(std::string("ERROR: ") + e.what());
        return finish("failed", {{"error", str(std::string("Multiplayer image: ") + e.what())}, {"failed_at", str("image")}});
    }
    log(fmt("timing: image %.1f s", secs_since(t_phase)));
    state.set("image", image);
    ev(obj({{"phase", str("image")}, {"status", str("ok")}, {"sha256", *image.get("sha256")}, {"version", *image.get("version")}}));
    if (a.image_only) return finish(old_ok ? old_status : "image-only");

    // 2. overlays
    if (a.ps3_u3.empty()) return finish("failed", {{"error", str("No PS3 Uncharted 3 folder given")}, {"failed_at", str("inputs")}});
    const std::string ps3_elf = find_ps3_elf(a.ps3_u3, a.ps3_elf);
    if (!ps3_elf.empty())
        log("PS3 1.19 EBOOT.elf: " + ps3_elf + (sha256_file(P(ps3_elf)) == PS3_ELF_SHA256 ? "" : " (differs from the tested 1.19 EBOOT.elf)"));
    else {
        // required: no import without the decrypted EBOOT.elf
        const std::string why = "No decrypted PS3 1.19 EBOOT.elf of your own copy of the game: choose it on the Multiplayer tab, then import again";
        log("ERROR: " + why);
        if (old_ok) return finish(old_status, {{"error", str("Update not applied: " + why)}, {"failed_at", str("inputs")}});
        return finish("failed", {{"error", str(why)}, {"failed_at", str("inputs")}});
    }
    t_phase = std::chrono::steady_clock::now();
    if (a.only.empty()) migrate_data2(data, server_id);
    const std::string data2_pending = a.only.empty() ? ensure_data2(a, data, ps3_elf) : "";
    if (a.only.empty()) log(fmt("timing: game-data %.1f s", secs_since(t_phase)));
    if (!data2_pending.empty()) log("game data: " + data2_pending);
    state.set("data2_pending", str(data2_pending));   // why the game-data download failed ("" = no download or it worked)
    ev(obj({{"phase", str("recipe")}, {"status", str("running")}}));
    const std::string recipe_id = shipped_id();   // the recipe this run applies (the launcher updates when it changes)
    set_recipe = recipe_id;
    const fs::path nxt = data / "recipe-next";
    if (present(nxt / ".stopped") || (interrupted && is_dir(nxt) && !present(nxt / ".ready"))) {
        // the launcher stopped this update to install its own update first (or it was cancelled or cut off): the
        // half-built copy may hold a file a step was rewriting in place, so it is not reused; the caches go back to the
        // import
        log(present(nxt / ".stopped") ? "update: the last update was stopped for a launcher update; it starts again from the current files"
                                       : "update: the last update was stopped part-way; it starts again from the current files");
        discard_next(data);
        state.remove("next");
        state.remove("staging");
    }
    std::optional<Value> pending;
    if (const Value *p = state.get("next")) pending = *p;
    state.remove("next");
    if (pending && pending->is_object() && present(nxt / ".ready")) {
        // an update finished earlier but could not be swapped in (the game had the files open)
        const Value *pr = pending->get("recipe_id");
        const std::string prid = pr && pr->kind == Value::String ? pr->s : "";
        if (prid == recipe_id && try_swap(data)) {
            for (const auto &[k, v] : pending->fields) state.set(k, v);
            keep_set = true;
            const Value *ph = pending->get("held");
            held_any = ph && !ph->items.empty();
            const Value *st = pending->get("status");
            return finish(st && st->kind == Value::String ? st->s : "imported");
        }
        if (prid != recipe_id) fs::remove(nxt / ".ready", ec);   // a newer recipe: build again
    }
    // a finished update of this recipe whose record is not in state.json (state.json lost or copied in without it): it
    // passed the "no worse" check when .ready was written, so it is swapped in, not deleted; the recipe below then
    // finds its steps done and records them
    bool swapped = false;
    if (!pending && is_file(nxt / ".ready") && strip(read_text(nxt / ".ready")) == recipe_id && try_swap(data)) {
        log("update: a finished update of this recipe was waiting in " + S(nxt) + ": swapped in");
        swapped = true;
    }
    // An import brought from another folder is updated in place: the launcher could not use it here yet, so a second
    // copy that keeps it playable meanwhile would only cost time and space
    bool staged = a.only.empty() && !a.in_place && !moved && !swapped && old_ok && !old_s("recipe_id").empty() && old_s("recipe_id") != recipe_id &&
                  is_dir(data / "recipe" / "work");
    if (staged) {
        const uint64_t free = fs::space(data, ec).available;
        const double need = double(tree_size(data / "recipe" / "work")) * 1.1 + 2e9;
        if (!present(nxt) && double(free) < need) {
            log(fmt("update: %.1f GB free, %.1f GB needed for a second work folder: updating in place", free / 1e9, need / 1e9));
            staged = false;
        }
    }
    // a copy of the import left from an earlier update that this run does not continue (it runs on <data>/recipe
    // itself, or no update is due any more): deleted, its caches go back to the import
    if (!staged && a.only.empty() && is_dir(nxt)) discard_next(data);
    if (staged) {
        log("update: the recipe changed since this import (" + old_s("recipe_id").substr(0, 12) + " -> " + recipe_id.substr(0, 12) + "): rebuilding into " + S(nxt) +
            "; the current files stay playable until it is swapped in");
        fs::create_directories(nxt);
        if (is_dir(data / "recipe" / "scratch") && !present(nxt / "scratch"))
#ifdef _WIN32
            MoveFileExW((data / "recipe" / "scratch").c_str(), (nxt / "scratch").c_str(), 0);   // caches: PS3 extracts, converter trees
#else
            rename_quietly(data / "recipe" / "scratch", nxt / "scratch");   // caches: PS3 extracts, converter trees
#endif
        seed_next(data / "recipe", nxt);
        state.set("staging", str(recipe_id));   // the launcher lets the game run on the current files meanwhile
        save(state);
    }
    state.remove("update_failed_for");
    t_phase = std::chrono::steady_clock::now();
    RecipeResult r = run_recipe(a, data, ps4_elf, ps3_elf, staged ? std::optional<fs::path>(nxt) : std::nullopt);
    log(fmt("timing: recipe %.1f s", secs_since(t_phase)));
    std::vector<std::string> failed, unavailable;
    for (const auto &[sid, s] : r.steps)
        if (s.status == "failed") failed.push_back(sid);
    // steps that could not run here (an input missing, or not reproducible yet): their files are missing too
    for (const auto &[sid, s] : r.steps)
        if (s.status == "unavailable") unavailable.push_back(sid);
    // "NOT REPRODUCIBLE HERE" steps can run on no PC yet: listed, but an import that has only those is complete; a step
    // whose own program found an input missing is not counted (the steps that need its result fail and are counted)
    if (a.only.empty())
        for (const auto &sid : unavailable) {
            const std::string note = r.get(sid)->note.value_or("");
            if (!starts(note, "NOT REPRODUCIBLE") && !starts(note, "SKIP, script found")) failed.push_back(sid);
        }
    auto first_failed = [&]() {
        std::string best;
        long long bn = 0;
        for (const auto &f : failed)
            if (best.empty() || r.get(f)->n < bn) {
                best = f;
                bn = r.get(f)->n;
            }
        return best;
    };
    const Value *of = old.get("failed");
    const size_t old_failed = of ? of->items.size() : 0;
    // Steps held because the server's net18.bin is a version this release does not know (recipe.cpp held_steps): they
    // kept the files of the last run, and run again once a known version is there. "Not built yet": a held step that had
    // no files to keep (a first import); without convert-dc1 / dc-recipes the multiplayer files would not start.
    std::vector<std::string> held, not_built, crit_held;
    for (const auto &[sid, s] : r.steps)
        if (s.status == "held") {
            held.push_back(sid);
            if (starts(s.note.value_or(""), "held, not built yet")) not_built.push_back(sid);
        }
    for (const auto &c : CRITICAL_STEPS)
        if (std::find(not_built.begin(), not_built.end(), c) != not_built.end()) crit_held.push_back(c);
    held_any = !held.empty();
    std::string held_note;
    if (!held.empty()) {
        const size_t k = r.hold.find("sha256 ");
        const std::string sha = k == std::string::npos ? "" : r.hold.substr(k + 7, 64);
        held_note = not_built.empty()
                        ? fmt("The server's game data has a net18.bin version this release does not know%s: the multiplayer menus and modes "
                              "that depend on it (%zu step(s)) were kept from the last import, everything else was updated. They are made "
                              "again once the version is known (a launcher update, or report the hash).",
                              sha.empty() ? "" : (" (sha256 " + sha + ")").c_str(), held.size())
                        : fmt("The server's game data has a net18.bin version this release does not know%s: %zu step(s) that depend on it "
                              "could not be built (%s); everything else was imported. They are made once the version is known (a launcher "
                              "update, or report the hash).",
                              sha.empty() ? "" : (" (sha256 " + sha + ")").c_str(), not_built.size(), join(not_built, ", ").c_str());
        log("held: " + join(held, ", ") + (not_built.empty() ? "" : " (not built yet: " + join(not_built, ", ") + ")"));
        log("held: " + held_note);
    }
    auto import_status = [&]() { return failed.empty() && not_built.empty() ? "imported" : "partial"; };
    if (staged) {
        state.remove("staging");
        bool crit = !crit_held.empty();
        for (const auto &c : CRITICAL_STEPS) crit = crit || std::find(failed.begin(), failed.end(), c) != failed.end();
        if (r.exit == 2 || r.overlays.empty() || failed.size() > old_failed || crit) {
            state.set("update_failed_for", str(recipe_id));   // the launcher does not retry it at every start
            if (r.exit == 2 || r.steps.empty()) {
                std::string why = join(r.problems, " / ");
                if (why.empty()) why = "the input folders (see the log)";
                log("update: not started: " + why + "; the current files are kept");
                discard_next(data);
                return finish(old_status, {{"error", str("Update not applied: " + why)}, {"failed_at", str("inputs")}});
            }
            if (!crit_held.empty()) {
                log("update: " + join(crit_held, ", ") + " could not be built (held: " + r.hold + "); the current files are kept");
                discard_next(data);
                return finish(old_status, {{"error", str("Update not applied: " + r.hold)}, {"failed_at", str("inputs")}});
            }
            log(fmt("update: the new build has more failed steps (%zu) than the current import (%zu); the current files are kept", failed.size(), old_failed));
            discard_next(data);
            return finish(old_status, {{"error", str(fmt("Update not applied: %zu step(s) failed", failed.size()))},
                                            {"failed_at", str(failed.empty() ? "recipe" : first_failed())}});
        }
        std::vector<std::string> ov;
        for (const auto &o : OVERLAYS)
            if (is_dir(nxt / "work" / P(o))) ov.push_back(S(data / "recipe" / "work" / P(o)));
        r.overlays = ov;
        write_text(nxt / ".ready", recipe_id);
        Value done = obj({{"recipe_version", str(r.recipe_version)},
                          {"steps", steps_value(r)},
                          {"overlays", strings(r.overlays)},
                          {"failed", strings(failed)},
                          {"unavailable", strings(unavailable)},
                          {"ps3_elf", str(ps3_elf)},
                          {"recipe_id", str(recipe_id)},
                          {"held", strings(held)},
                          {"held_note", str(held_note)},
                          {"status", str(import_status())}});
        if (!try_swap(data)) {
            state.set("next", done);
            return finish(old_status, {{"error", str("Update ready: it is applied the next time the launcher starts")}});
        }
        for (const auto &[k, v] : done.fields) state.set(k, v);
        keep_set = true;
        return finish(done.get("status")->s);
    }
    state.set("recipe_version", str(r.recipe_version));
    state.set("steps", steps_value(r));
    state.set("overlays", strings(r.overlays));
    state.set("failed", strings(failed));
    state.set("unavailable", strings(unavailable));
    state.set("held", strings(held));
    state.set("held_note", str(held_note));
    state.set("ps3_elf", str(ps3_elf));
    if (a.only.empty()) state.set("recipe_id", str(recipe_id));
    if (r.exit == 2 || r.steps.empty()) {
        if (!r.problems.empty()) {
            std::vector<std::string> problems = r.problems;
            // no game data and its download through the community DNS failed: say that, not the general advice
            bool d2 = false;
            for (const auto &p : problems) d2 = d2 || p.find("BCES01670DATA2") != std::string::npos;
            if (!data2_pending.empty() && d2) {
                std::vector<std::string> o = {data2_pending};
                for (const auto &p : problems)
                    if (p.find("BCES01670DATA2") == std::string::npos) o.push_back(p);
                problems = o;
            }
            return finish("failed", {{"error", str("Nothing was imported: " + join(problems, " / "))}, {"failed_at", str("inputs")}});
        }
        return finish("failed", {{"error", str("The overlay recipe could not start (see the log: input folders)")}, {"failed_at", str("inputs")}});
    }
    if (r.overlays.empty()) return finish("failed", {{"error", str("The overlay recipe produced no overlay")}, {"failed_at", str("recipe")}});
    // dc1/modules.bin holds the reserved size of every dc1 module: a converted module (convert-dc1) without the matching
    // modules.bin (dc-recipes) stops Uncharted 3 at boot. Such an import is not playable: the launcher then starts
    // Uncharted 3 without multiplayer.
    std::vector<std::string> critical;
    for (const auto &c : CRITICAL_STEPS)
        if (std::find(failed.begin(), failed.end(), c) != failed.end()) critical.push_back(c);
    if (!critical.empty())
        return finish("failed", {{"error", str("Step " + join(critical, ", ") +
                                                " failed: the multiplayer files would not start. Open the import log, check the PS3 folders (Uncharted 3 Game of "
                                                "the Year BCES01670, BCES01692, BCUS99086 or BCAS25014 with update 1.19) and press RE-IMPORT / UPDATE")},
                                 {"failed_at", str(critical[0])}});
    // a first import with a net18.bin version this release does not know: everything else is imported (it is kept, and
    // a later import with a known version runs only the held steps), but the multiplayer files would not start
    if (!crit_held.empty()) return finish("failed", {{"error", str(r.hold)}, {"failed_at", str("inputs")}});
    keep_set = true;
    if (!failed.empty())
        return finish("partial", {{"error", str(fmt("%zu step(s) failed, first: ", failed.size()) + first_failed())}, {"failed_at", str(first_failed())}});
    if (!not_built.empty()) return finish("partial", {{"error", str(held_note)}, {"failed_at", str(not_built[0])}});
    return finish("imported");
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> v;
    for (int i = 1; i < argc; i++) v.push_back(S(fs::path(argv[i])));
#else
int main(int argc, char **argv) {   // Linux: the arguments are UTF-8 already
    std::signal(SIGPIPE, SIG_IGN);    // a child that ends early fails the write, as on Windows, instead of ending us
    std::vector<std::string> v(argv + 1, argv + argc);
#endif
    Args a;
    try {
        // the launcher: u3import --shipped-id (the installed recipe's fingerprint, compared with state.json recipe_id)
        // maintainers: u3import --recipe-fingerprint (computed, for recipe/CONTENT_ID); u3import --verify-output
        // <recipe out folder> [--report <tsv>] (the files against recipe/manifest.tsv); u3import --recipe <options>:
        // the overlay recipe alone (--ps4, --ps3-u3 ..., --ps3-u2 ..., --out, --list, --only A,B, --from ID,
        // --skip A,B, --force, --speech-langs LIST|all, --dry-run, --continue-on-error, --all-files, --jobs N,
        // --allow-missing-u2, --allow-partial-inputs); exit 0, 1 = a step failed, 2 = inputs missing
        if (!v.empty() && v[0] == "--recipe") {
            RecipeArgs ra;
            bool list = false;
            for (size_t i = 1; i < v.size(); i++) {
                const std::string &k = v[i];
                auto val = [&]() -> std::string {
                    if (i + 1 >= v.size()) throw u3::Stop("argument " + k + ": expected one argument");
                    return v[++i];
                };
                if (k == "--ps4") ra.ps4 = val();
                else if (k == "--ps3-u3") ra.ps3_u3.push_back(val());
                else if (k == "--ps3-u2") ra.ps3_u2.push_back(val());
                else if (k == "--out") ra.out = val();
                else if (k == "--only") ra.only = val();
                else if (k == "--from") ra.from = val();
                else if (k == "--skip") ra.skip = val();
                else if (k == "--speech-langs") ra.speech_langs = val();
                else if (k == "--jobs") ra.jobs = std::stoi(val());
                else if (k == "--list") list = true;
                else if (k == "--force") ra.force = true;
                else if (k == "--dry-run") ra.dry_run = true;
                else if (k == "--continue-on-error") ra.continue_on_error = true;
                else if (k == "--all-files") ra.all_files = true;
                else if (k == "--allow-missing-u2") ra.allow_missing_u2 = true;
                else if (k == "--allow-partial-inputs") ra.allow_partial_inputs = true;
                else throw u3::Stop("unrecognized argument: " + k);
            }
            if (list) {
                recipe_list();
                return 0;
            }
            // the steps find u3fix.exe next to u3import.exe, ffmpeg and objdump on PATH (RECIPE_FFMPEG when set)
            return rebuild_overlays(ra, lg);
        }
        if (!v.empty() && v[0] == "--shipped-id") {
            log(shipped_id());
            return 0;
        }
        if (!v.empty() && v[0] == "--recipe-fingerprint") {
            log(recipe_fingerprint());
            return 0;
        }
        if (!v.empty() && v[0] == "--verify-output" && v.size() >= 2)
            return verify_output(P(v[1]), v.size() >= 4 && v[2] == "--report" ? P(v[3]) : fs::path());
        // maintainers: u3import --net18-adapt <folder with the new net18.bin> <known net18.bin>... (writes net18-remap.json)
        if (!v.empty() && v[0] == "--net18-adapt" && v.size() >= 3) {
            std::vector<fs::path> bases;
            for (size_t i = 2; i < v.size(); i++) bases.push_back(P(v[i]));
            const std::string why = adapt_net18(P(v[1]), bases);
            log(why.empty() ? "net18-adapt: done" : "net18-adapt: " + why);
            return why.empty() ? 0 : 1;
        }
        // the recipe step ps3-values: u3import --ps3-values --out <file> [--disc / --update / --data2 <USRDIR>] [--elf <EBOOT.elf>]
        if (!v.empty() && v[0] == "--ps3-values") return ps3values_main(v);
        // maintainers: u3import --server-part <data folder> [<actor-parts-7.psarc> ...]: the import's server part
        if (!v.empty() && v[0] == "--server-part" && v.size() >= 2) {
            std::vector<fs::path> parts;
            for (size_t i = 2; i < v.size(); i++) parts.push_back(P(v[i]));
            const ServerPart sp = server_part(P(v[1]) / "recipe", parts);
            log("steps: " + join(sp.steps, " "));
            for (const auto &f : sp.files) log("file " + f);
            return 0;
        }
        for (size_t i = 0; i < v.size(); i++) {
            const std::string &k = v[i];
            auto val = [&]() -> std::string {
                if (i + 1 >= v.size()) throw u3::Stop("argument " + k + ": expected one argument");
                return v[++i];
            };
            if (k == "--ps4") a.ps4 = val();
            else if (k == "--ps4-update") a.ps4_update = val();
            else if (k == "--ps3-u3") a.ps3_u3.push_back(val());
            else if (k == "--ps3-u2") a.ps3_u2 = val();
            else if (k == "--ps3-elf") a.ps3_elf = val();
            else if (k == "--data") a.data = P(val());
            else if (k == "--port") a.port = P(val());
            else if (k == "--speech-langs") a.speech_langs = val();
            else if (k == "--only") a.only = val();
            else if (k == "--dns") a.dns = val();
            else if (k == "--image-only") a.image_only = true;
            else if (k == "--in-place") a.in_place = true;
            else if (k == "--keep-ps3") a.keep_ps3 = true;
            else if (k == "--keep-ps3-only") a.keep_ps3_only = true;
            else if (k == "--keep-ps3-off") a.keep_ps3_off = true;
            else if (k == "--server-only") a.server_only = true;
            else if (k == "--no-check") a.no_check = true;
            else if (k == "--server-data-from") a.server_data = val();   // tests only: no download
            else throw u3::Stop("unrecognized argument: " + k);
        }
        if (a.ps4.empty() || a.data.empty() || a.port.empty()) throw u3::Stop("the following arguments are required: --ps4, --data, --port");
        note_ps3_elf(a.ps3_elf.empty() ? find_ps3_elf(a.ps3_u3, a.ps3_elf) : a.ps3_elf);   // before any folder scan
        if (a.server_only) return server_main(a);
        return import_main(a);
    } catch (const std::exception &e) {
        log(std::string("u3import: error: ") + e.what());
        return 2;
    }
}
