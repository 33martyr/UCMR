// shortcuts.cpp - TOOLS' desktop shortcuts, part of uncharted_native.dll: the launcher's, and one per game that starts it
// directly ("UCMR_Launcher.exe --play u1"). Made with Windows' shell link object (IShellLinkW), as the launcher's
// PowerShell script made them through WScript.Shell before.
//
//   un_shortcuts(root, request_json, out, cap)
//     request: {"which": "launcher" | "games", "games": [{"key", "name"}] (for "games"), "python": the Python that runs
//     the launcher and "script" its .pyw (used when the package has no "UCMR_Launcher.exe"), "folder": where the
//     shortcuts go (default: the Desktop, SHGetKnownFolderPath as system.cpp finds it)}
//     out: {"kind": "info" | "error", "text": what to tell the player}
#include "native.h"
#include "json.h"
#include "port.h"

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cstring>
#include <string>
#include <vector>

namespace {

using json::Value;

int give(const std::string &s, char *out, int cap) {
    if ((int)s.size() + 1 > cap) return -(int)(s.size() + 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
    return 0;
}

std::wstring wide(const std::string &s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
std::string utf8(const std::wstring &w) {
    if (w.empty()) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

bool is_file(const std::wstring &p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string why(HRESULT hr) {
    wchar_t *text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   (DWORD)hr, 0, (LPWSTR)&text, 0, nullptr);
    std::wstring w = text ? text : L"";
    if (text) LocalFree(text);
    while (!w.empty() && (w.back() == L'\n' || w.back() == L'\r' || w.back() == L' ' || w.back() == L'.')) w.pop_back();
    char code[16];
    wsprintfA(code, "0x%08X", (unsigned)hr);
    return w.empty() ? std::string("error ") + code : utf8(w) + " (" + code + ")";
}

// one .lnk; "" when saved, else why not
std::string save_link(const std::wstring &link, const std::wstring &target, const std::wstring &args, const std::wstring &dir,
                      const std::wstring &icon, const std::wstring &description) {
    IShellLinkW *shell = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void **)&shell);
    if (FAILED(hr)) return why(hr);
    shell->SetPath(target.c_str());
    shell->SetArguments(args.c_str());
    shell->SetWorkingDirectory(dir.c_str());
    shell->SetIconLocation(icon.c_str(), 0);
    shell->SetDescription(description.c_str());
    IPersistFile *file = nullptr;
    hr = shell->QueryInterface(IID_IPersistFile, (void **)&file);
    if (SUCCEEDED(hr)) {
        hr = file->Save(link.c_str(), TRUE);
        file->Release();
    }
    shell->Release();
    return SUCCEEDED(hr) ? "" : why(hr);
}

std::string desktop() {
    std::string out(1 << 12, '\0');
    if (un_system("desktop", L"", &out[0], (int)out.size()) != 0) return "";
    out.resize(std::strlen(out.c_str()));
    return out;
}

Value shortcuts(const std::wstring &root, const Value &request) {
    auto text = [&](const char *key) { const Value *v = request.get(key); return v && v->kind == Value::String ? v->s : ""; };
    const std::string which = text("which");
    std::string folder = text("folder");
    if (folder.empty()) folder = desktop();
    const std::wstring starter = root + L"\\UCMR_Launcher.exe";
    // what the link runs: "UCMR_Launcher.exe" in a release package; in a checkout without it, pythonw (or
    // python) with the launcher's .pyw as its argument
    std::wstring target = starter, base_args;
    if (!is_file(starter)) {
        const std::wstring python = wide(text("python"));
        const std::wstring pythonw = python.substr(0, python.find_last_of(L"\\/") + 1) + L"pythonw.exe";
        target = is_file(pythonw) ? pythonw : python;
        base_args = L"\"" + wide(text("script")) + L"\"";
    }
    const std::wstring icon = root + L"\\launcher\\assets\\UCMR.ico";
    struct Link { std::string name, description, play; };
    std::vector<Link> links;
    if (which == "games") {
        if (const Value *games = request.get("games"))
            for (auto &g : games->items) {
                const Value *k = g.get("key"), *n = g.get("name");
                if (!k || !n) continue;
                std::string name = n->s;
                for (size_t at; (at = name.find(':')) != std::string::npos;) name.replace(at, 1, " -");
                links.push_back({name, n->s + " (opens directly)", k->s});
            }
    } else {
        links.push_back({"UCMR", "UCMR", ""});
    }
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::vector<std::string> made, failed;
    std::string first_link;
    for (auto &l : links) {
        const std::wstring link = wide(folder) + L"\\" + wide(l.name) + L".lnk";
        std::wstring args = base_args;
        if (!l.play.empty()) args = (args.empty() ? L"" : args + L" ") + L"--play " + wide(l.play);
        const std::string error = save_link(link, target, args, root, icon, wide(l.description));
        if (error.empty()) {
            made.push_back(l.name + ".lnk");
            if (first_link.empty()) first_link = utf8(link);
        } else {
            failed.push_back(l.name + ".lnk: " + error);
        }
    }
    if (SUCCEEDED(init)) CoUninitialize();
    Value out = Value::object();
    auto lines = [](const std::vector<std::string> &v) {
        std::string s;
        for (size_t i = 0; i < v.size(); ++i) s += (i ? "\n" : "") + v[i];
        return s;
    };
    if (!failed.empty()) {
        out.set("kind", Value::text("error"));
        out.set("text", Value::text((which == "games" ? "The shortcuts couldn't be created:\n" : "The shortcut couldn't be created:\n") +
                                    lines(failed)));
    } else if (which == "games") {
        out.set("kind", Value::text("info"));
        out.set("text", Value::text("These shortcuts are now on your desktop:\n" + lines(made) +
                                    "\n\nEach one opens its game right away with the launcher's settings. A command "
                                    "prompt does the same with \"UCMR_Launcher.exe\" --play u1 (or u2, u3, tlou)."));
    } else {
        out.set("kind", Value::text("info"));
        out.set("text", Value::text("The shortcut is on your desktop:\n" + first_link));
    }
    return out;
}

}  // namespace

extern "C" {

UN_API int un_shortcuts(const un_path_char *root, const char *request_json, char *out, int cap) {
    Value request;
    if (!json::parse(request_json ? request_json : "{}", request) || !request.is_object()) return 3;
    return give(json::dump(shortcuts(port::wtext(root, L"."), request), false), out, cap);
}

}  // extern "C"

#else   // Linux: the same shortcuts as freedesktop .desktop files (docs/WINDOWS-DEPENDENCIES.md §4.1)

#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;
using json::Value;

int give(const std::string &s, char *out, int cap) {
    if ((int)s.size() + 1 > cap) return -(int)(s.size() + 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
    return 0;
}

// A value of a desktop entry key: its backslash, newline, tab and carriage return escaped (freedesktop Desktop Entry
// Specification, "Possible value types": string).
std::string entry_text(const std::string &s) {
    std::string o;
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\t') o += "\\t";
        else if (c == '\r') o += "\\r";
        else o += c;
    }
    return o;
}

// One argument of the Exec key: quoted when it holds a reserved character, with ", `, $ and \ escaped inside the quotes;
// a % is doubled (it would start a field code). The string escaping of entry_text applies on top (the specification's
// "four backslashes" for a literal one inside quotes).
std::string exec_arg(const std::string &a) {
    const bool quote = a.empty() || a.find_first_of(" \t\n\"'\\><~|&;$*?#()`") != std::string::npos;
    std::string o = quote ? "\"" : "";
    for (char c : a) {
        if (quote && (c == '"' || c == '`' || c == '$' || c == '\\')) o += '\\';
        o += c;
        if (c == '%') o += '%';
    }
    if (quote) o += '"';
    return o;
}

std::string desktop() {
    std::string out(1 << 12, '\0');
    if (un_system("desktop", "", &out[0], (int)out.size()) != 0) return "";
    out.resize(std::strlen(out.c_str()));
    return out;
}

// the text of one .desktop file; extra: more "Key=value\n" lines
std::string entry(const std::string &name, const std::string &comment, const std::vector<std::string> &exec,
                  const fs::path &dir, const fs::path &icon, const std::string &extra = "") {
    std::string command;
    for (const std::string &a : exec) command += (command.empty() ? "" : " ") + exec_arg(a);
    return "[Desktop Entry]\nType=Application\nVersion=1.0\nName=" + entry_text(name) + "\nComment=" +
           entry_text(comment) + "\nExec=" + entry_text(command) + "\nPath=" + entry_text(port::utf8(dir)) +
           "\nIcon=" + entry_text(port::utf8(icon)) + "\nTerminal=false\nCategories=Game;\n" + extra;
}

// one .desktop file; "" when saved, else why not
std::string save_entry(const fs::path &file, const std::string &text) {
    {
        std::ofstream f(file, std::ios::binary | std::ios::trunc);
        if (!f) return std::strerror(errno);
        f << text;
        if (!f.flush()) return std::strerror(errno);
    }
    // desktops start a .desktop file from the desktop folder only when it is executable
    std::error_code ec;
    fs::permissions(file, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
                              fs::perms::others_exec, fs::perm_options::replace, ec);
    return ec ? ec.message() : "";
}

// What the shortcuts and the menu entry start: the AppImage when the launcher runs from one ($APPIMAGE, which its
// runtime sets: the folder the launcher runs from is mounted only while it runs), else the package's start script
// (tools/linux_starter), as UCMR_Launcher.exe on Windows.
fs::path starter_file(const fs::path &root) {
#ifdef __APPLE__
    // macOS: the app's own program (the package's files are UCMR.app/Contents/Resources/UCMR)
    return root.parent_path().parent_path() / "MacOS" / "UCMRLauncher";
#endif
    std::string image;
    std::error_code ec;
    if (port::env("APPIMAGE", image) && !image.empty() && image[0] == '/' &&
        fs::is_regular_file(port::path_utf8(image), ec))
        return port::path_utf8(image);
    return root / "UCMR_Launcher";
}

// $XDG_DATA_HOME, else ~/.local/share (XDG Base Directory Specification: a relative value is ignored); "" without HOME
fs::path data_home() {
    std::string data, home;
    if (port::env("XDG_DATA_HOME", data) && !data.empty() && data[0] == '/') return port::path_utf8(data);
    if (port::env("HOME", home) && !home.empty() && home[0] == '/') return port::path_utf8(home) / ".local" / "share";
    return {};
}

bool read_file(const fs::path &file, std::string &out) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return !f.bad();
}

// The launcher's icon (256 x 256) in the player's icon folder, copied there when missing or different: the package's
// folder can move, and an AppImage's is gone once it stops. The package's own copy when the copy can't be made.
fs::path icon_file(const fs::path &root) {
    const fs::path own = root / "launcher" / "assets" / "icon.png", data = data_home();
    std::string bytes, there;
    if (data.empty() || !read_file(own, bytes)) return own;
    const fs::path dir = data / "icons" / "hicolor" / "256x256" / "apps", copy = dir / "ucmr-launcher.png";
    if (read_file(copy, there) && there == bytes) return copy;
    std::error_code ec;
    fs::create_directories(dir, ec);
    {
        std::ofstream f(copy, std::ios::binary | std::ios::trunc);
        if (!(f << bytes) || !f.flush()) return own;
    }
    return copy;
}

// a text's FNV-1a 64 as 16 hex digits: which menu entry text the launcher wrote last (menu_entry)
std::string text_hash(const std::string &text) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : text) h = (h ^ c) * 0x100000001b3ull;
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
    return hex;
}

// The launcher's entry in the desktop's application menu ($XDG_DATA_HOME/applications/UCMR_Launcher.desktop, the name
// the window gives itself in main.cpp, so a Wayland desktop shows its icon too). Made at the first start, and written
// again when this version's entry differs (the package moved, a new version's entry) while the file is still the one
// the launcher wrote last. <user>/menu-entry.txt records that it was made and the text written ("entry: <hash>"): once
// the player removed the entry it isn't made again, and once the player (a menu editor hiding it: NoDisplay=true) or
// another install changed it, it is left as it is. 0 made or up to date, 1 not made (no package or no home folder,
// removed or changed by the player), 2 couldn't be written.
#ifdef __APPLE__
// macOS: UCMR.app is its own entry (Launchpad, Applications, Spotlight); a shortcut that opens one game is a small app
// of its own on the desktop, whose program starts UCMR's with --play (a Finder alias can't pass arguments). "" when it
// was made, else why not.
std::string mini_app(const fs::path &file, const std::string &name, const fs::path &starter, const std::string &play,
                     const fs::path &icons) {
    std::error_code ec;
    fs::remove_all(file, ec);
    fs::create_directories(file / "Contents" / "MacOS", ec);
    fs::create_directories(file / "Contents" / "Resources", ec);
    if (ec) return ec.message();
    auto xml = [](const std::string &t) {
        std::string o;
        for (char c : t) o += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : std::string(1, c);
        return o;
    };
    std::string id;
    for (char c : play) id += (char)std::tolower((unsigned char)c);
    const std::string plist =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n"
        "\t<key>CFBundleExecutable</key>\n\t<string>play</string>\n"
        "\t<key>CFBundleIconFile</key>\n\t<string>UCMR</string>\n"
        "\t<key>CFBundleIdentifier</key>\n\t<string>io.github.uc_resurrected.UCMR.play-" + id + "</string>\n"
        "\t<key>CFBundleName</key>\n\t<string>" + xml(name) + "</string>\n"
        "\t<key>CFBundlePackageType</key>\n\t<string>APPL</string>\n"
#if defined(__aarch64__)
        "\t<key>LSArchitecturePriority</key>\n\t<array><string>arm64</string></array>\n"   // as the launcher's app
#else
        "\t<key>LSArchitecturePriority</key>\n\t<array><string>x86_64</string></array>\n"
#endif
        "</dict>\n</plist>\n";
    auto quoted = [](const std::string &t) {   // one shell word
        std::string o = "'";
        for (char c : t) o += c == '\'' ? std::string("'\\''") : std::string(1, c);
        return o + "'";
    };
    const std::string script = "#!/bin/sh\nexec " + quoted(port::utf8(starter)) + " --play " + quoted(play) + "\n";
    {
        std::ofstream p(file / "Contents" / "Info.plist", std::ios::binary | std::ios::trunc);
        std::ofstream r(file / "Contents" / "MacOS" / "play", std::ios::binary | std::ios::trunc);
        if (!(p << plist) || !(r << script) || !p.flush() || !r.flush()) return std::strerror(errno);
    }
    fs::permissions(file / "Contents" / "MacOS" / "play", fs::perms::owner_all | fs::perms::group_read |
                    fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec, fs::perm_options::replace, ec);
    fs::copy_file(icons / "UCMR.icns", file / "Contents" / "Resources" / "UCMR.icns", fs::copy_options::overwrite_existing, ec);
    return "";
}
#endif

int menu_entry(const fs::path &root, const fs::path &user) {
#ifdef __APPLE__
    (void)root;
    (void)user;
    return 0;   // the app is its own entry
#endif
    const fs::path start = starter_file(root), data = data_home();
    std::error_code ec;
    if (!fs::is_regular_file(start, ec) || data.empty()) return 1;
    const fs::path dir = data / "applications", file = dir / "UCMR_Launcher.desktop", mark = user / "menu-entry.txt";
    const std::string text = entry("UCMR Launcher", "Uncharted Collection Multiplayer Resurrected", {port::utf8(start)},
                                   start.parent_path(), icon_file(root),
                                   "GenericName=Game launcher\nStartupWMClass=UCMRLauncher\nTryExec=" +
                                       entry_text(port::utf8(start)) + "\n");   // TryExec: gone from the menu with its file
    std::string there, record;
    const bool exists = read_file(file, there), made = read_file(mark, record);
    const size_t at = record.find("entry: ");
    const std::string written = at == std::string::npos ? "" : record.substr(at + 7, 16);
    auto remember = [&]() {   // the record of the text now in the file
        fs::create_directories(user, ec);
        std::ofstream f(mark, std::ios::binary | std::ios::trunc);
        f << "The launcher made its menu entry (" << port::utf8(file) << "). It doesn't make it again after it was "
             "removed, and leaves it as it is once it was changed; delete this file to have it made at the next start.\n"
             "entry: " << text_hash(text) << "\n";
    };
    if (exists && there == text) {
        if (written != text_hash(text)) remember();
        return 0;
    }
    if (made && (!exists || written != text_hash(there))) return 1;   // removed, or no longer the launcher's
    fs::create_directories(dir, ec);
    if (!save_entry(file, text).empty()) return 2;
    remember();
    return 0;
}

// The game window's entry (Linux). The runtime's window has the app ID GAME_APP_ID (native.h; start.cpp gives the game
// SDL_APP_ID): Wayland desktops (GNOME, KDE) show a window's icon only from the .desktop file named after its app ID,
// X11 ones from the entry whose StartupWMClass matches. So before each start the launcher writes that entry, hidden from
// the menu (NoDisplay), with the launcher's icon (icon_file), the icon the game window has on Windows and macOS (the
// runtime's GOW3_WINDOW_ICON, launcher/assets/window_icon.bmp). Written only when missing or different.
// 0 = the entry is there, 1 = no data folder, 2 = it could not be written.
int game_entry(const fs::path &root) {
#ifdef __APPLE__
    (void)root;
    return 0;   // the runtime's window icon is the Dock icon there
#endif
    const fs::path data = data_home();
    if (data.empty()) return 1;
    const fs::path dir = data / "applications", file = dir / (std::string(GAME_APP_ID) + ".desktop");
    const std::string text = entry("Uncharted", "Uncharted: The Nathan Drake Collection (UCMR)", {port::utf8(starter_file(root))},
                                   root, icon_file(root), std::string("NoDisplay=true\nStartupWMClass=") + GAME_APP_ID + "\n");
    std::string there;
    if (read_file(file, there) && there == text) return 0;
    std::error_code ec;
    fs::create_directories(dir, ec);
    return save_entry(file, text).empty() ? 0 : 2;
}

Value shortcuts(const fs::path &root, const Value &request) {
    auto text = [&](const char *key) { const Value *v = request.get(key); return v && v->kind == Value::String ? v->s : ""; };
    const std::string which = text("which");
    std::string folder = text("folder");
    if (folder.empty()) folder = desktop();
    Value out = Value::object();
    const fs::path starter = starter_file(root);
    std::error_code ec;
    if (!fs::is_regular_file(starter, ec)) {
        out.set("kind", Value::text("error"));
        out.set("text", Value::text("The shortcuts need the package's UCMR_Launcher, which is not in " + port::utf8(root) +
                                    "."));
        return out;
    }
    const fs::path icon = icon_file(root);
    struct Link { std::string name, description, play; };
    std::vector<Link> links;
    if (which == "games") {
        if (const Value *games = request.get("games"))
            for (auto &g : games->items) {
                const Value *k = g.get("key"), *n = g.get("name");
                if (!k || !n) continue;
                std::string name = n->s;
                for (size_t at; (at = name.find(':')) != std::string::npos;) name.replace(at, 1, " -");
                for (char &c : name)
                    if (c == '/') c = '-';
                links.push_back({name, n->s + " (opens directly)", k->s});
            }
    } else {
        links.push_back({"UCMR", "UCMR", ""});
    }
    std::vector<std::string> made, failed;
    std::string first_link;
#ifdef __APPLE__
    // macOS: the launcher as a link to UCMR.app, each game as a small app that starts it (mini_app)
    const fs::path app = starter.parent_path().parent_path().parent_path(), icons = app / "Contents" / "Resources";
    for (auto &l : links) {
        const fs::path file = port::path_utf8(folder) / port::path_utf8(l.name + (l.play.empty() ? "" : ".app"));
        std::string error;
        if (l.play.empty()) {
            std::error_code e;
            if (fs::is_symlink(fs::symlink_status(file, e))) fs::remove(file, e);
            fs::create_directory_symlink(app, file, e);
            if (e) error = e.message();
        } else {
            error = mini_app(file, l.name, starter, l.play, icons);
        }
        const std::string shown = l.name + (l.play.empty() ? "" : ".app");
        if (error.empty()) {
            made.push_back(shown);
            if (first_link.empty()) first_link = port::utf8(file);
        } else {
            failed.push_back(shown + ": " + error);
        }
    }
#else
    for (auto &l : links) {
        const fs::path file = port::path_utf8(folder) / port::path_utf8(l.name + ".desktop");
        std::vector<std::string> exec = {port::utf8(starter)};
        if (!l.play.empty()) exec.insert(exec.end(), {"--play", l.play});
        const std::string error = save_entry(file, entry(l.name, l.description, exec, starter.parent_path(), icon));
        if (error.empty()) {
            made.push_back(l.name + ".desktop");
            if (first_link.empty()) first_link = port::utf8(file);
        } else {
            failed.push_back(l.name + ".desktop: " + error);
        }
    }
#endif
    auto lines = [](const std::vector<std::string> &v) {
        std::string s;
        for (size_t i = 0; i < v.size(); ++i) s += (i ? "\n" : "") + v[i];
        return s;
    };
#ifdef __APPLE__
    const std::string allow;
#else
    const std::string allow = "\n\nSome desktops ask once before they start a new shortcut (\"Allow Launching\").";
#endif
    if (!failed.empty()) {
        out.set("kind", Value::text("error"));
        out.set("text", Value::text((which == "games" ? "The shortcuts couldn't be created:\n" : "The shortcut couldn't be created:\n") +
                                    lines(failed)));
    } else if (which == "games") {
        out.set("kind", Value::text("info"));
        out.set("text", Value::text("These shortcuts are now on your desktop:\n" + lines(made) +
                                    "\n\nEach one opens its game right away with the launcher's settings. A terminal "
                                    "does the same with ./UCMR_Launcher --play u1 (or u2, u3, tlou) in the launcher's folder." +
                                    allow));
    } else {
        out.set("kind", Value::text("info"));
        out.set("text", Value::text("The shortcut is on your desktop:\n" + first_link + allow));
    }
    return out;
}

}  // namespace

extern "C" {

UN_API int un_shortcuts(const un_path_char *root, const char *request_json, char *out, int cap) {
    Value request;
    if (!json::parse(request_json ? request_json : "{}", request) || !request.is_object()) return 3;
    return give(json::dump(shortcuts(port::path_utf8(root && *root ? root : "."), request), false), out, cap);
}

// the launcher's menu entry (menu_entry above), at each start; Linux only
UN_API int un_menu_entry(const un_path_char *root, const un_path_char *user_dir) {
    if (!root || !*root || !user_dir || !*user_dir) return 1;
    return menu_entry(port::path_utf8(root), port::path_utf8(user_dir));
}

// the launcher's icon where it stays (icon_file above: Add to Steam uses it too); Linux only
UN_API int un_launcher_icon(const un_path_char *root, char *out, int cap) {
    return give(port::utf8(icon_file(port::path_utf8(root && *root ? root : "."))), out, cap);
}

// The game window's entry (Linux): see game_entry above
UN_API int un_game_entry(const un_path_char *root) {
    if (!root || !*root) return 1;
    return game_entry(port::path_utf8(root));
}

}  // extern "C"

#endif
