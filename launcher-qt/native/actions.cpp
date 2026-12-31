// actions.cpp - TOOLS' actions, part of uncharted_native.dll: each one step by step, with the dialogs it needs. The
// launcher shows the dialog an answer asks for and calls again with the answer; a long install runs in a thread here
// while the launcher polls its step. The messages are all here; the work is in gameupdate.cpp, gamefiles.cpp,
// steam.cpp and system.cpp.
//
//   un_action(request_json, out, cap)
//     request: {"name": open_logs | open_saves | open_folder (value: the path) | clear_cache | import_ps4_save (value: {"game", "profile"}) |
//               choose_game_dir | choose_update_folder |
//               check_game_files | add_to_steam, "value": the action's
//               argument (add_to_steam: one entry per game), "step": 0 to start, else the step the last answer said,
//               "data": what the last answer said to keep, "answer": the dialog's answer (true / false, a path, "" for
//               cancelled), "state": {"root", "data" (where the launcher writes), "user_dir", "game_dir", "game_running", "wine", "python", "script",
//               "games": [{"key", "name"}]}}
//     out: what the launcher does next, and any of "config" (launcher settings to save), "progress" (TOOLS' lines
//          to show: {"update" | "game_dir": text}), "result" (choose_game_dir: true when a folder was chosen):
//       {"dialog": {"kind": info | warning | error | yesno | okcancel | retrycancel | directory | open, "text",
//                   "title", "initialdir", "filetypes": [[name, pattern]]}, "step", "data"}   ask, then call again
//       {"work": true, "step", "data"}   an install runs: poll un_action_poll until it stops, then call again
//       {"done": true}
//   un_action_poll(out, cap)   {"running": bool, "text": the install's current step}
#include "native.h"
#include "json.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif
#include "port.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C" {
UN_API int un_game_update(const char *what, const un_path_char *root, const char *args_json, char *out, int cap);
UN_API int un_game_update_step(char *out, int cap);
UN_API int un_check_game_files(const un_path_char *root, const un_path_char *game_dir, char *out, int cap);
UN_API int un_ps4_save(const char *request_json, char *out, int cap);   // ps4save.cpp
#ifndef _WIN32
UN_API int un_launcher_icon(const un_path_char *root, char *out, int cap);   // shortcuts.cpp
#endif
}

namespace {

using json::Value;

const char *const APP_TITLE = "UCMR";
const char *const OLD_APP_TITLE = "Uncharted: The Nathan Drake Collection";   // the name before 0.10.156: its Steam entry is replaced

int give(const std::string &s, char *out, int cap) {
    if ((int)s.size() + 1 > cap) return -(int)(s.size() + 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
    return 0;
}

std::wstring wide(const std::string &s) {
#ifdef _WIN32
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
#else
    return port::wide(s);
#endif
}

// a text call of the DLL's convention (0 ok; a negative status: the size it needs); (status, text)
template <typename Call> std::pair<int, std::string> text_call(Call call) {
    std::string out(1 << 16, '\0');
    int status = call(&out[0], (int)out.size());
    if (status < 0) {
        out.assign(-status, '\0');
        status = call(&out[0], (int)out.size());
    }
    out.resize(std::strlen(out.c_str()));
    return {status, out};
}

std::string system_answer(const char *what, const std::string &arg) {
    const port::arg_string a = port::arg(arg);
    auto r = text_call([&](char *o, int c) { return un_system(what, a.c_str(), o, c); });
    return r.first == 0 ? r.second : "";
}

bool exists(const std::string &path) {
#ifdef _WIN32
    return GetFileAttributesW(wide(path).c_str()) != INVALID_FILE_ATTRIBUTES;
#else
    std::error_code ec;
    return std::filesystem::exists(port::path_utf8(path), ec);
#endif
}
bool is_game_dir(const std::string &folder) { return !folder.empty() && system_answer("is_game_dir", folder) == "1"; }

std::string parent_of(std::string path) {
    while (path.size() > 3 && (path.back() == '\\' || path.back() == '/')) path.pop_back();
    const size_t cut = path.find_last_of("\\/");
    if (cut == std::string::npos) return path;
    return cut <= 2 && path.size() > 1 && path[1] == ':' ? path.substr(0, cut + 1) : path.substr(0, cut);
}
std::string name_of(std::string path) {
    while (path.size() > 1 && (path.back() == '\\' || path.back() == '/')) path.pop_back();
    const size_t cut = path.find_last_of("\\/");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

void open_folder(const std::string &path) {
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", wide(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    port::open_path(port::path_utf8(path));
#endif
}

bool delete_tree(const std::wstring &path) {
#ifdef _WIN32
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((path + L"\\*").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = f.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring full = path + L"\\" + name;
            if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                delete_tree(full);
            } else {
                if (f.dwFileAttributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
                if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(full.c_str());
                else DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    return RemoveDirectoryW(path.c_str()) != 0;
#else
    std::error_code ec;   // like the Windows body: links are removed, not followed; false when nothing was there
    const auto n = std::filesystem::remove_all(port::path(path), ec);
    return !ec && n > 0;
#endif
}

// gameupdate.cpp: (status, text); 1 a reason for the player, 3 a file system failure ("[WinError n] ...")
std::pair<int, std::string> game_update(const char *what, const std::string &root, std::vector<std::string> args) {
    Value a;
    a.kind = Value::Array;
    for (auto &s : args) a.items.push_back(Value::text(s));
    const std::string j = json::dump(a, false);
    const port::arg_string r = port::arg(root);
    return text_call([&](char *o, int c) { return un_game_update(what, r.c_str(), j.c_str(), o, c); });
}

// file system errors keep the old "<Python exception name>: <message>" form, picked from the WinError code
std::string os_error(const std::string &text) {
    int code = 0;
    if (text.compare(0, 10, "[WinError ") == 0) code = std::atoi(text.c_str() + 10);
    const char *kind = code == 2 || code == 3 ? "FileNotFoundError" : code == 5 || code == 32 ? "PermissionError"
                     : code == 80 || code == 183 ? "FileExistsError" : "OSError";
    return std::string(kind) + ": " + text;
}

// ------------------------------------------------------------------------------------------------ the install thread

struct Work {
    std::mutex m;
    std::thread thread;
    std::atomic<bool> running{false};
    int status = 0;
    std::string text;
    ~Work() {   // the launcher may close while an install runs: never end the program over a joinable thread
        if (thread.joinable()) thread.detach();
    }
} g_work;

// ------------------------------------------------------------------------------------------------ the answers

struct Request {
    std::string name, root, data_root, user_dir, game_dir, python, script;   // data_root: port.h data_root
    bool game_running = false, wine = false;
    Value games, value, data, answer, steam_accounts;
    long long step = 0;
};

std::string field(const Value &v, const char *key) {
    const Value *f = v.get(key);
    return f && f->kind == Value::String ? f->s : "";
}

Value reply() { return Value::object(); }

Value dialog(const char *kind, const std::string &text, long long step, Value data = Value::object()) {
    Value d = Value::object();
    d.set("kind", Value::text(kind));
    d.set("title", Value::text(APP_TITLE));
    d.set("text", Value::text(text));
    Value r = reply();
    r.set("dialog", std::move(d));
    r.set("step", Value::integer(step));
    r.set("data", std::move(data));
    return r;
}

// a file or folder dialog (no file type filters: the PKG pickers that used them are gone)
Value file_dialog(const char *kind, const std::string &title, const std::string &initialdir, long long step,
                  Value data = Value::object()) {
    Value d = Value::object();
    d.set("kind", Value::text(kind));
    d.set("title", Value::text(title));
    d.set("text", Value::text(""));
    d.set("initialdir", Value::text(initialdir));
    Value types;
    types.kind = Value::Array;
    d.set("filetypes", std::move(types));
    Value r = reply();
    r.set("dialog", std::move(d));
    r.set("step", Value::integer(step));
    r.set("data", std::move(data));
    return r;
}

Value done() {
    Value r = reply();
    r.set("done", Value::boolean(true));
    return r;
}

// a last message, then done: the launcher shows it and calls again with the step -1
Value finally(const char *kind, const std::string &text) { return dialog(kind, text, -1); }

Value with(Value r, const char *key, Value v) {
    r.set(key, std::move(v));
    return r;
}

Value config_change(std::initializer_list<std::pair<const char *, Value>> changes) {
    Value c = Value::object();
    for (auto &x : changes) c.set(x.first, x.second);
    return c;
}

bool answered_yes(const Request &q) { return q.answer.truthy(); }
std::string answered_path(const Request &q) { return q.answer.kind == Value::String ? q.answer.s : ""; }

// the newest of the games' boot.log files' folder, else the analysis folder
Value open_logs(const Request &q) {
    std::string best;
#ifdef _WIN32
    FILETIME best_time{};
    for (const char *folder : {"uncharted", "big2-ps4_Shipping", "big3-ps4_Shipping", "tlou"}) {
        const std::string log = q.data_root + "\\analysis\\" + folder + "\\boot.log";
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (!GetFileAttributesExW(wide(log).c_str(), GetFileExInfoStandard, &a)) continue;
        if (best.empty() || CompareFileTime(&a.ftLastWriteTime, &best_time) > 0) {
            best = log;
            best_time = a.ftLastWriteTime;
        }
    }
#else
    std::filesystem::file_time_type best_time{};
    for (const char *folder : {"uncharted", "big2-ps4_Shipping", "big3-ps4_Shipping", "tlou"}) {
        const std::string log = q.data_root + "/analysis/" + folder + "/boot.log";
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(port::path_utf8(log), ec);
        if (ec) continue;
        if (best.empty() || t > best_time) {
            best = log;
            best_time = t;
        }
    }
#endif
#ifdef _WIN32
    open_folder(best.empty() ? q.data_root + "\\analysis" : parent_of(best));
#else
    open_folder(best.empty() ? q.data_root + "/analysis" : parent_of(best));
#endif
    return done();
}

// a folder or file (the Multiplayer tabs' Open buttons): itself when it is there, else the folder it would be in
Value open_folder(const Request &q) {
    const std::string path = q.value.kind == Value::String ? q.value.s : "";
    const std::string target = exists(path) ? path : parent_of(path);
    if (!target.empty() && exists(target)) open_folder(target);
    return done();
}

Value open_saves(const Request &q) {
    const std::string saves = q.user_dir + "\\savedata";
    open_folder(exists(saves) ? saves : q.user_dir);
    return done();
}

// Import PS4 save (GitHub #111; the work is in ps4save.cpp): a save the player decrypted with their own console, for
// the selected game ("value": {"game": u1 | u2 | u3 | tlou, "profile": its save profile})
std::string game_name(const Request &q, const std::string &number_or_key) {
    const std::string key = number_or_key.size() == 1 ? "u" + number_or_key : number_or_key;
    for (auto &g : q.games.items)
        if (field(g, "key") == key) return field(g, "name");
    return key == "u1" ? "Uncharted: Drake's Fortune" : key == "u2" ? "Uncharted 2: Among Thieves"
         : key == "u3" ? "Uncharted 3: Drake's Deception" : key == "tlou" ? "The Last of Us Remastered" : "this game";
}

Value ps4_save(const Request &q, const char *op, const std::string &folder) {
    Value r = Value::object();
    r.set("op", Value::text(op));
    r.set("folder", Value::text(folder));
    r.set("user_dir", Value::text(q.user_dir));
    r.set("game_dir", Value::text(q.game_dir));
    r.set("game", Value::text(field(q.value, "game")));
    r.set("profile", Value::text(field(q.value, "profile")));
    const std::string j = json::dump(r, false);
    Value out;
    json::parse(text_call([&](char *o, int c) { return un_ps4_save(j.c_str(), o, c); }).second, out);
    return out;
}

std::string joined(const Value *list, const char *separator) {
    std::string s;
    if (list)
        for (auto &i : list->items) s += (s.empty() ? "" : separator) + i.s;
    return s;
}

std::string save_lines(const Value &found) {
    std::string lines;
    if (const Value *saves = found.get("saves"))
        for (auto &s : saves->items) {
            const std::string title = field(s, "title"), sub = field(s, "subtitle");
            lines += "\n" + field(s, "dir") + (title.empty() ? "" : ": " + title) + (sub.empty() ? "" : " - " + sub);
        }
    return lines;
}

const char *const EXPORT_FIRST = "PS4 saves are locked to the console they were made on, and the launcher can't "
                                  "read them as they are. Export the save on your own PS4 or PS5 first (with a save "
                                  "tool that exports saves as plain files), then pick the exported folder: it holds the "
                                  "save's files and sce_sys/param.sfo.";

Value import_ps4_save(const Request &q) {
    const std::string game = field(q.value, "game"), name = game_name(q, game);
    if (q.step == 0) {
        if (game != "u1" && game != "u2" && game != "u3" && game != "tlou") return finally("info", "Pick a game first.");
        if (q.game_running) return finally("warning", "Please close the game first.");
        return file_dialog("directory", "Pick the exported PS4 save of " + name + " (the folder with sce_sys/param.sfo)",
                           "", 1);
    }
    const std::string folder = q.step == 1 ? answered_path(q) : field(q.data, "folder");
    if (folder.empty()) return done();
    if (q.step == 1) {
        const Value found = ps4_save(q, "check", folder);
        const std::string kind = field(found, "kind");
        if (kind == "encrypted") return finally("error", std::string("This save is still locked to its console.\n\n") + EXPORT_FIRST);
        if (kind == "game_folder")
            return finally("error", "That is a game folder, not a save. Pick the folder of a save: it holds the save's "
                                    "files and sce_sys/param.sfo.");
        if (kind == "other_game") {
            std::string names;
            if (const Value *g = found.get("games"))
                for (auto &n : g->items) names += (names.empty() ? "" : " and ") + game_name(q, n.s);
            return finally("error", "This folder holds saves of " + names + ", not of " + name + ". Select " + names +
                                        " in the launcher first, then import again.");
        }
        if (kind == "other_title")
            return finally("error", "This save belongs to another game (" + joined(found.get("titles"), ", ") +
                                        "), not to " + (game == "tlou" ? name + " of the region you have." : std::string("Uncharted: The Nathan Drake Collection.")));
        if (kind == "bad_name")
            return finally("error", "The save's name (" + joined(found.get("names"), ", ") + ") can't be used as a save "
                                    "folder.");
        if (kind == "twice")
            return finally("error", "The folder holds more than one save named " + joined(found.get("names"), ", ") +
                                        ". Pick the folder of the one you want.");
        if (kind == "no_game_dir")
            return finally("warning", "Set the game folder first (SETUP): the saves go where your copy of the game "
                                      "looks for them.");
        if (kind != "found")
            return finally("error", "No PS4 save was found in that folder. Pick the folder of an exported save: it "
                                    "holds the save's files and sce_sys/param.sfo.\n\n" + std::string(EXPORT_FIRST));
        Value data = Value::object();
        data.set("folder", Value::text(folder));
        return dialog("yesno", "Import these saves into " + name + " (save profile " +
                                   (field(q.value, "profile").empty() ? "1" : field(q.value, "profile")) + ")?\n" +
                                   save_lines(found) + "\n\nA save on this PC with the same name is not lost: it is "
                                   "moved to a backup folder first.", 2, data);
    }
    if (q.step != 2 || !answered_yes(q)) return done();
    if (q.game_running) return finally("warning", "Please close the game first.");
    const Value result = ps4_save(q, "import", folder);
    const std::string kind = field(result, "kind");
    if (kind == "failed")
        return finally("error", "The save could not be imported; your saves on this PC are unchanged:\n" +
                                    field(result, "error"));
    if (kind != "imported") return finally("error", "The save could not be imported. Pick it again.");
    const std::string backup = field(result, "backup");
    return finally("info", "Imported into " + name + ":" + save_lines(result) + "\n\nThey are in " +
                               field(result, "target") + "." +
                               (backup.empty() ? "" : "\n\nThe saves they replaced are in " + backup + "."));
}

Value clear_cache(const Request &q) {
    const std::string cache = q.user_dir + "\\cache";
    if (q.step == 0) {
        if (!exists(cache)) return finally("info", "No shader cache has been built yet.");
        if (q.game_running) return finally("warning", "Please close the game first.");
        return dialog("yesno", "Clear the shader cache?\n\nThe shaders get rebuilt the next time you play, so "
                               "expect some stutter until that is done.", 1);
    }
    if (!answered_yes(q)) return done();
    delete_tree(wide(cache));
    return finally("info", "The shader cache is cleared.");
}

Value game_folder_change(const Request &q, const std::string &folder) {
    Value c = config_change({{"game_dir", Value::text(folder)}});
    if (q.wine) c.set("game_dir_unix", system_answer("unix_path", folder).empty() ? Value::null()
                                                                                  : Value::text(system_answer("unix_path", folder)));
    return c;
}

Value choose_game_dir(const Request &q) {
    if (q.step == 0)
        return file_dialog("directory", "Pick the game folder (it contains eboot.bin and sce_sys)",
                           exists(q.game_dir) ? q.game_dir : q.data_root, 1);
    if (q.step == 1) {
        const std::string folder = answered_path(q);
        if (folder.empty()) return with(done(), "result", Value::boolean(false));
        if (!is_game_dir(folder))
            return with(dialog("error", "eboot.bin and sce_sys/param.sfo are not in that folder.\n\nPick the top "
                                        "folder of the game (CUSA02344).", 2), "result", Value::boolean(false));
        return with(with(done(), "config", game_folder_change(q, folder)), "result", Value::boolean(true));
    }
    return with(done(), "result", Value::boolean(false));
}

Value choose_update_folder(const Request &q) {
    if (q.step == 0) {
        if (q.game_running) return finally("warning", "Please close the game first.");
        if (!is_game_dir(q.game_dir)) return finally("warning", "Set the game folder first (Change game folder).");
        Value d = file_dialog("directory", "Pick the unpacked update 1.02 folder", "", 1);
        return d;
    }
    const std::string folder = answered_path(q);
    if (folder.empty()) return done();
    auto r = game_update("check_folder", q.root, {folder, q.game_dir});
    if (r.first == 1) return finally("error", "That folder doesn't work as the update:\n" + r.second);
    if (r.first != 0) return finally("error", "That folder doesn't work as the update:\n" + (r.first == 3 ? os_error(r.second) : r.second));
    const std::string version = system_answer("app_version", r.second);
    return with(finally("info", "Update " + (version.empty() ? std::string("?") : version) + " will be used from now on:\n" +
                                    r.second),
                "config", config_change({{"update_dir", Value::text(r.second)}}));
}

std::vector<std::string> lines_of(const std::string &text) {   // str.splitlines()
    std::vector<std::string> lines;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find_first_of("\r\n", at);
        if (end == std::string::npos) end = text.size();
        lines.push_back(text.substr(at, end - at));
        at = end + (text.compare(end, 2, "\r\n") == 0 ? 2 : 1);
    }
    return lines;
}

Value check_game_files(const Request &q) {
    const port::arg_string r = port::arg(q.root), g = port::arg(q.game_dir);
    std::string out(1 << 20, '\0');
    int status = un_check_game_files(r.c_str(), g.c_str(), &out[0], (int)out.size());
    if (status < 0) {
        out.assign(-status, '\0');
        status = un_check_game_files(r.c_str(), g.c_str(), &out[0], (int)out.size());
    }
    out.resize(std::strlen(out.c_str()));
    const std::vector<std::string> lines = lines_of(out);
    auto joined = [](const std::vector<std::string> &l, size_t from, size_t count) {
        std::string s;
        for (size_t i = from; i < l.size() && i < from + count; ++i) s += (i > from ? "\n" : "") + l[i];
        return s;
    };
    if (status == 2) return finally("error", "The file check could not be done:\n\n" + joined(lines, 0, lines.size()));
    if (status == 0) return finally("info", "All game files are present.\n\n" + (lines.empty() ? std::string() : lines[0]));
    if (status == 3)
        return finally("error", "This is not a copy of Uncharted: The Nathan Drake Collection, or most of it is missing.\n\n" +
                                (lines.empty() ? std::string() : lines[0]));
    const size_t problems = lines.size() > 1 ? lines.size() - 1 : 0;
    std::string shown = joined(lines, 1, 15);
    if (problems > 15) shown += "\n... and " + std::to_string(problems - 15) + " more";
    return finally("error", "Some game files are missing or wrong, and the game will stop when it reaches them. "
                            "Unpack or dump the base game again.\n\n" + (lines.empty() ? std::string() : lines[0]) + "\n\n" + shown);
}

// Steam's text requests (steam.cpp): rows of tab-separated fields
std::pair<int, std::string> steam_request(int (*fn)(const char *, char *, int), const std::vector<std::vector<std::string>> &rows) {
    std::string text;
    for (auto &row : rows) {
        for (size_t i = 0; i < row.size(); ++i) text += (i ? "\t" : "") + row[i];
        text += "\n";
    }
    return text_call([&](char *o, int c) { return fn(text.c_str(), o, c); });
}

std::vector<std::string> split_tabs(const std::string &line) {
    std::vector<std::string> f;
    size_t at = 0;
    while (true) {
        size_t end = line.find('\t', at);
        f.push_back(line.substr(at, end == std::string::npos ? std::string::npos : end - at));
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return f;
}

#ifndef _WIN32
std::string launcher_icon(const std::string &root) {
    return text_call([&](char *o, int c) { return un_launcher_icon(root.c_str(), o, c); }).second;
}
#endif

Value add_to_steam(const Request &q) {
    const bool per_game = q.value.truthy();
    if (q.step == 1 && !answered_yes(q)) return done();   // Retry / Cancel on "Steam is open"
    if (q.step <= 1) {
        if (un_steam_running())
            return dialog("retrycancel", "Steam is running. It rewrites its game list when it quits, which would "
                                         "undo anything added now.\n\nQuit Steam fully (Steam menu -> Exit, or "
                                         "right-click its tray icon -> Exit) and then press Retry.", 1);
    }
    if (q.step > 1) return done();
#ifdef _WIN32
    std::vector<std::vector<std::string>> rows = {{"root", q.root}, {"starter", q.root + "\\UCMR_Launcher.exe"},
                                                  {"python", q.python}, {"script", q.script}};
#else   // the package's start script (tools/linux_starter), or the AppImage the launcher runs from (shortcuts.cpp)
    std::string image;
    const std::string starter = port::env("APPIMAGE", image) && !image.empty() && image[0] == '/' && exists(image)
                                    ? image : q.root + "/UCMR_Launcher";
    std::vector<std::vector<std::string>> rows = {{"root", parent_of(starter)}, {"starter", starter},
                                                  {"python", q.python}, {"script", q.script}};
#endif
    std::vector<std::string> names = {APP_TITLE, OLD_APP_TITLE};
    for (auto &g : q.games.items) names.push_back(field(g, "name"));
    if (per_game) {
        rows.push_back({"per_game"});
        for (auto &g : q.games.items) rows.push_back({"game", field(g, "key"), field(g, "name")});
    }
    auto targets = steam_request(un_steam_targets, rows);
    std::vector<std::vector<std::string>> add;
    for (auto &line : lines_of(targets.second))
        if (!line.empty()) {
            std::vector<std::string> row = {"target"};
            for (auto &f : split_tabs(line)) row.push_back(f);
            add.push_back(row);
        }
    for (auto &n : names) add.push_back({"name", n});
#ifdef _WIN32
    add.push_back({"icon", q.root + "\\launcher\\assets\\UCMR.ico"});
#else   // Steam on Linux shows a PNG icon (the launcher's 256x256 icon, copied where it stays: shortcuts.cpp)
    add.push_back({"icon", launcher_icon(q.root)});
#endif
    const bool pictures = is_game_dir(q.game_dir);
    if (pictures) add.push_back({"game_dir", q.game_dir});
    for (auto &g : q.games.items)   // a game with a folder of its own: its own pictures
        if (!field(g, "dir").empty()) add.push_back({"game_dir_of", field(g, "name"), field(g, "dir")});
    for (auto &a : q.steam_accounts.items)
        if (a.items.size() == 2) add.push_back({"account", a.items[0].s, a.items[1].s});
    auto result = steam_request(un_steam_add, add);
    if (result.first == 1) {
        std::string text = "Steam isn't set up on this PC (Steam's userdata has no account folder). Install Steam, "
                           "sign in once, and try again.";
        if (q.wine) text += "\n\nOn Linux, use Steam's own Games -> Add a Non-Steam Game to My Library to add the "
                            "launcher.";
        return finally("error", text);
    }
    if (result.first == 2)
        return finally("error", "Reading Steam's non-Steam shortcuts failed; nothing was changed:\n" + result.second);
    if (result.first != 0) return finally("error", "Steam's game list could not be saved:\n" + result.second);
    std::string lines, backups;
    for (auto &line : lines_of(result.second)) {
        if (line.empty()) continue;
        const std::vector<std::string> f = split_tabs(line);   // account, folder, name, file, backup, added, updated, removed
        if (f.size() < 10) continue;
        const std::string who = !f[2].empty() ? f[2] + " (" + name_of(f[1]) + ")" : "Steam account " + name_of(f[1]);
        std::string changes;
        for (auto &c : {std::make_pair(f[5], "added"), std::make_pair(f[6], "updated"), std::make_pair(f[7], "replaced")})
            if (std::atoi(c.first.c_str())) changes += (changes.empty() ? "" : ", ") + std::to_string(std::atoi(c.first.c_str())) + " " + c.second;
        lines += (lines.empty() ? "" : "\n") + who + ": " + changes;
        if (!f[4].empty()) backups += (backups.empty() ? "" : "\n") + f[4];
    }
    const std::string added = per_game ? "all three games" :std::string("\"") + APP_TITLE + "\"";
    const std::string pictures_text = pictures ? "The library artwork is taken from your game files."
                                               : "No library artwork yet: set the game folder, then add again.";
    return finally("info", "Added " + added + " to Steam:\n" + lines + "\n\n" + pictures_text +
                               (backups.empty() ? "" : "\n\nA copy of the old list is at:\n" + backups) +
                               "\n\nOpen Steam again: " + (per_game ? "they are" : "it is") + " in your Library now.");
}

Value run(const Request &q) {
    if (q.step == -1) return done();   // after a last message
    if (q.name == "open_logs") return open_logs(q);
    if (q.name == "open_saves") return open_saves(q);
    if (q.name == "open_folder") return open_folder(q);
    if (q.name == "clear_cache") return clear_cache(q);
    if (q.name == "import_ps4_save") return import_ps4_save(q);
    if (q.name == "choose_game_dir") return choose_game_dir(q);
    if (q.name == "choose_update_folder") return choose_update_folder(q);
    if (q.name == "check_game_files") return check_game_files(q);
    if (q.name == "add_to_steam") return add_to_steam(q);
    return done();
}

}  // namespace

extern "C" {

UN_API int un_action(const char *request_json, char *out, int cap) {
    Value v;
    if (!json::parse(request_json ? request_json : "{}", v) || !v.is_object()) return 3;
    Request q;
    q.name = field(v, "name");
    if (const Value *s = v.get("step")) q.step = s->i;
    if (const Value *d = v.get("data")) q.data = *d;
    if (const Value *a = v.get("answer")) q.answer = *a;
    if (const Value *x = v.get("value")) q.value = *x;
    const Value none = Value::object();
    const Value &st = v.get("state") && v.get("state")->is_object() ? *v.get("state") : none;
    q.root = field(st, "root");
    q.data_root = field(st, "data");
    if (q.data_root.empty()) q.data_root = q.root;
    q.user_dir = field(st, "user_dir");
    q.game_dir = field(st, "game_dir");
    q.python = field(st, "python");
    q.script = field(st, "script");
    q.game_running = st.get("game_running") && st.get("game_running")->truthy();
    q.wine = st.get("wine") && st.get("wine")->truthy();
    if (const Value *g = st.get("games")) q.games = *g;
    if (const Value *a = st.get("steam_accounts")) q.steam_accounts = *a;   // tests: made-up accounts [[folder, name]]
    return give(json::dump(run(q), false), out, cap);
}

UN_API int un_action_poll(char *out, int cap) {
    Value r = Value::object();
    r.set("running", Value::boolean(g_work.running.load()));
    std::string step(1024, '\0');
    if (un_game_update_step(&step[0], (int)step.size()) == 0) step.resize(std::strlen(step.c_str()));
    else step.clear();
    r.set("text", Value::text(step));
    return give(json::dump(r, false), out, cap);
}

}  // extern "C"
