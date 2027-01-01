// ps4save.cpp - TOOLS' "Import PS4 save" (GitHub #111): a save the player copied off their own PS4 or PS5, already
// decrypted there by their own console, goes where the PC runtime keeps its saves. The messages are in actions.cpp.
//
// Where the runtime keeps a save (gow3_pc/src/runtime_savedata.c):
//   <user dir>/savedata/<profile>/<title>/<dir>/           the save's own files (the console's savedata0 mount)
//   <user dir>/savedata/<profile>/<title>/<dir>.sce_sys/   param.bin (title, subtitle, detail of the save list), icon0.png
//   <user dir>/savedata/<profile>/<title>/.backup/<dir>/   the runtime's last good copy of each file
// <profile> is the save profile (PS4 user 1..16), <title> the game's INSTALL_DIR_SAVEDATA (else TITLE_ID) from its
// sce_sys/param.sfo. The three games of the Collection share that title and are told apart by the save's name:
// SAVEDATA01.. Drake's Fortune, SAVEDATA02.. Among Thieves, SAVEDATA03.. Drake's Deception, SAVEDATA0CC the Collection's
// shared profile.
//
// A decrypted PS4 save is a folder with the save's files and sce_sys/param.sfo (a save tool's export or a mounted
// save copied off the console; Apollo names the folder <TITLE ID>_<save name>). The picked folder may be that folder or
// hold such folders up to five levels down (a USB drive's PS4/...). An encrypted save (the system's "copy to USB":
// <name> next to a 96-byte <name>.bin, or sdimg_<name> on the console's drive) has no readable param.sfo and is
// refused.
//
// A save that is replaced is moved, whole, to <user dir>/savedata-before-import/<profile>/<title>/<time>/ first.
//
//   un_ps4_save(request_json, out, cap)
//     request: {"op": "check" | "import", "folder": the picked folder, "user_dir", "game_dir", "game": u1 | u2 | u3 | tlou,
//               "profile": "1".."16"}
//     out: {"kind": found | imported | encrypted | game_folder | other_game | other_title | bad_name | twice | none |
//                   no_game_dir | failed,
//           "saves": [{"dir", "title", "subtitle"}], "games": the other games' numbers ("1".."3") found,
//           "titles": other title IDs found, "names": unusable save names, "target": the folder saves go to,
//           "backup": where replaced saves went ("" when none), "error": a file system failure}
//   status 0, or a negative size the answer needs
#include "native.h"
#include "json.h"
#include "port.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <vector>

namespace {

using json::Value;
namespace fs = std::filesystem;

// The Collection's title IDs: CUSA02320 / CUSA02343 (America), CUSA02344 (Europe), CUSA02826 (Asia), CUSA01399 (Asia,
// Hong Kong; GitHub #172). Their saves are the same format, so a save from any of them works with any copy of the
// game. A save of another title is taken too when its name is one of the Collection's save names (SAVEDATA01..03..,
// SAVEDATA0CC: owner() below): the other regions the game folder check takes by their file sizes.
const char *const COLLECTION_IDS[] = {"CUSA02320", "CUSA02343", "CUSA02344", "CUSA02826", "CUSA01399"};

bool is_collection_id(const std::string &id) {
    for (const char *c : COLLECTION_IDS)
        if (id == c) return true;
    return false;
}

// ------------------------------------------------------------------------------------------------ param.sfo

uint32_t le(const std::string &d, size_t at, int bytes) {
    uint32_t v = 0;
    for (int i = bytes - 1; i >= 0; --i) v = v << 8 | (uint8_t)d[at + i];
    return v;
}

// A PSF file's text and number fields; ok is false when the file is missing or not a PSF file.
struct Sfo {
    bool ok = false;
    std::map<std::string, std::string> text;
    std::map<std::string, uint32_t> number;
    std::string get(const char *key) const {
        auto it = text.find(key);
        return it == text.end() ? "" : it->second;
    }
};

Sfo read_sfo(const fs::path &file) {
    Sfo s;
    std::string d;
    if (!port::read(file, d, 1 << 20) || d.size() < 20 || d.compare(0, 4, std::string("\0PSF", 4)) != 0) return s;
    const size_t keys = le(d, 8, 4), data = le(d, 12, 4), count = le(d, 16, 4);
    if (count > 4096 || 20 + 16 * count > d.size()) return s;
    for (size_t i = 0; i < count; ++i) {
        const size_t e = 20 + 16 * i;
        const size_t key_at = keys + le(d, e, 2), format = le(d, e + 2, 2), length = le(d, e + 4, 4),
                     value_at = data + le(d, e + 12, 4);
        if (key_at >= d.size() || value_at > d.size() || length > d.size() - value_at) continue;
        const size_t key_end = d.find('\0', key_at);
        if (key_end == std::string::npos) continue;
        const std::string key = d.substr(key_at, key_end - key_at);
        if (format == 0x0404 && length >= 4) {
            s.number[key] = le(d, value_at, 4);
        } else if (format == 0x0204 || format == 0x0004) {
            std::string t = d.substr(value_at, length);
            const size_t nul = t.find('\0');
            if (nul != std::string::npos) t.resize(nul);
            s.text[key] = t;
        }
    }
    s.ok = true;
    return s;
}

// ------------------------------------------------------------------------------------------------ finding saves

struct Save {
    fs::path folder;
    std::string dir, title, subtitle, detail;
    uint32_t list_param = 0;
};

struct Scan {
    std::vector<Save> saves;
    std::vector<std::string> other_titles, bad_names;
    bool encrypted = false, game_folder = false;
    std::string only_title;   // The Last of Us: the title of the player's game, whose saves all belong to it
    int folders = 0;
};

std::string name_of(const fs::path &p) { return port::utf8(p.filename()); }

bool starts_with(const std::string &s, const char *prefix) { return s.compare(0, std::strlen(prefix), prefix) == 0; }

// "CUSA01234_" at the start of a folder name (Apollo's <TITLE ID>_<save name>)
bool has_title_prefix(const std::string &name) {
    if (name.size() < 11 || !starts_with(name, "CUSA") || name[9] != '_') return false;
    for (int i = 4; i < 9; ++i)
        if (name[i] < '0' || name[i] > '9') return false;
    return true;
}

// a save name the runtime accepts (runtime_savedata.c valid_name): 1-31 bytes, no slash, no "." at the start or ".."
bool valid_dir(const std::string &name) {
    if (name.empty() || name.size() > 31) return false;
    for (size_t i = 0; i < name.size(); ++i)
        if (name[i] == '/' || name[i] == '\\' || name[i] == ':' || (unsigned char)name[i] < 32 ||
            (name[i] == '.' && (i == 0 || name[i - 1] == '.')))
            return false;
    return true;
}

char owner(const std::string &dir);

void take(const fs::path &folder, Scan &out) {
    const Sfo sfo = read_sfo(folder / "sce_sys" / "param.sfo");
    const std::string folder_name = name_of(folder);
    if (!sfo.ok) {   // there, but not a readable PSF file: still sealed by the console
        out.encrypted = true;
        return;
    }
    const std::string category = sfo.get("CATEGORY");
    if (!category.empty() && category != "sd") {   // a game or an update (gd, gp), not a save
        out.game_folder = true;
        return;
    }
    Save s;
    s.folder = folder;
    std::string title_id = sfo.get("TITLE_ID");
    if (title_id.empty() && has_title_prefix(folder_name)) title_id = folder_name.substr(0, 9);
    s.dir = sfo.get("SAVEDATA_DIRECTORY");
    if (s.dir.empty()) s.dir = has_title_prefix(folder_name) ? folder_name.substr(10) : folder_name;
    // another region's copy: a PS4 title (CUSA.....) whose save carries one of the Collection's save names
    const bool other_region = has_title_prefix(title_id + "_x") && owner(s.dir) != '?';
    if (out.only_title.empty() ? !is_collection_id(title_id) && !other_region : title_id != out.only_title) {
        out.other_titles.push_back(title_id.empty() ? "?" : title_id);
        return;
    }
    if (!valid_dir(s.dir)) {
        out.bad_names.push_back(s.dir);
        return;
    }
    s.title = sfo.get("MAINTITLE");
    s.subtitle = sfo.get("SUBTITLE");
    s.detail = sfo.get("DETAIL");
    auto list_param = sfo.number.find("SAVEDATA_LIST_PARAM");
    if (list_param != sfo.number.end()) s.list_param = list_param->second;
    out.saves.push_back(s);
}

// A file the console's "copy to USB" writes next to an encrypted save: <name>.bin (the sealed key, 96 bytes) beside
// <name>, or the console drive's sdimg_<name>.
bool encrypted_mark(const fs::path &file, const std::string &name) {
    if (starts_with(name, "sdimg_")) return true;
    std::error_code ec;
    if (name.size() <= 4 || name.compare(name.size() - 4, 4, ".bin") != 0 || fs::file_size(file, ec) != 96 || ec) return false;
    return fs::is_regular_file(file.parent_path() / port::path_utf8(name.substr(0, name.size() - 4)), ec);
}

// (at most 4000 folders are looked at, so a whole drive picked by mistake does not take long)
void scan(const fs::path &folder, int depth, Scan &out) {
    if (++out.folders > 4000) return;
    std::error_code ec;
    if (fs::is_regular_file(folder / "sce_sys" / "param.sfo", ec)) {
        take(folder, out);
        return;
    }
    std::vector<fs::path> folders;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        const std::string name = name_of(it->path());
        if (it->is_directory(e)) {
            if (depth > 0 && name != "sce_sys") folders.push_back(it->path());
        } else if (it->is_regular_file(e) && encrypted_mark(it->path(), name)) {
            out.encrypted = true;
        }
    }
    std::sort(folders.begin(), folders.end());
    for (auto &f : folders) scan(f, depth - 1, out);
}

// '1'..'3' for one game's save, 'C' for the Collection's shared profile, '?' for a name of no known pattern
char owner(const std::string &dir) {
    if (dir.size() >= 10 && starts_with(dir, "SAVEDATA0")) {
        if (dir[9] >= '1' && dir[9] <= '3') return dir[9];
        if (dir.compare(9, 2, "CC") == 0) return 'C';
    }
    return '?';
}

// ------------------------------------------------------------------------------------------------ importing

// The runtime's <dir>.sce_sys/param.bin: the save list's title (128 bytes), subtitle (128), detail (1024), user
// parameter (4), 4 unused, the time (8), 32 reserved; little-endian, 1328 bytes.
std::string param_bin(const Save &s) {
    std::string b(1328, '\0');
    auto put_text = [&](size_t at, size_t room, const std::string &t) {
        size_t n = std::min(t.size(), room - 1);
        while (n > 0 && n < t.size() && ((unsigned char)t[n] & 0xC0) == 0x80) --n;   // not inside a UTF-8 character
        std::memcpy(&b[at], t.data(), n);
    };
    put_text(0, 128, s.title);
    put_text(128, 128, s.subtitle);
    put_text(256, 1024, s.detail);
    for (int i = 0; i < 4; ++i) b[1280 + i] = (char)(s.list_param >> (8 * i));
    const uint64_t now = (uint64_t)std::time(nullptr);
    for (int i = 0; i < 8; ++i) b[1288 + i] = (char)(now >> (8 * i));
    return b;
}

std::string time_stamp() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
    return text;
}

// the save's own files: everything in its folder but sce_sys
bool copy_save_files(const fs::path &from, const fs::path &to, std::error_code &ec) {
    fs::create_directories(to, ec);
    if (ec) return false;
    for (fs::directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        if (name_of(it->path()) == "sce_sys") continue;
        fs::copy(it->path(), to / it->path().filename(), fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) return false;
    }
    return !ec;
}

struct Move { fs::path from, to; };

void undo(const std::vector<Move> &moved) {
    for (auto it = moved.rbegin(); it != moved.rend(); ++it) {
        std::error_code ec;
        fs::rename(it->to, it->from, ec);
    }
}

// The game's save title: INSTALL_DIR_SAVEDATA, else TITLE_ID, of its sce_sys/param.sfo (as the runtime picks it).
std::string game_title(const std::string &game_dir) {
    if (game_dir.empty()) return "";
    const Sfo sfo = read_sfo(port::path_utf8(game_dir) / "sce_sys" / "param.sfo");
    std::string id = sfo.get("INSTALL_DIR_SAVEDATA");
    if (id.empty()) id = sfo.get("TITLE_ID");
    return valid_dir(id) && id.size() < 16 ? id : "";
}

Value strings(const std::vector<std::string> &list) {
    Value a;
    a.kind = Value::Array;
    for (auto &s : list) a.items.push_back(Value::text(s));
    return a;
}

std::string field(const Value &v, const char *key) {
    const Value *f = v.get(key);
    return f && f->kind == Value::String ? f->s : "";
}

Value answer(const char *kind) {
    Value r = Value::object();
    r.set("kind", Value::text(kind));
    return r;
}

Value run(const Value &q) {
    const std::string op = field(q, "op"), folder = field(q, "folder"), user_dir = field(q, "user_dir"),
                      game = field(q, "game");
    std::string profile = field(q, "profile");
    const char number = game == "u1" ? '1' : game == "u2" ? '2' : game == "u3" ? '3' : game == "tlou" ? 'T' : 0;
    const bool last = number == 'T';
    const long p = profile.empty() || profile.find_first_not_of("0123456789") != std::string::npos ? 0 : std::atol(profile.c_str());
    if (p < 1 || p > 16) profile = "1";

    Scan found;
    if (last) found.only_title = game_title(field(q, "game_dir"));
    std::error_code ec;
    fs::path picked = port::path_utf8(folder);
    if (name_of(picked) == "sce_sys" && fs::is_regular_file(picked / "param.sfo", ec)) picked = picked.parent_path();
    if (!folder.empty() && fs::is_directory(picked, ec)) scan(picked, 5, found);

    // this game's saves and the shared profile; any other game's saves are only named
    std::vector<Save> saves;
    std::vector<std::string> other_games, twice;
    bool own = false;
    for (auto &s : found.saves) {
        const char o = last ? number : owner(s.dir);
        if (o != number && o != 'C' && o != '?') {
            const std::string g(1, o);
            if (std::find(other_games.begin(), other_games.end(), g) == other_games.end()) other_games.push_back(g);
            continue;
        }
        own = own || o == number;
        for (auto &earlier : saves)
            if (earlier.dir == s.dir) twice.push_back(s.dir);
        saves.push_back(s);
    }
    // another game's saves with only the shared profile beside them: the player picked the wrong game
    if (!own && !other_games.empty()) {
        saves.clear();
        twice.clear();
    }
    Value r;
    if (!twice.empty()) {
        r = answer("twice");
        r.set("names", strings(twice));
        return r;
    }
    if (saves.empty()) {
        r = answer(!other_games.empty()            ? "other_game"
                   : !found.other_titles.empty()   ? "other_title"
                   : found.game_folder             ? "game_folder"
                   : found.encrypted               ? "encrypted"
                   : !found.bad_names.empty()      ? "bad_name"
                                                   : "none");
        r.set("games", strings(other_games));
        r.set("titles", strings(found.other_titles));
        r.set("names", strings(found.bad_names));
        return r;
    }
    const std::string title = game_title(field(q, "game_dir"));
    if (title.empty() || user_dir.empty() || !number) return answer("no_game_dir");
    const fs::path base = port::path_utf8(user_dir) / "savedata" / profile / title;

    Value list;
    list.kind = Value::Array;
    for (auto &s : saves) {
        Value e = Value::object();
        e.set("dir", Value::text(s.dir));
        e.set("title", Value::text(s.title));
        e.set("subtitle", Value::text(s.subtitle));
        list.items.push_back(std::move(e));
    }
    r = answer(op == "import" ? "imported" : "found");
    r.set("saves", std::move(list));
    r.set("target", Value::text(port::utf8(base)));
    r.set("backup", Value::text(""));
    if (op != "import") return r;

    // the saves these replace, whole (files, save list entry, the runtime's last good copy), to a dated folder
    fs::path backup = port::path_utf8(user_dir) / "savedata-before-import" / profile / title / time_stamp();
    for (int n = 2; fs::exists(backup, ec); ++n) backup = backup.parent_path() / (time_stamp() + "-" + std::to_string(n));
    std::vector<Move> moved;
    auto fail = [&](const std::error_code &e, const fs::path &where) {
        undo(moved);
        Value f = answer("failed");
        f.set("error", Value::text(port::utf8(where) + ": " + e.message()));
        return f;
    };
    for (auto &s : saves) {
        const fs::path dir = port::path_utf8(s.dir);
        for (const fs::path &rel : {dir, fs::path(dir).concat(".sce_sys"), fs::path(".backup") / dir}) {
            if (!fs::exists(base / rel, ec)) continue;
            fs::create_directories((backup / rel).parent_path(), ec);
            if (!ec) fs::rename(base / rel, backup / rel, ec);
            if (ec) return fail(ec, base / rel);
            moved.push_back({base / rel, backup / rel});
        }
    }
    std::vector<fs::path> written;
    for (auto &s : saves) {
        const fs::path dir = base / port::path_utf8(s.dir), meta = fs::path(dir).concat(".sce_sys");
        written.push_back(dir);
        written.push_back(meta);
        const std::string param = param_bin(s);
        const fs::path icon = s.folder / "sce_sys" / "icon0.png";
        bool ok = copy_save_files(s.folder, dir, ec);
        if (ok) {
            fs::create_directories(meta, ec);
            ok = !ec && port::write(meta / "param.bin", param.data(), param.size());
        }
        if (ok && fs::is_regular_file(icon, ec)) ok = fs::copy_file(icon, meta / "icon0.png", fs::copy_options::overwrite_existing, ec);
        if (!ok) {
            const std::error_code why = ec ? ec : std::make_error_code(std::errc::io_error);
            for (auto &w : written) {
                std::error_code e;
                fs::remove_all(w, e);
            }
            return fail(why, dir);
        }
    }
    if (!moved.empty()) r.set("backup", Value::text(port::utf8(backup)));
    return r;
}

}  // namespace

extern "C" UN_API int un_ps4_save(const char *request_json, char *out, int cap) {
    Value q;
    if (!json::parse(request_json ? request_json : "{}", q) || !q.is_object()) return port::give("{\"kind\": \"none\"}", out, cap);
    return port::give(json::dump(run(q), false), out, cap);
}
