// core_smoke.cpp - a first check of a built launcher core, for the CI: loads the library and calls functions that
// answer the same on every system (no game, no window, no network).
//   core_smoke <libuncharted_native.so | uncharted_native.dll> <the launcher's folder>
//   core_smoke --online <u3_online.so | .dylib | .dll>: the online library (u3mp/online-source) loads and answers "hello"
//   core_smoke --signature <library>: only the update signature checks (signature_checks; the first form runs them too)
//   core_smoke --dump <library>: only the game folder checks (dump_checks; the first form runs them too)
// Prints one line per check; the exit code is the number of checks that failed.
#include "native.h"
#include "inflate.h"
#include "json.h"
#include "port.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

// The check of the player's game folder (gamefiles.cpp) on small folders made here, with a file list of their own: a
// size never matters; a missing, empty, cut-off or unreadable file does, and so does another game's folder.
void dump_checks(void *lib) {
    auto files = (int (*)(const un_path_char *, const un_path_char *, char *, int))port::symbol(lib, "un_check_game_files");
    check(files != nullptr, "un_check_game_files export");
    if (!files) return;
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "ucmr-core-smoke-dump", game = root / "game";
    std::error_code ec;
    fs::remove_all(root, ec);
    const auto put = [](const fs::path &p, const std::string &data) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << data;
    };
    const auto number = [](uint64_t v, int n, bool big) {
        std::string s;
        for (int i = 0; i < n; ++i) s += (char)(v >> 8 * (big ? n - 1 - i : i));
        return s;
    };
    const auto list = [&](const std::string &json) {   // gzip with one stored block
        const std::string size = number(json.size(), 2, false), not_size = number(~json.size(), 2, false);
        const uint32_t crc = inflate::crc32(0, (const unsigned char *)json.data(), json.size());
        put(root / "tools" / "game_files_102.json.gz", std::string("\x1f\x8b\x08\0\0\0\0\0\0\xff\x01", 11) + size + not_size + json +
                                                           number(crc, 4, false) + number(json.size(), 4, false));
    };
    const auto is = [&](int want, const char *line, const char *what) {
        int status = 0;
        const port::arg_string r = port::arg(port::utf8(root)), g = port::arg(port::utf8(game));
        const std::string out = text([&](char *o, int c) { return files(r.c_str(), g.c_str(), o, c); }, status);
        check(status == want && (!*line || out.find(line) != std::string::npos), what, "status " + std::to_string(status));
    };
    // an archive with one file of 10 bytes, stored as it is: header, its entry, one block length, the bytes
    const std::string archive = "PSAR" + number(0x10004, 4, true) + "zlib" + number(64, 4, true) + number(30, 4, true) + number(1, 4, true) +
                                number(65536, 4, true) + number(0, 4, true) + std::string(16, '\0') + number(0, 4, true) +
                                number(10, 5, true) + number(64, 5, true) + number(10, 2, true) + "0123456789";
    list("{\"a/one.pak\": 5, \"b/two.psarc\": -1, \"c.txt\": -1}");
    put(game / "a" / "one.pak", "not five bytes");
    put(game / "b" / "two.psarc", archive);
    put(game / "c.txt", "c");
    is(0, "3 files checked", "game folder: complete, whatever the sizes");
    put(game / "b" / "two.psarc", archive + "more");
    is(0, "", "game folder: a longer archive");
    put(game / "b" / "two.psarc", archive.substr(0, archive.size() - 1));
    is(1, "unread  b/two.psarc", "game folder: an archive cut off");
    put(game / "b" / "two.psarc", archive);
    put(game / "c.txt", "");
    is(1, "empty   c.txt", "game folder: an empty file");
    fs::remove(game / "c.txt", ec);
    is(1, "missing c.txt", "game folder: a missing file");
    fs::remove(game / "a" / "one.pak", ec);
    is(3, "2 not found", "game folder: another game");
    list("{\"eboot.bin\": -1}");
    put(game / "eboot.bin", "not a program");
    is(1, "unread  eboot.bin", "game folder: a program that cannot be read");
    fs::remove_all(root, ec);
}

// The update signature check (updater.cpp, update_keys.h) with known answers: the SHA-256 of the text "UCMR update
// signing known-answer test", signed once with each official key and with the test key (openssl dgst -sha256 -sign).
// Both official signatures must check out, a changed one must not, and the test key's only while UNCHARTED_UPDATE_API
// is set (in the CI it is not).
void signature_checks(void *lib) {
    auto ok = (int (*)(const char *, const unsigned char *, int))port::symbol(lib, "un_update_signature_ok");
    check(ok != nullptr, "un_update_signature_ok export");
    if (!ok) return;
    const char *hash = "d017d7609cb095e652459303f17a71dc3fb7a288489c58ccded046f580ba49f7";
    static const char primary[] =
        "\x30\x45\x02\x20\x68\x42\xfc\x7e\xeb\xfa\xcc\x4e\xd0\xe0\x8d\xdf\x82\xcd\xcb\x46\x6d\x48\xd9\xea\x48\x3f\xaf\x2e"
        "\xcc\x2c\xcb\x04\x83\x6f\x9b\x44\x02\x21\x00\xef\xc5\xc8\x44\xda\x31\x07\x76\xee\xfb\x02\x9c\x01\xc7\xef\xfa\x5b"
        "\x4e\x62\x22\x74\x6f\x44\x60\x6b\x6a\xcd\x72\xe1\x2d\x87\x91";
    static const char backup[] =
        "\x30\x45\x02\x21\x00\x9a\xe6\x90\xb1\xb4\x22\xb7\x87\xb7\xfb\xaa\xa4\x9b\x89\xbd\xf7\x23\x41\xed\x16\xfb\x9c\x11"
        "\x0f\x17\xd0\x7f\xd5\x68\x37\xaf\x73\x02\x20\x25\x24\xdc\x81\x0c\x88\x10\xb3\x10\xad\x5b\x4a\xf1\xb3\xfa\x24\xb0"
        "\x01\xf3\xd2\x2c\x11\x08\x16\xeb\x7a\x80\x30\x52\x6f\x78\x39";
    static const char test[] =
        "\x30\x46\x02\x21\x00\xfa\x19\x19\xf2\x48\xc8\x37\xfc\xc0\x97\xdf\x34\x4c\x5c\x8a\xf5\x02\x77\xce\x52\xb3\xd1\x10"
        "\xfa\x7e\xf8\x24\x74\x7c\x22\x70\x7f\x02\x21\x00\xa4\xfd\x9b\xf4\xac\xe1\xe8\x10\x7f\xb6\x6d\xbb\x5c\x39\xb0\x95"
        "\x35\xdf\x9d\x2f\x67\x99\xa5\xb1\xd1\x41\x50\xd0\xc9\xd2\x1e\x48";
    const auto call = [&](const char *h, const std::string &sig) {
        return ok(h, reinterpret_cast<const unsigned char *>(sig.data()), (int)sig.size());
    };
    const std::string p(primary, sizeof primary - 1), b(backup, sizeof backup - 1), t(test, sizeof test - 1);
    check(call(hash, p) == 1, "update signature: primary key");
    check(call(hash, b) == 1, "update signature: backup key");
    std::string changed = p;
    changed[20] ^= 1;
    check(call(hash, changed) == 0, "update signature: a changed signature is refused");
    std::string other_hash = hash;
    other_hash[0] = 'e';
    check(call(other_hash.c_str(), p) == 0, "update signature: another file's is refused");
    if (!std::getenv("UNCHARTED_UPDATE_API")) check(call(hash, t) == 0, "update signature: the test key is refused");
    else check(call(hash, t) == 1, "update signature: the test key counts with UNCHARTED_UPDATE_API");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc == 3 && std::string(argv[1]) == "--signature") {   // the signature checks alone (the Windows CI)
        void *lib = port::load_library(port::path_utf8(argv[2]));
        check(lib != nullptr, "library loads", argv[2]);
        if (lib) signature_checks(lib);
        return failed;
    }
    if (argc == 3 && std::string(argv[1]) == "--dump") {
        void *lib = port::load_library(port::path_utf8(argv[2]));
        check(lib != nullptr, "library loads", argv[2]);
        if (lib) dump_checks(lib);
        return failed;
    }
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
    signature_checks(lib);
    dump_checks(lib);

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
    const std::string state = "{\"config\": {\"game\": \"u2\", \"u2mp_voice\": \"ptt\"}, \"ini\": {}}";
    const std::string audio = text([&](char *o, int c) { return page("audio", state.c_str(), o, c); }, status);
    check(status == 0 && audio.find("native:multiplayer:voice") != std::string::npos &&
              audio.find("native:multiplayer:field:voice_key") != std::string::npos,
          "un_page audio: Voice chat rows");
    // Install from PKG: a button of SETUP's game step and of both Multiplayer tabs' update step
    const std::string setup_page = text([&](char *o, int c) { return page("setup", state.c_str(), o, c); }, status);
    check(setup_page.find("native:tools:install_game_pkg") != std::string::npos, "un_page setup: Install from PKG");
    // a Multiplayer tab lists its sections and holds the open one only (launcher.json mp_section): the setup steps while
    // multiplayer is not set up, else the account; the setup steps' names: both games' first step is the PS4 update, the
    // second their PS3 game; the PS3 package maker asks only where the package goes: what it is made from comes from the
    // multiplayer import, or from MAKE's own questions
    for (const std::string g : {"u2", "u3"}) {
        const std::string tab = g == "u2" ? "multiplayer" : "u3mp", what = "un_page " + tab + ": ";
        auto open = [&](const std::string &config) {
            return text([&](char *o, int c) { return page(tab.c_str(), ("{\"config\": {" + config + "}, \"ini\": {}}").c_str(), o, c); }, status);
        };
        auto holds = [](const std::string &pg, const std::string &part) { return pg.find(part) != std::string::npos; };
        const std::string setup = open(""), done = open("\"mp_setup\": \"done\""), crossplay = open("\"mp_section\": \"crossplay\""),
                          storage = open("\"mp_section\": \"storage\"");
        check(holds(setup, "\"PS4 update 1.02\"") && holds(setup, "\"PS3 Game\""), (what + "setup step names").c_str());
        check(holds(setup, "native:tools:install_update_pkg"), (what + "Install from PKG").c_str());
        check(holds(crossplay, "row:ps3pkg:" + g + ":out\"") && !holds(crossplay, "ps3pkg:" + g + ":elf") &&
                  !holds(crossplay, "ps3pkg:" + g + ":update") && holds(crossplay, "\"PS3 package: where it goes\""),
              (what + "PS3 package maker rows").c_str());
        check(holds(storage, "row:keep_ps3") && !holds(storage, "row:ps3pkg:") && !holds(storage, "\"PS4 update 1.02\"") &&
                  !holds(setup, "row:keep_ps3") && !holds(crossplay, "row:keep_ps3"), (what + "one section at a time").c_str());
        check(holds(setup, "box:import") && holds(done, "box:account"), (what + "the section it opens at").c_str());
        const std::string r = text([&](char *o, int c) {
            return page_act(tab.c_str(), ("native:" + tab + ":section:storage").c_str(), "button", "null", state.c_str(), o, c); }, status);
        json::Value v;
        const bool saved = status == 0 && json::parse(r, v) && v.get("config") && v.get("config")->get("mp_section") &&
                           v.get("config")->get("mp_section")->s == "storage";
        check(saved, ("un_page_act " + tab + " section").c_str(), saved ? "" : r);
    }
    {   // The Last of Us: the account and the PS3 package maker, whose list holds only releases Sony has the update of
        const std::string s = "{\"config\": {\"game\": \"tlou\", \"mp_section\": \"crossplay\"}, \"ini\": {}}";
        const std::string pg = text([&](char *o, int c) { return page("tlou_mp", s.c_str(), o, c); }, status);
        check(status == 0 && pg.find("native:tlou_mp:crossplay:ps3_tlou") != std::string::npos && pg.find("BCUS-98174") != std::string::npos &&
                  pg.find("own copy") == std::string::npos && pg.find("section:import") == std::string::npos, "un_page tlou_mp: PS3 package maker");
        const std::string r = text([&](char *o, int c) {
            return page_act("tlou_mp", "native:tlou_mp:ps3pkg:tlou:title", "dropdown", "\"BCES01585\"", s.c_str(), o, c); }, status);
        const std::string m = text([&](char *o, int c) {
            return page_act("tlou_mp", "native:tlou_mp:crossplay:ps3_tlou", "button", "null", s.c_str(), o, c); }, status);
        check(r.find("ps3pkg_tlou_title") != std::string::npos && m.find("ps3pkg_tlou") != std::string::npos, "un_page_act tlou_mp crossplay", r + m);
    }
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

    // Auto setup (GitHub #281): made-up PCs in, the Video settings out (pages.cpp AUTO_RULES)
    {
        std::error_code made;
        const std::filesystem::path dlss_root =
            std::filesystem::temp_directory_path(made) / ("core_smoke_dlss_" + std::to_string(std::rand()));
        std::filesystem::create_directories(dlss_root / "gow3_pc" / "out", made);
        for (const char *dll : {"gow3_dlss.dll", "nvngx_dlss.dll"}) port::write(dlss_root / "gow3_pc" / "out" / dll, "", 0);
        struct Case {
            const char *what, *specs;
            bool dlss_files;
            const char *upscaling, *resolution, *aspect, *upscale, *fps, *render;   // upscaling: the ini's upscaler, or fsr1
            const char *ini = "{}";        // the game's settings file before
            const char *measured = "{}";   // its last run (un_perf_measure)
        };
        // the last run of an RTX 3070 at native 1080p with a 120 limit, in 20 counted 5 s windows, 3 of them at 120
        static const char SHORT_RUN[] = R"({"gpu": "NVIDIA GeForce RTX 3070", "scene": "1920x1080", "upscaler": "off", )"
                                        R"("limit": 120, "windows": 20, "at_limit": 3, "busy": 0})";
        static const char BUSY_RUN[] = R"({"gpu": "NVIDIA GeForce RTX 3070", "scene": "1920x1080", "upscaler": "off", )"
                                       R"("limit": 120, "windows": 2, "at_limit": 0, "busy": 18})";
        const Case cases[] = {
            {"RTX 3070, 1440p screen, no DLSS files", R"("gpu": "NVIDIA GeForce RTX 3070", "vram_mib": 8192, "screen_w": 2560, "screen_h": 1440, "screen_hz": 144)",
             false, "fsr3", "2560x1440", "16:9", "quality", "60", "1712x960"},
            {"RTX 3070 with the DLSS files", R"("gpu": "NVIDIA GeForce RTX 3070", "vram_mib": 8192, "screen_w": 2560, "screen_h": 1440, "screen_hz": 144)",
             true, "dlss", "2560x1440", "16:9", "quality", "60", "1712x960"},
            {"RTX 4090, 4K screen", R"("gpu": "NVIDIA GeForce RTX 4090", "vram_mib": 24564, "screen_w": 3840, "screen_h": 2160, "screen_hz": 120)",
             true, "dlss", "3840x2160", "16:9", "performance", "60", "1920x1080"},
            {"RTX 3050 Laptop 4 GB, 1080p screen", R"("gpu": "NVIDIA GeForce RTX 3050 Laptop GPU", "vram_mib": 4096, "screen_w": 1920, "screen_h": 1080, "screen_hz": 144)",
             true, "off", "1920x1080", "16:9", "off", "60", "1920x1080"},
            {"RTX 3050 Laptop 4 GB keeps its 75 FPS limit", R"("gpu": "NVIDIA GeForce RTX 3050 Laptop GPU", "vram_mib": 4096, "screen_w": 1920, "screen_h": 1080, "screen_hz": 144)",
             true, "off", "1920x1080", "16:9", "off", "75", "1920x1080", R"({"fps_limit": "75"})"},
            {"RTX 3070 whose last run fell short of 120: new settings, 120 stays", R"("gpu": "NVIDIA GeForce RTX 3070", "vram_mib": 8192, "screen_w": 2560, "screen_h": 1440, "screen_hz": 144)",
             false, "fsr3", "2560x1440", "16:9", "quality", "120", "1712x960", R"({"fps_limit": "120"})", SHORT_RUN},
            {"RTX 3070 whose last run was busy: 120 stays", R"("gpu": "NVIDIA GeForce RTX 3070", "vram_mib": 8192, "screen_w": 2560, "screen_h": 1440, "screen_hz": 144)",
             false, "fsr3", "2560x1440", "16:9", "quality", "120", "1712x960", R"({"fps_limit": "120"})", BUSY_RUN},
            {"RX 6800 XT, 1080p screen", R"("gpu": "AMD Radeon RX 6800 XT", "vram_mib": 16368, "screen_w": 1920, "screen_h": 1080, "screen_hz": 60)",
             true, "fsr3", "1920x1080", "16:9", "off", "60", "1920x1080"},
            {"RX 7900 XTX, ultrawide 1440p screen", R"("gpu": "AMD Radeon RX 7900 XTX", "vram_mib": 24560, "screen_w": 3440, "screen_h": 1440, "screen_hz": 165)",
             false, "fsr3", "2560x1440", "21:9", "quality", "60", "2288x960"},
            {"GTX 750 Ti", R"("gpu": "NVIDIA GeForce GTX 750 Ti", "vram_mib": 2048, "screen_w": 1920, "screen_h": 1080, "screen_hz": 60)",
             false, "fsr1", "1920x1080", "16:9", "performance", "60", "960x540"},
            {"Radeon 780M, 16:10 screen", R"("gpu": "AMD Radeon 780M Graphics", "integrated": true, "vram_mib": 2048, "screen_w": 1920, "screen_h": 1200, "screen_hz": 60)",
             false, "fsr1", "1920x1080", "16:10", "performance", "60", "960x600"},
            {"Intel UHD 620, 1366x768 screen", R"("gpu": "Intel(R) UHD Graphics 620", "integrated": true, "vram_mib": 128, "screen_w": 1366, "screen_h": 768, "screen_hz": 60)",
             false, "fsr1", "1280x720", "16:9", "performance", "30", "640x360"},
            {"Apple M2 Mac, Retina screen", R"("gpu": "Apple M2", "integrated": true, "os": "macos", "arm64": true, "vram_mib": 16384, "screen_w": 2940, "screen_h": 1912, "screen_hz": 60)",
             false, "fsr1", "1920x1080", "16:10", "quality", "60", "1280x800"},
            {"no screen known", R"("gpu": "NVIDIA GeForce RTX 4070")", false, "fsr3", "1920x1080", "16:9", "off", "60", "1920x1080"},
        };
        for (const Case &k : cases) {
            const std::string root_json = json::dump(json::Value::text(k.dlss_files ? port::utf8(dlss_root) : std::string(argv[2])));
            const std::string st = std::string("{\"config\": {\"game\": \"u3\", \"games\": {\"u3\": {\"resolution\": \"1920x1080\"}}}, "
                                               "\"ini\": ") + k.ini + ", \"root\": " + root_json + ", \"specs\": {" + k.specs +
                                   "}, \"measured\": " + k.measured + "}";
            const std::string r = text([&](char *o, int c) {
                return page_act("setup", "native:setup:auto_apply", "click", "null", st.c_str(), o, c);
            }, status);
            json::Value v;
            auto field = [&](const char *part, const char *key) {
                const json::Value *p = v.get(part);
                const json::Value *f = p ? p->get(key) : nullptr;
                return f && f->kind == json::Value::String ? f->s : std::string("(none)");
            };
            const bool parsed = status == 0 && json::parse(r, v);
            const std::string upscaling = field("ini", "fsr1") == "1" ? "fsr1" : field("ini", "upscaler");
            const json::Value *record = parsed && v.get("config") ? v.get("config")->get("auto_setup") : nullptr;
            const std::string result = record && record->get("result") ? record->get("result")->s : "";
            const bool ok = parsed && upscaling == k.upscaling && field("game", "resolution") == k.resolution &&
                            field("game", "aspect") == k.aspect && field("game", "upscale") == k.upscale &&
                            field("ini", "fps_limit") == k.fps && field("ini", "vsync") == "1" &&
                            field("ini", "frames_queued") == "1" && field("config", "low_vram") == "(none)" &&
                            field("config", "anisotropy") == "16" && field("game", "preset") == "auto" &&
                            result.find(std::string("renders ") + k.render + ")") != std::string::npos;
            check(ok, (std::string("auto setup: ") + k.what).c_str(), ok ? "" : r.substr(0, 700));
        }
        {   // the last run with the current settings held their limit: Auto setup keeps them (only the record changes)
            const std::string st = std::string("{\"config\": {\"game\": \"u3\", \"low_vram\": \"on\", \"games\": {\"u3\": "
                                               "{\"resolution\": \"1920x1080\"}}}, \"ini\": {\"fps_limit\": \"75\"}, \"root\": ") +
                                   json::dump(json::Value::text(argv[2])) +
                                   R"(, "specs": {"gpu": "NVIDIA GeForce RTX 3050 Laptop GPU", "vram_mib": 4096, "screen_w": 1920, )"
                                   R"("screen_h": 1080}, "measured": {"gpu": "NVIDIA GeForce RTX 3050 Laptop GPU", "scene": )"
                                   R"("1920x1080", "upscaler": "off", "limit": 75, "windows": 12, "at_limit": 12, "busy": 3}})";
            const std::string r = text([&](char *o, int c) {
                return page_act("setup", "native:setup:auto_apply", "click", "null", st.c_str(), o, c);
            }, status);
            json::Value v;
            const bool ok = status == 0 && json::parse(r, v) && v.get("ini") && v.get("ini")->fields.empty() &&
                            v.get("game") && v.get("game")->fields.size() == 1 && v.get("game")->get("preset") &&
                            v.get("config") && !v.get("config")->get("low_vram") &&
                            r.find("held their 75 FPS limit") != std::string::npos;
            check(ok, "auto setup: settings that held their limit in the last run are kept", ok ? "" : r.substr(0, 700));
        }
        {   // un_perf_measure: a made-up boot.log; the first two windows, a busy one and a menu one do not count
            auto measure = (int (*)(const un_path_char *, char *, int))port::symbol(lib, "un_perf_measure");
            const std::filesystem::path log = dlss_root / "boot.log";
            std::string body = "GPU: using NVIDIA GeForce RTX 3050 Laptop GPU\n"
                               "Perf header: display 144.00 Hz, window 0x0 (fullscreen), image 0x0, render 1920x1080; vblank "
                               "480 Hz; VSync on, FPS limit 75, frames queued 1, engine FPS 120; upscaler off (native AA); "
                               "async shaders on\n"
                               "Perf header: env: GOW3_CONFIG=<path>/probe-u3.ini GOW3_SCENE_SIZE=1920x1080 GOW3_USER_ID=<set>\n";
            auto window = [&](int other, double fps, int draws = 1000) {
                body += "Perf system (5 s): game processor time 200% of one core, whole system 30% busy, other programs " +
                        std::to_string(other) + "%; video memory 1200 of 3367 MiB\r\n";
                body += "Perf frames (5 s): " + std::to_string(fps) + " FPS, avg 13.3 ms; per frame: " + std::to_string(draws) + " draws\r\n";
            };
            window(3, 20.0);
            window(3, 30.0);
            for (int i = 0; i < 8; ++i) window(5, 75.0);
            window(80, 30.0);
            window(2, 75.0, 300);   // a menu: fewer than half the draws of play
            window(4, 60.0);
            port::write(log, body.data(), body.size());
            const port::arg_string log_arg = port::arg(port::utf8(log));
            const std::string got = measure ? text([&](char *o, int c) { return measure(log_arg.c_str(), o, c); }, status) : "";
            json::Value v;
            auto num = [&](const char *k) { const json::Value *f = v.get(k); return f ? f->i : -1LL; };
            const bool ok = json::parse(got, v) && num("limit") == 75 && num("windows") == 9 && num("at_limit") == 8 &&
                            num("busy") == 1 && v.get("scene") && v.get("scene")->s == "1920x1080" && v.get("upscaler") &&
                            v.get("upscaler")->s == "off" && v.get("gpu") && v.get("gpu")->s == "NVIDIA GeForce RTX 3050 Laptop GPU";
            check(ok, "un_perf_measure", got);
        }
        // the Setup tab on its Quality level step (the game step good): where Auto setup sits
        static const char QUALITY_STEP[] = "{\"tools\": {\"steps\": {\"game_check\": {\"state\": \"ok\"}}}, "
                                           "\"config\": {\"setup_step\": 2, \"game\": \"u3\", ";
        {   // no graphics card found: nothing changes, the line says so
            const std::string st = "{\"config\": {\"game\": \"u3\", \"games\": {\"u3\": {}}}, \"ini\": {}, \"specs\": {\"gpu\": \"\"}}";
            const std::string r = text([&](char *o, int c) {
                return page_act("setup", "native:setup:auto_apply", "click", "null", st.c_str(), o, c);
            }, status);
            json::Value v;
            const bool ok = status == 0 && json::parse(r, v) && v.get("ini") && v.get("ini")->fields.empty() &&
                            v.get("game") && v.get("game")->fields.empty() && r.find("No graphics card") != std::string::npos;
            check(ok, "auto setup: no graphics card changes nothing", ok ? "" : r);
            const std::string shown = std::string(QUALITY_STEP) + "\"games\": {\"u3\": {\"preset\": \"medium\", "
                                      "\"resolution\": "
                                      "\"1920x1080\"}}, \"auto_setup\": {\"result\": \"No graphics card was found\"}}, \"ini\": {}, "
                                      "\"specs\": {\"gpu\": \"\", \"ram_mib\": 8192}}";
            const std::string pg = text([&](char *o, int c) { return page("setup", shown.c_str(), o, c); }, status);
            check(status == 0 && pg.find("Found: no graphics card, 8 GB RAM") != std::string::npos &&
                      pg.find("No graphics card was found") != std::string::npos,
                  "un_page setup: Auto setup says it found no graphics card");
        }
        {   // the Setup tab's Quality level step (not the Video tab): the button, what was found; the button asks for
            // the auto_setup action
            const std::string st = std::string(QUALITY_STEP) + "\"games\": {\"u3\": {\"preset\": \"auto\", \"resolution\": "
                                   "\"1920x1080\"}}, \"auto_setup\": "
                                   "{\"result\": \"Set for test\"}}, \"ini\": {}, \"specs\": {\"gpu\": \"AMD Radeon RX 7800 XT\", "
                                   "\"vram_mib\": 16368, \"ram_mib\": 32000, \"threads\": 16, \"screen_w\": 2560, \"screen_h\": 1440, "
                                   "\"screen_hz\": 165}}";
            const std::string video = text([&](char *o, int c) { return page("graphics", st.c_str(), o, c); }, status);
            check(status == 0 && video.find("auto_setup") == std::string::npos && video.find("Found: ") == std::string::npos,
                  "un_page graphics: no Auto setup on the Video tab");
            const std::string pg = text([&](char *o, int c) { return page("setup", st.c_str(), o, c); }, status);
            check(status == 0 && pg.find("native:setup:auto_setup") != std::string::npos &&
                      pg.find("native:setup:auto_setup") < pg.find("native:setup:preset:") &&   // above the cards
                      pg.find("Found: AMD Radeon RX 7800 XT, 16 GB video memory, 31 GB RAM, 16 processor threads, screen "
                              "2560x1440 at 165 Hz") != std::string::npos &&
                      pg.find("Set for test") != std::string::npos,
                  "un_page setup: Auto setup row and lines");
            const std::string r = text([&](char *o, int c) {
                return page_act("setup", "native:setup:auto_setup", "button", "null", st.c_str(), o, c);
            }, status);
            check(status == 0 && r.find("\"auto_setup\"") != std::string::npos && r.find("\"call\"") != std::string::npos,
                  "un_page_act auto_setup button calls the launcher", r);
        }
        std::filesystem::remove_all(dlss_root, made);
        // this machine as Auto setup sees it (no graphics card on a CI runner is fine): RAM and threads are known
        auto specs = (int (*)(const un_path_char *, char *, int))port::symbol(lib, "un_machine_specs");
        const port::arg_string no_logs = port::arg(std::string());
        const std::string found = specs ? text([&](char *o, int c) { return specs(no_logs.c_str(), o, c); }, status) : "";
        json::Value v;
        const bool ok = specs && status == 0 && json::parse(found, v) && v.get("ram_mib") && v.get("ram_mib")->i > 0 &&
                        v.get("threads") && v.get("threads")->i > 0 && v.get("gpu") && v.get("os");
        check(ok, "un_machine_specs", found);
    }

    // one community server only: a DNS stored by an earlier launcher is dropped (config.cpp)
    auto config_read = (int (*)(const un_path_char *, const un_path_char *, const un_path_char *, int, char *, int))
        port::symbol(lib, "un_config_read");
    auto config_write = (int (*)(const un_path_char *, const char *))port::symbol(lib, "un_config_write");
    check(config_read && config_write, "config exports");
    if (!config_read || !config_write) return failed;
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / ("core_smoke_" + std::to_string(std::rand()));
    std::filesystem::create_directories(dir, ec);
    for (const char *stored : {"{\"version\": 11, \"u3mp_dns\": \"10.0.0.1\"}",
                               "{\"version\": 12, \"u3mp_dns\": \"10.0.0.1\", \"u2mp_dns\": \"10.0.0.2\"}"}) {
        const port::arg_string file = port::arg(port::utf8(dir / "launcher.json")),
                               none = port::arg(port::utf8(dir / "none.json")), user = port::arg(port::utf8(dir));
        const bool written = config_write(file.c_str(), stored) == 0;
        const std::string r = text([&](char *o, int c) { return config_read(file.c_str(), none.c_str(), user.c_str(), 0, o, c); }, status);
        json::Value v;
        check(written && status == 0 && json::parse(r, v) && v.is_object() && !v.get("u3mp_dns") && !v.get("u2mp_dns"),
              "un_config_read: a stored DNS is dropped", stored);
    }
    // settings of any age, and none at all (a first start), are brought up to date
    for (const char *stored : {"{}", "{\"version\": 1, \"low_vram\": \"off\"}", "{\"version\": 9, \"low_vram\": \"off\"}", "{\"version\": 12}"}) {
        const port::arg_string file = port::arg(port::utf8(dir / "launcher.json")),
                               none = port::arg(port::utf8(dir / "none.json")), user = port::arg(port::utf8(dir));
        const bool written = config_write(file.c_str(), stored) == 0;
        const std::string r = text([&](char *o, int c) { return config_read(file.c_str(), none.c_str(), user.c_str(), 0, o, c); }, status);
        json::Value v;
        const bool read = written && status == 0 && json::parse(r, v) && v.is_object();
        const json::Value *games = read ? v.get("games") : nullptr, *last = games ? games->get("tlou") : nullptr;
        check(last && last->get("multithreaded") && last->get("multithreaded")->truthy(), "un_config_read: settings brought up to date", stored);
    }
    std::filesystem::remove_all(dir, ec);
    return failed;
}
