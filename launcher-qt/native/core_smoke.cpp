// core_smoke.cpp - a first check of a built launcher core, for the CI: loads the library and calls functions that
// answer the same on every system (no game, no window, no network).
//   core_smoke <libuncharted_native.so | uncharted_native.dll> <the launcher's folder>
//   core_smoke --online <u3_online.so | .dylib | .dll>: the online library (private files) loads and answers "hello"
// Prints one line per check; the exit code is the number of checks that failed.
#include "native.h"
#include "json.h"
#include "port.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

int failed = 0;

void check(bool ok, const char *what, const std::string &detail = "") {
    std::printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    if (!ok) ++failed;
}

// a text call of the core's convention (native.h); "" when it failed
template <typename Call> std::string text(Call call, int &status) {
    std::string out(1 << 16, '\0');
    status = call(&out[0], (int)out.size());
    if (status < 0) {
        out.assign((size_t)-status, '\0');
        status = call(&out[0], (int)out.size());
    }
    out.resize(std::char_traits<char>::length(out.c_str()));
    return out;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc == 3 && std::string(argv[1]) == "--online") {
        void *online = port::load_library(port::path_utf8(argv[2]));
        auto call = online ? (char *(*)(const char *))port::symbol(online, "u3_online_call") : nullptr;
        auto give_back = online ? (void (*)(char *))port::symbol(online, "u3_online_free") : nullptr;
        check(online && call && give_back && port::symbol(online, "u3_online_end"), "online library: loads, exports");
        if (failed) return failed;
        char *reply = call("{\"op\":\"hello\"}");
        const std::string r = reply ? reply : "";
        give_back(reply);
        check(r.find("\"abi\"") != std::string::npos, "online library: hello", r);
        return failed;
    }
    if (argc != 3) {
        std::fprintf(stderr, "usage: core_smoke <library> <launcher folder>\n");
        return 2;
    }
    void *lib = port::load_library(port::path_utf8(argv[1]));
    if (!lib) {
        std::fprintf(stderr, "core_smoke: %s could not be loaded\n", argv[1]);
        return 2;
    }
    auto version = (int (*)())port::symbol(lib, "un_version");
    auto tables = (int (*)(char *, int))port::symbol(lib, "un_system_tables");
    auto settings = (int (*)(const char *, char *, int))port::symbol(lib, "un_settings_table");
    auto system = (int (*)(const char *, const un_path_char *, char *, int))port::symbol(lib, "un_system");
    auto steam = (int (*)())port::symbol(lib, "un_steam_running");
    auto core_open = port::symbol(lib, "un_core_open");
    check(version && tables && settings && system && steam && core_open, "exports");
    if (failed) return failed;

    check(version() == UN_VERSION, "un_version", std::to_string(version()));
    int status = 0;
    json::Value t;
    const std::string table = text([&](char *o, int c) { return tables(o, c); }, status);
    check(status == 0 && json::parse(table, t) && t.is_object() && t.get("GAMES"), "un_system_tables");
    const std::string defaults = text([&](char *o, int c) { return settings("ini_defaults", o, c); }, status);
    check(status == 0 && defaults.find('\t') != std::string::npos, "un_settings_table ini_defaults");
    std::string expected;
    port::read(port::path_utf8(std::string(argv[2])) / "tools" / "VERSION", expected, 1 << 16);
    while (!expected.empty() && (expected.back() == '\n' || expected.back() == '\r')) expected.pop_back();
    const port::arg_string root = port::arg(std::string(argv[2]));
    const std::string got = text([&](char *o, int c) { return system("launcher_version", root.c_str(), o, c); }, status);
    check(status == 0 && !expected.empty() && got == expected, "un_system launcher_version", got);
    check(steam() == 0 || steam() == 1, "un_steam_running");

    // Multiplayer -> Voice chat of both games: the page rows, what a change saves, what PLAY passes to the game
    auto page = (int (*)(const char *, const char *, char *, int))port::symbol(lib, "un_page");
    auto page_act = (int (*)(const char *, const char *, const char *, const char *, const char *, char *, int))
        port::symbol(lib, "un_page_act");
    auto play_env = (int (*)(const char *, const un_path_char *, char *, int))port::symbol(lib, "un_play_env");
    check(page && page_act && play_env, "voice exports");
    if (failed) return failed;
    const std::string state = "{\"config\": {\"u2mp_voice\": \"ptt\"}, \"ini\": {}}";
    const std::string u2_page = text([&](char *o, int c) { return page("multiplayer", state.c_str(), o, c); }, status);
    check(status == 0 && u2_page.find("native:multiplayer:voice") != std::string::npos &&
              u2_page.find("native:multiplayer:field:voice_key") != std::string::npos,
          "un_page multiplayer: Voice chat rows");
    // the setup steps' names: both games' first step is the PS4 update, the second their game folder
    const std::string u3_page = text([&](char *o, int c) { return page("u3mp", state.c_str(), o, c); }, status);
    for (const std::string *pg : {&u2_page, &u3_page})
        check(pg->find("\"PS4 update 1.02\"") != std::string::npos && pg->find("\"Update 1.02\"") == std::string::npos &&
                  pg->find("\"Game folder\"") != std::string::npos && pg->find("\"Game disc\"") == std::string::npos,
              pg == &u2_page ? "un_page multiplayer: setup step names" : "un_page u3mp: setup step names");
    for (const char *game : {"multiplayer", "u3mp"}) {
        const std::string id = std::string("native:") + game + ":voice";
        const std::string r =
            text([&](char *o, int c) { return page_act(game, id.c_str(), "choice", "\"off\"", state.c_str(), o, c); }, status);
        const std::string key = std::string(game) == "u3mp" ? "u3mp_voice" : "u2mp_voice";
        json::Value v;
        const bool saved = status == 0 && json::parse(r, v) && v.get("config") && v.get("config")->get(key) &&
                           v.get("config")->get(key)->s == "off";
        check(saved, ("un_page_act " + key).c_str(), saved ? "" : r);
    }
    const std::string config = "{\"u2mp_voice\": \"ptt\", \"u2mp_voice_key\": \"V\", \"u2mp_voice_volume\": \"1.5\", "
                               "\"games\": {\"u1\": {\"resolution\": \"1920x1080\", \"multithreaded\": false}, "
                               "\"u2\": {\"resolution\": \"1920x1080\", \"multithreaded\": false}, "
                               "\"u3\": {\"resolution\": \"1920x1080\", \"multithreaded\": false}}}";
    const std::string env = text([&](char *o, int c) { return play_env(config.c_str(), root.c_str(), o, c); }, status);
    json::Value pairs;
    std::string u2_mode, u2_key, u2_volume, u3_mode, settings_file;
    if (status == 0 && json::parse(env, pairs))
        for (const json::Value &p : pairs.items)
            if (p.items.size() == 2 && p.items[1].kind == json::Value::String) {
                const std::string &name = p.items[0].s, &value = p.items[1].s;
                if (name == "UNCHARTED_U2MP_VOICE") u2_mode = value;
                if (name == "UNCHARTED_U2MP_VOICE_PTT_KEY") u2_key = value;
                if (name == "UNCHARTED_U2MP_VOICE_VOLUME") u2_volume = value;
                if (name == "UNCHARTED_VOICE") u3_mode = value;
                if (name == "UNCHARTED_VOICE_SETTINGS") settings_file = value;
            }
    const bool passed = u2_mode == "ptt" && u2_key == "V" && u2_volume == "1.5" && u3_mode == "open";
    check(passed, "un_play_env voice chat", passed ? "" : env.substr(0, 300));
    const std::string name = "voice-settings.txt";
    const size_t n = settings_file.size();
    check(n > name.size() && settings_file.compare(n - name.size(), name.size(), name) == 0 &&
              (settings_file[n - name.size() - 1] == '/' || settings_file[n - name.size() - 1] == '\\'),
          "un_play_env voice settings file", settings_file);

    // Lower video memory use: a row on the Video tab only (not Experimental), Auto unless chosen; PLAY passes the choice
    // as GOW3_LOW_VRAM ("auto" with none stored)
    const std::string vram_state = "{\"config\": {\"game\": \"u3\", \"games\": {\"u3\": {\"resolution\": \"1920x1080\"}}}, "
                                   "\"ini\": {}}";
    const std::string video = text([&](char *o, int c) { return page("graphics", vram_state.c_str(), o, c); }, status);
    check(status == 0 && video.find("native:performance:row:low_vram") != std::string::npos &&
              video.find("Lower video memory use") != std::string::npos,
          "un_page graphics: Lower video memory use row");
    const std::string exp = text([&](char *o, int c) { return page("experimental", vram_state.c_str(), o, c); }, status);
    check(status == 0 && exp.size() > 2 && exp.find("low_vram") == std::string::npos, "un_page experimental: no video memory row");
    {
        const std::string r = text([&](char *o, int c) {
            return page_act("performance", "native:performance:low_vram", "choice", "\"off\"", vram_state.c_str(), o, c);
        }, status);
        json::Value v;
        const bool saved = status == 0 && json::parse(r, v) && v.get("config") && v.get("config")->get("low_vram") &&
                           v.get("config")->get("low_vram")->s == "off";
        check(saved, "un_page_act low_vram", saved ? "" : r);
    }
    auto vram_env = [&](const std::string &cfg) {
        const std::string e = text([&](char *o, int c) { return play_env(cfg.c_str(), root.c_str(), o, c); }, status);
        json::Value ps;
        if (status == 0 && json::parse(e, ps))
            for (const json::Value &p : ps.items)
                if (p.items.size() == 2 && p.items[0].s == "GOW3_LOW_VRAM") return p.items[1].s;
        return std::string("(none)");
    };
    check(vram_env(config) == "auto", "un_play_env: GOW3_LOW_VRAM auto by default", vram_env(config));
    check(vram_env("{\"low_vram\": \"on\", " + config.substr(1)) == "1", "un_play_env: GOW3_LOW_VRAM on");
    check(vram_env("{\"low_vram\": \"off\", " + config.substr(1)) == "0", "un_play_env: GOW3_LOW_VRAM off");

    // each game its own Community DNS: Uncharted 2's empty one starts once from the one both games shared (u3mp_dns)
    auto config_read = (int (*)(const un_path_char *, const un_path_char *, const un_path_char *, int, char *, int))
        port::symbol(lib, "un_config_read");
    auto config_write = (int (*)(const un_path_char *, const char *))port::symbol(lib, "un_config_write");
    check(config_read && config_write, "config exports");
    if (!config_read || !config_write) return failed;
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / ("core_smoke_" + std::to_string(std::rand()));
    std::filesystem::create_directories(dir, ec);
    auto u2_dns_after = [&](const std::string &stored) {
        const port::arg_string file = port::arg(port::utf8(dir / "launcher.json")),
                               none = port::arg(port::utf8(dir / "none.json")), user = port::arg(port::utf8(dir));
        if (config_write(file.c_str(), stored.c_str()) != 0) return std::string("(not written)");
        const std::string r = text([&](char *o, int c) { return config_read(file.c_str(), none.c_str(), user.c_str(), 0, o, c); }, status);
        json::Value v;
        const json::Value *d = status == 0 && json::parse(r, v) ? v.get("u2mp_dns") : nullptr;
        return d && d->kind == json::Value::String ? d->s : std::string("(none)");
    };
    std::string got_dns = u2_dns_after("{\"version\": 11, \"u3mp_dns\": \"10.0.0.1\"}");
    check(got_dns == "10.0.0.1", "un_config_read: Uncharted 2's DNS starts from the shared one", got_dns);
    got_dns = u2_dns_after("{\"version\": 11, \"u3mp_dns\": \"10.0.0.1\", \"u2mp_dns\": \"10.0.0.2\"}");
    check(got_dns == "10.0.0.2", "un_config_read: Uncharted 2's own DNS stays", got_dns);
    got_dns = u2_dns_after("{\"version\": 12, \"u3mp_dns\": \"10.0.0.1\", \"u2mp_dns\": \"\"}");
    check(got_dns.empty(), "un_config_read: an emptied Uncharted 2 DNS stays empty", got_dns);
    std::filesystem::remove_all(dir, ec);
    return failed;
}
