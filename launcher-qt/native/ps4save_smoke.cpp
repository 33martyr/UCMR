// ps4save_smoke.cpp - checks TOOLS' "Import PS4 save" (ps4save.cpp, actions.cpp) in a built launcher core, for the CI:
// made-up saves in a temporary folder (no game files), the checks that refuse a wrong folder, the copy into the
// runtime's save layout and the backup of the save it replaces.
//   ps4save_smoke <libuncharted_native.so | .dylib | uncharted_native.dll>
// Prints one line per check; the exit code is the number of checks that failed.
#include "native.h"
#include "json.h"
#include "port.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using json::Value;

int failed = 0;

void check(bool ok, const std::string &what, const std::string &detail = "") {
    std::printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", what.c_str(), detail.empty() || ok ? "" : ": ", ok ? "" : detail.c_str());
    if (!ok) ++failed;
}

int (*ps4_save)(const char *, char *, int) = nullptr;
int (*action)(const char *, char *, int) = nullptr;

std::string call(int (*fn)(const char *, char *, int), const std::string &request) {
    std::string out(1 << 16, '\0');
    int status = fn(request.c_str(), &out[0], (int)out.size());
    if (status < 0) {
        out.assign((size_t)-status, '\0');
        status = fn(request.c_str(), &out[0], (int)out.size());
    }
    out.resize(std::char_traits<char>::length(out.c_str()));
    return out;
}

void put(std::string &b, size_t at, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) b[at + i] = (char)(v >> (8 * i));
}

// a PSF file with these text fields and number fields
std::string sfo(const std::vector<std::pair<std::string, std::string>> &texts, const std::map<std::string, uint32_t> &numbers = {}) {
    struct Entry { std::string key, value; uint16_t format; };
    std::vector<Entry> entries;
    for (auto &t : texts) entries.push_back({t.first, t.second + std::string(1, '\0'), 0x0204});
    for (auto &n : numbers) {
        std::string v(4, '\0');
        put(v, 0, n.second, 4);
        entries.push_back({n.first, v, 0x0404});
    }
    std::string keys, data;
    std::string table(16 * entries.size(), '\0');
    for (size_t i = 0; i < entries.size(); ++i) {
        put(table, 16 * i, (uint32_t)keys.size(), 2);
        put(table, 16 * i + 2, entries[i].format, 2);
        put(table, 16 * i + 4, (uint32_t)entries[i].value.size(), 4);
        put(table, 16 * i + 8, (uint32_t)entries[i].value.size(), 4);
        put(table, 16 * i + 12, (uint32_t)data.size(), 4);
        keys += entries[i].key + std::string(1, '\0');
        data += entries[i].value;
    }
    while (keys.size() % 4) keys += '\0';
    std::string head(20, '\0');
    head.replace(0, 4, std::string("\0PSF", 4));
    put(head, 4, 0x101, 4);
    put(head, 8, (uint32_t)(20 + table.size()), 4);
    put(head, 12, (uint32_t)(20 + table.size() + keys.size()), 4);
    put(head, 16, (uint32_t)entries.size(), 4);
    return head + table + keys + data;
}

void write(const fs::path &p, const std::string &content) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    port::write(p, content.data(), content.size());
}

std::string read(const fs::path &p) {
    std::string s;
    return port::read(p, s, 1 << 20) ? s : "<missing>";
}

// a decrypted save as a save tool exports it: the save's files and sce_sys
void save(const fs::path &folder, const std::string &title_id, const std::string &dir, const std::string &data) {
    write(folder / "USR-DATA", data);
    write(folder / "ICN-ID", std::string(4, '\0'));
    write(folder / "sce_sys" / "param.sfo",
          sfo({{"CATEGORY", "sd"}, {"TITLE_ID", title_id}, {"SAVEDATA_DIRECTORY", dir}, {"MAINTITLE", "Uncharted"},
               {"SUBTITLE", "Chapter 5"}, {"DETAIL", "Normal"}},
              {{"SAVEDATA_LIST_PARAM", 7}}));
    write(folder / "sce_sys" / "icon0.png", "png of " + dir);
}

std::string request(const char *op, const fs::path &folder, const fs::path &user, const fs::path &game, const char *which) {
    Value r = Value::object();
    r.set("op", Value::text(op));
    r.set("folder", Value::text(port::utf8(folder)));
    r.set("user_dir", Value::text(port::utf8(user)));
    r.set("game_dir", Value::text(port::utf8(game)));
    r.set("game", Value::text(which));
    r.set("profile", Value::text("1"));
    return json::dump(r, false);
}

Value answer(const char *op, const fs::path &folder, const fs::path &user, const fs::path &game, const char *which) {
    Value v;
    json::parse(call(ps4_save, request(op, folder, user, game, which)), v);
    return v;
}

std::string kind(const Value &v) {
    const Value *k = v.get("kind");
    return k ? k->s : "";
}

std::string dirs(const Value &v) {
    std::string s;
    if (const Value *saves = v.get("saves"))
        for (auto &e : saves->items)
            if (const Value *d = e.get("dir")) s += (s.empty() ? "" : ",") + d->s;
    return s;
}

// one un_action step of import_ps4_save; the reply
Value step(long long n, const Value &answer_value, const Value &data, const fs::path &user, const fs::path &game) {
    Value r = Value::object();
    r.set("name", Value::text("import_ps4_save"));
    Value which = Value::object();
    which.set("game", Value::text("u3"));
    which.set("profile", Value::text("2"));
    r.set("value", which);
    r.set("step", Value::integer(n));
    r.set("data", data);
    r.set("answer", answer_value);
    Value state = Value::object();
    state.set("user_dir", Value::text(port::utf8(user)));
    state.set("game_dir", Value::text(port::utf8(game)));
    r.set("state", state);
    Value v;
    json::parse(call(action, json::dump(r, false)), v);
    return v;
}

std::string dialog_field(const Value &reply, const char *key) {
    const Value *d = reply.get("dialog");
    const Value *f = d ? d->get(key) : nullptr;
    return f ? f->s : "";
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: ps4save_smoke <library>\n");
        return 2;
    }
    void *lib = port::load_library(port::path_utf8(argv[1]));
    if (!lib) {
        std::fprintf(stderr, "ps4save_smoke: %s could not be loaded\n", argv[1]);
        return 2;
    }
    ps4_save = (int (*)(const char *, char *, int))port::symbol(lib, "un_ps4_save");
    action = (int (*)(const char *, char *, int))port::symbol(lib, "un_action");
    auto page = (int (*)(const char *, const char *, char *, int))port::symbol(lib, "un_page");
    check(ps4_save && action && page, "exports");
    if (failed) return failed;
    std::string tools(1 << 18, '\0');
    const int page_status = page("tools", "{\"config\": {}, \"ini\": {}}", &tools[0], (int)tools.size());
    check(page_status == 0 && tools.find("native:tools:import_ps4_save") != std::string::npos, "TOOLS shows Import PS4 save");

    std::error_code ec;
    const fs::path top = fs::temp_directory_path(ec) / ("ps4save_smoke_" + std::to_string(std::rand()) + "_" +
                                                         std::to_string((long long)std::time(nullptr)));
    fs::remove_all(top, ec);
    const fs::path user = top / "user", game = top / "game", exports = top / "APOLLO";
    write(game / "sce_sys" / "param.sfo", sfo({{"CATEGORY", "gd"}, {"TITLE_ID", "CUSA02344"}, {"INSTALL_DIR_SAVEDATA", "CUSA02320"}}));
    // Apollo's layout: <TITLE ID>_<save name> folders; an Uncharted 2 save, the shared profile and an Uncharted 3 save
    save(exports / "CUSA02343_SAVEDATA02P", "CUSA02343", "SAVEDATA02P", "u2 progress");
    save(exports / "CUSA02343_SAVEDATA0CC", "CUSA02343", "SAVEDATA0CC", "shared progress");
    save(exports / "CUSA02343_SAVEDATA03P", "CUSA02343", "SAVEDATA03P", "u3 progress");
    // the save on this PC that the import replaces, with the runtime's last good copy
    const fs::path base = user / "savedata" / "1" / "CUSA02320";
    write(base / "SAVEDATA02P" / "USR-DATA", "old pc progress");
    write(base / "SAVEDATA02P.sce_sys" / "param.bin", "old param");
    write(base / ".backup" / "SAVEDATA02P" / "USR-DATA", "old pc progress");
    write(base / "SAVEDATA020" / "USR-DATA", "other pc save");

    Value v = answer("check", exports, user, game, "u2");
    check(kind(v) == "found" && dirs(v) == "SAVEDATA02P,SAVEDATA0CC", "check: Uncharted 2's save and the shared profile",
          kind(v) + " " + dirs(v));
    const Value *target = v.get("target");
    check(target && port::path_utf8(target->s) == base, "check: target is savedata/<profile>/<game's save title>",
          target ? target->s : "");
    check(!fs::exists(base / "SAVEDATA0CC", ec) && read(base / "SAVEDATA02P" / "USR-DATA") == "old pc progress",
          "check: changes nothing");

    v = answer("import", exports, user, game, "u2");
    check(kind(v) == "imported", "import", kind(v) + " " + (v.get("error") ? v.get("error")->s : ""));
    check(read(base / "SAVEDATA02P" / "USR-DATA") == "u2 progress" && read(base / "SAVEDATA0CC" / "USR-DATA") == "shared progress",
          "import: the save's files");
    check(read(base / "SAVEDATA02P" / "ICN-ID") == std::string(4, '\0') && !fs::exists(base / "SAVEDATA02P" / "sce_sys", ec),
          "import: every file but sce_sys");
    const std::string param = read(base / "SAVEDATA02P.sce_sys" / "param.bin");
    check(param.size() == 1328 && param.compare(0, 10, std::string("Uncharted\0", 10)) == 0 &&
              param.compare(128, 10, std::string("Chapter 5\0", 10)) == 0 && param.compare(256, 7, std::string("Normal\0", 7)) == 0 &&
              param[1280] == 7,
          "import: param.bin (title, subtitle, detail, list parameter)", std::to_string(param.size()));
    check(read(base / "SAVEDATA02P.sce_sys" / "icon0.png") == "png of SAVEDATA02P", "import: icon0.png");
    check(!fs::exists(base / "SAVEDATA03P", ec), "import: another game's save stays out");
    check(!fs::exists(base / ".backup" / "SAVEDATA02P", ec), "import: the runtime's old last good copy is moved away");
    check(read(base / "SAVEDATA020" / "USR-DATA") == "other pc save", "import: other saves on this PC stay");
    const Value *backup = v.get("backup");
    const fs::path b = backup ? port::path_utf8(backup->s) : fs::path();
    check(!b.empty() && read(b / "SAVEDATA02P" / "USR-DATA") == "old pc progress" &&
              read(b / "SAVEDATA02P.sce_sys" / "param.bin") == "old param" &&
              read(b / ".backup" / "SAVEDATA02P" / "USR-DATA") == "old pc progress" &&
              b.parent_path() == user / "savedata-before-import" / "1" / "CUSA02320",
          "import: the replaced save is in the backup folder", backup ? backup->s : "");

    // a folder of Uncharted 2 and 3 saves picked for Uncharted 1: refused, though the shared profile is there
    v = answer("check", exports, user, game, "u1");
    check(kind(v) == "other_game", "Uncharted 1 picked: other_game", kind(v));
    // the save's own folder picked (Save Mounter's savedata0: no title prefix, the name from param.sfo)
    save(top / "savedata0", "CUSA02320", "SAVEDATA03P", "u3 mounted");
    v = answer("check", top / "savedata0", user, game, "u3");
    check(kind(v) == "found" && dirs(v) == "SAVEDATA03P", "the save folder itself", kind(v) + " " + dirs(v));
    v = answer("check", top / "savedata0" / "sce_sys", user, game, "u3");
    check(kind(v) == "found" && dirs(v) == "SAVEDATA03P", "the save's sce_sys picked", kind(v) + " " + dirs(v));
    // the console's "copy to USB": encrypted
    write(top / "usb" / "PS4" / "SAVEDATA" / "1a2b3c4d" / "CUSA02320" / "SAVEDATA02P", std::string(32768, 'x'));
    write(top / "usb" / "PS4" / "SAVEDATA" / "1a2b3c4d" / "CUSA02320" / "SAVEDATA02P.bin", std::string(96, 'k'));
    v = answer("check", top / "usb", user, game, "u2");
    check(kind(v) == "encrypted", "encrypted copy to USB", kind(v));
    write(top / "sealed" / "sce_sys" / "param.sfo", std::string(512, 'z'));
    v = answer("check", top / "sealed", user, game, "u2");
    check(kind(v) == "encrypted", "unreadable param.sfo", kind(v));
    v = answer("check", game, user, game, "u2");
    check(kind(v) == "game_folder", "the game folder picked", kind(v));
    save(top / "other" / "CUSA00001_SAVE", "CUSA00001", "SAVE", "x");
    v = answer("check", top / "other", user, game, "u2");
    check(kind(v) == "other_title", "another game's save", kind(v));
    // other regions (GitHub #172): the Hong Kong copy by its title ID, any other PS4 title by the Collection's save names
    save(top / "hk" / "CUSA01399_SAVEDATA02P", "CUSA01399", "SAVEDATA02P", "hk");
    v = answer("check", top / "hk", user, game, "u2");
    check(kind(v) == "found", "the Hong Kong copy's save", kind(v));
    save(top / "region" / "CUSA09999_SAVEDATA02P", "CUSA09999", "SAVEDATA02P", "r");
    v = answer("check", top / "region", user, game, "u2");
    check(kind(v) == "found", "another region's save by its name", kind(v));
    save(top / "region-other" / "CUSA09999_PROFILE", "CUSA09999", "PROFILE", "p");
    v = answer("check", top / "region-other", user, game, "u2");
    check(kind(v) == "other_title", "another title with another save name", kind(v));
    v = answer("check", top / "empty-nothing-here", user, game, "u2");
    check(kind(v) == "none", "no save", kind(v));
    v = answer("check", exports, user, top / "no-game", "u2");
    check(kind(v) == "no_game_dir", "no game folder", kind(v));
    save(top / "twice" / "a", "CUSA02320", "SAVEDATA02P", "a");
    save(top / "twice" / "b", "CUSA02320", "SAVEDATA02P", "b");
    v = answer("check", top / "twice", user, game, "u2");
    check(kind(v) == "twice", "two saves with one name", kind(v));

    // TOOLS' button: folder dialog, the question, the import into save profile 2
    Value r = step(0, Value::null(), Value::object(), user, game);
    check(dialog_field(r, "kind") == "directory", "action: asks for the folder", json::dump(r, false));
    r = step(1, Value::text(port::utf8(top / "savedata0")), Value::object(), user, game);
    check(dialog_field(r, "kind") == "yesno" && dialog_field(r, "text").find("SAVEDATA03P") != std::string::npos,
          "action: asks before importing", json::dump(r, false));
    const Value data = r.get("data") ? *r.get("data") : Value::object();
    r = step(2, Value::boolean(true), data, user, game);
    check(dialog_field(r, "kind") == "info" && read(user / "savedata" / "2" / "CUSA02320" / "SAVEDATA03P" / "USR-DATA") == "u3 mounted",
          "action: imported into save profile 2", json::dump(r, false));
    r = step(1, Value::text(port::utf8(top / "usb")), Value::object(), user, game);
    check(dialog_field(r, "kind") == "error" && dialog_field(r, "text").find("still locked to its console") != std::string::npos,
          "action: explains an encrypted save", json::dump(r, false));

    fs::remove_all(top, ec);
    return failed;
}
