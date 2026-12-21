// test_level_sync.cpp - the Uncharted 3 and Uncharted 2 multiplayer level sync (src/runtime_level_sync.cpp): the
// converter's events as the Connecting bar's steps, the result (done, kept, restart), the converter run with its output
// read line by line, and a whole sync of each game through runtime_level_sync(_game) with this program standing in for
// the converter.
#include "runtime_level_sync.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <thread>
#include <vector>

static int reindexed = 0;
extern "C" void runtime_file_reindex_overlays(void) { ++reindexed; }

// the converter's output of a sync that converts (u3import --server-only, its event forms)
static const char *const CONVERT[] = {
    "server phase: started",
    "@U3MP {\"phase\": \"server\", \"status\": \"running\", \"id\": \"s0123456789\", \"stage\": \"check\", \"note\": \"Server data s0123456789: checking...\"}",
    "@U3MP {\"phase\": \"data2\", \"status\": \"running\", \"note\": \"Downloading the game data...\"}",
    "@U3MP {\"phase\": \"data2\", \"status\": \"running\", \"note\": \"x\", \"file\": \"lab-trench-v1-7.psarc\", \"got\": 50, \"total\": 100}",
    "@U3MP {\"phase\": \"data2\", \"status\": \"ok\", \"note\": \"Game data is current.\"}",
    "@U3MP {\"phase\": \"recipe\", \"step\": 1, \"total\": 4, \"id\": \"convert-dc1\", \"title\": \"t\", \"status\": \"running\"}",
    "@U3MP {\"phase\": \"server\", \"status\": \"running\", \"id\": \"s0123456789\", \"stage\": \"convert\", \"note\": \"Server data s0123456789: converting...\"}",
    "@U3MP {\"phase\": \"recipe\", \"step\": 1, \"total\": 4, \"id\": \"convert-dc1\", \"title\": \"a \\\"quoted\\\" \\u00e9 title\", \"status\": \"running\"}",
    "@U3MP {\"phase\": \"recipe\", \"step\": 3, \"total\": 4, \"id\": \"lab-registration\", \"title\": \"t\", \"status\": \"running\", \"x\": {\"a\": [1, 2]}}",
    "@U3MP {\"phase\": \"server\", \"changed\": [\"work/overlay-r3/u3data/build/main/dc1/ps4/net.bin\", \"work/b.bin\"]}",
    "@U3MP {\"phase\": \"server\", \"status\": \"ok\", \"id\": \"s0123456789\", \"note\": \"server set s0123456789 made in 4.0 s\"}",
};

// u2import --server-only's output for a server whose set is made (its event forms)
static const char *const CONVERT_U2[] = {
    "=== u2mp import (server phase)",
    "@U2MP {\"phase\": \"server\", \"status\": \"running\", \"id\": \"s0123456789\", \"stage\": \"check\", \"note\": \"Server data s0123456789: checking...\"}",
    "@U2MP {\"phase\": \"data2\", \"status\": \"running\", \"note\": \"Downloading the game data...\"}",
    "@U2MP {\"phase\": \"data2\", \"status\": \"running\", \"note\": \"x\", \"file\": \"net-patch9.bin\", \"got\": 100, \"total\": 100}",
    "@U2MP {\"phase\": \"server\", \"status\": \"running\", \"id\": \"s0123456789\", \"stage\": \"convert\", \"note\": \"Server data s0123456789: converting...\"}",
    "@U2MP {\"phase\": \"recipe\", \"step\": 2, \"total\": 5, \"id\": \"net-patch\", \"title\": \"t\", \"status\": \"running\"}",
    "@U2MP {\"phase\": \"server\", \"changed\": [\"u2data/build/main/pak22_ps4.txt\", \"u2data/build/main/dc1/net-patch9.bin\"]}",
    "@U2MP {\"phase\": \"server\", \"status\": \"ok\", \"id\": \"s0123456789\", \"note\": \"server set made\"}",
    "@U2MP {\"phase\": \"done\", \"status\": \"imported\", \"error\": \"\"}",
};

static void progress_steps() {
    {   // Uncharted 2's form: the same steps
        level_sync::Progress p;
        const uint32_t want[] = {0, 1, 1, 7, 8, 10, 10, 18, 18};
        for (size_t i = 0; i < sizeof CONVERT_U2 / sizeof *CONVERT_U2; ++i) {
            p.feed(CONVERT_U2[i]);
            if (p.step != want[i]) std::fprintf(stderr, "U2 line %zu: step %u, want %u\n", i, p.step, want[i]);
            assert(p.step == want[i]);
        }
        assert(p.finished && p.status == "ok" && p.changed.size() == 2);
        level_sync::Progress x;
        x.feed("@U1MP {\"phase\": \"server\", \"status\": \"ok\"}");   // no other prefix
        assert(!x.finished);
    }
    level_sync::Progress p;
    const uint32_t want[] = {0, 1, 1, 4, 7, 7, 8, 8, 13, 13, 18};
    for (size_t i = 0; i < sizeof CONVERT / sizeof *CONVERT; ++i) {
        p.feed(CONVERT[i]);
        if (p.step != want[i]) std::fprintf(stderr, "line %zu: step %u, want %u\n", i, p.step, want[i]);
        assert(p.step == want[i]);
    }
    assert(p.finished && p.status == "ok" && p.converting);
    assert(p.changed.size() == 2 && p.changed[0] == "work/overlay-r3/u3data/build/main/dc1/ps4/net.bin");

    // nothing to convert: the bar stops where the check ended, the helper's own walk goes on from there
    level_sync::Progress q;
    q.feed("@U3MP {\"phase\": \"server\", \"status\": \"running\", \"stage\": \"check\"}");
    q.feed("@U3MP {\"phase\": \"data2\", \"status\": \"ok\"}");
    q.feed("@U3MP {\"phase\": \"server\", \"status\": \"ok\", \"note\": \"server set s1 is in place\"}");
    assert(q.finished && q.step == 7 && !q.converting && q.changed.empty());

    // broken lines change nothing
    level_sync::Progress r;
    r.feed("@U3MP {\"phase\": \"server\", \"status\": ");
    r.feed("@U3MP not json");
    r.feed("plain log text");
    assert(!r.finished && r.step == 0);
}

static void outcomes() {
    std::string note;
    auto none = [](const std::string &) { return false; };
    auto net = [](const std::string &f) { return f.find("net.bin") != std::string::npos; };
    level_sync::Progress p;
    for (const char *l : CONVERT) p.feed(l);
    assert(level_sync::outcome(p, 0, none, note) == LEVEL_SYNC_DONE && note.empty());
    assert(level_sync::outcome(p, 0, net, note) == LEVEL_SYNC_RESTART && !note.empty());
    assert(level_sync::outcome(p, -1, none, note) == LEVEL_SYNC_KEPT && !note.empty());
    level_sync::Progress cut;
    cut.feed(CONVERT[1]);
    assert(level_sync::outcome(cut, 1, none, note) == LEVEL_SYNC_KEPT && note.find("code 1") != std::string::npos);
    level_sync::Progress failed;
    failed.feed("@U3MP {\"phase\": \"server\", \"status\": \"failed\", \"note\": \"no usable game data for this server\"}");
    assert(level_sync::outcome(failed, 1, net, note) == LEVEL_SYNC_KEPT && note == "no usable game data for this server");
    level_sync::Progress later;
    later.feed("@U3MP {\"phase\": \"server\", \"status\": \"later\", \"note\": \"an update of the import is due first\"}");
    assert(level_sync::outcome(later, 3, none, note) == LEVEL_SYNC_KEPT && note.find("launcher") != std::string::npos);

    // what a changed file the game read means: packages and pictures are read again, the registry can be taken
    using level_sync::Read;
    assert(level_sync::read_kind("work/overlay-r3/u3data/build/main/pak23_ps4.txt") == Read::Registry);
    assert(level_sync::read_kind("u2data/build/main/PAK22_PS4.TXT") == Read::Registry);
    assert(level_sync::read_kind("work/overlay-r3/u3data/build/main/pak23/ps4/lab-multi-14.pak") == Read::PerUse);
    assert(level_sync::read_kind("work/overlay-mp/u3data/build/main/vtex1/ps4/net-levels/lab-stadium-v1.dds") == Read::PerUse);
    assert(level_sync::read_kind("work/overlay-r3/u3data/build/main/dc1/ps4/net.bin") == Read::Held);
    assert(level_sync::read_kind("work/overlay-r3/u3data/build/main/text1/ps4/2.networking") == Read::Held);   // reloaded
    assert(level_sync::read_kind("work/overlay-r3/u3data/build/main/modules.bin") == Read::Held);
    assert(level_sync::read_kind("work/pakx_ps4.txt") == Read::Held && level_sync::read_kind("work/pak_ps4.txt") == Read::Held);
    // script modules: dc<n>/ps4/<name>.bin
    assert(level_sync::script_module("work/overlay-r3/u3data/build/main/dc1/ps4/net.bin"));
    assert(level_sync::script_module("work\\overlay-r3\\u3data\\build\\main\\DC1\\PS4\\NET.BIN"));
    assert(level_sync::script_module("work/overlay-r3/u3data/build/main/dc12/ps4/modules.bin"));
    assert(!level_sync::script_module("work/overlay-r3/u3data/build/main/dc/ps4/net.bin"));
    assert(!level_sync::script_module("work/overlay-r3/u3data/build/main/dc1/net.bin"));
    assert(!level_sync::script_module("work/overlay-r3/u3data/build/main/dc1/ps4/net.dci"));
    assert(!level_sync::script_module("work/overlay-r3/u3data/build/main/xdc1/ps4/net.bin"));
    assert(!level_sync::script_module("dc1/ps4/net.bin") && !level_sync::script_module("/ps4/.bin"));
    level_sync::Progress lab;
    lab.feed("@U3MP {\"phase\": \"server\", \"changed\": [\"r/pak23_ps4.txt\", \"r/pak23/ps4/a.pak\", \"r/vtex1/b.dds\"]}");
    lab.feed("@U3MP {\"phase\": \"server\", \"status\": \"ok\", \"note\": \"made\"}");
    auto all = [](const std::string &) { return true; };
    auto registry = [](const std::string &f) { return f == "r/pak23_ps4.txt"; };
    assert(level_sync::outcome(lab, 0, all, note) == LEVEL_SYNC_RESTART);                  // the registry, not taken
    assert(level_sync::outcome(lab, 0, all, note, registry) == LEVEL_SYNC_DONE && note.empty());   // taken
    lab.feed("@U3MP {\"phase\": \"server\", \"changed\": [\"r/pak23_ps4.txt\", \"r/dc1/ps4/net.bin\"]}");
    assert(level_sync::outcome(lab, 0, all, note, registry) == LEVEL_SYNC_RESTART);        // a net script read before
    // the net script module the U3 helper loads again (op 2): no restart for it, but for any other held file
    auto again = [](const std::string &f) { return level_sync::net_module(f); };
    assert(level_sync::outcome(lab, 0, all, note, registry, again) == LEVEL_SYNC_DONE && note.empty());
    lab.feed("@U3MP {\"phase\": \"server\", \"changed\": [\"r/dc1/ps4/net.bin\", \"r/dc1/ps4/net-always-loaded.bin\"]}");
    assert(level_sync::outcome(lab, 0, all, note, registry, again) == LEVEL_SYNC_RESTART && !note.empty());
    assert(level_sync::net_module("work/overlay-r3/u3data/build/main/dc1/ps4/net.bin"));
    assert(level_sync::net_module("work\\overlay-r3\\u3data\\build\\main\\DC1\\PS4\\NET.BIN"));
    assert(!level_sync::net_module("work/overlay-r3/u3data/build/main/dc1/ps4/net-always-loaded.bin"));
    assert(!level_sync::net_module("work/overlay-r3/u3data/build/main/dc1/ps4/modules.bin"));
    assert(!level_sync::net_module("work/overlay-r3/u3data/build/main/dc1/net.bin"));
    assert(!level_sync::net_module("work/overlay-r3/u3data/build/main/dc1/ps4/xnet.bin"));
}

// the level registry's entries, as the game's loader splits them
static const char REG_A[] =
    "# header\n"
    "level-name alpha\nlevel-id alpha\npackage alpha\n"
    "level-name beta \nlevel-id beta\npackage beta\npackage-ts t/common\n"
    "level-name gamma\r\nlevel-id gamma\r\n";
static const char REG_B[] =   // beta gets two actors, delta is new
    "# header\n"
    "level-name alpha\nlevel-id alpha\npackage alpha\n"
    "level-name beta \nlevel-id beta\npackage beta\nactor box00\nactor box01\npackage-ts t/common\n"
    "level-name gamma\r\nlevel-id gamma\r\n"
    "level-name delta\nlevel-id delta\npackage delta-ingame\n";
static const char REG_C[] =   // alpha's package changes
    "# header\n"
    "level-name alpha\nlevel-id alpha\npackage alpha-2\n"
    "level-name beta \nlevel-id beta\npackage beta\nactor box00\nactor box01\npackage-ts t/common\n"
    "level-name gamma\r\nlevel-id gamma\r\n"
    "level-name delta\nlevel-id delta\npackage delta-ingame\n";

static void registry_entries() {
    std::vector<level_sync::LevelEntry> e;
    assert(level_sync::registry_entries(REG_A, e) && e.size() == 3);
    assert(e[0].name == "alpha" && e[0].body == "level-id alpha\npackage alpha\n");
    assert(e[1].name == "beta" && e[1].body == "level-id beta\npackage beta\npackage-ts t/common\n");
    assert(e[2].name == "gamma" && e[2].body == "level-id gamma\r\n");
    assert(level_sync::registry_entries("", e) && e.empty());
    assert(!level_sync::registry_entries("level-name a\nx\nlevel-name a\n", e));   // a name twice
    assert(!level_sync::registry_entries("level-name   \nx\n", e));                // no name
    assert(level_sync::registry_entries("level-names x\nlevel-name\tb\n", e) && e.size() == 2 && e[1].name == "b");

    level_sync::RegistryChange c = level_sync::registry_change(REG_A, REG_B);
    assert(c.ok && c.removed.empty() && c.changed.size() == 1 && c.added.size() == 1);
    assert(c.changed[0].name == "beta" && c.changed[0].body.find("actor box01\n") != std::string::npos);
    assert(c.added[0].name == "delta" && c.added[0].body == "level-id delta\npackage delta-ingame\n");
    c = level_sync::registry_change(REG_A, REG_A);
    assert(c.ok && c.changed.empty() && c.added.empty());
    c = level_sync::registry_change(REG_B, REG_A);   // delta taken away: counted, the game keeps it unused
    assert(c.ok && c.removed.size() == 1 && c.removed[0] == "delta" && c.changed.size() == 1 && c.added.empty());
    c = level_sync::registry_change(REG_A, "level-name a\nx\nlevel-name a\n");
    assert(!c.ok);
}

// the test's level table updater: what it was handed, and whether it takes it
static int updates = 0;
static size_t updated_changed = 0, updated_added = 0;
static bool update_ok = true;
static bool test_updater(int game, const level_sync::RegistryChange &c, std::string &why) {
    assert(game == 2);
    ++updates;
    updated_changed = c.changed.size();
    updated_added = c.added.size();
    if (!update_ok) why = "the test says no";
    return update_ok;
}

static std::string self;

static void lines_of_a_program() {
    std::vector<std::string> got;
    const int code = level_sync::run_lines({self, "--child-lines", "an argument with spaces", "quote\"d\\"},
                                           [&](const std::string &l) { got.push_back(l); });
    assert(code == 3);
    assert(got.size() == 5);
    assert(got[0] == "first" && got[1] == "crlf" && got[2] == "an argument with spaces" && got[3] == "quote\"d\\" &&
           got[4] == "no line end");
    assert(level_sync::run_lines({self + "-not-there"}, [](const std::string &) {}) < 0 ||
           level_sync::run_lines({self + "-not-there"}, [](const std::string &) {}) == 127);
}

static void set_env(const char *name, const std::string &value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

// Uncharted 2's level table updater (runtime_level_table_u2.cpp): the package lines of a new entry as the game's boot
// reader stores them, and the updater offered only with all its bytes and its switch not 0
static void u2_level_table() {
    using level_sync::U2Package;
    std::vector<U2Package> p;
    std::string why;
    level_sync::LevelEntry e{"facility-multi-pak",
                             "level-id facility-multi-pak\npackage facility-multi-pak-ingame\n"
                             "package-ts texturedict1/chunk-21-tstrm\r\npackage-ts texturedict1/common-tstrm\n"};
    assert(level_sync::u2_level_lines(e, true, p, why) && p.size() == 3);
    assert(p[0].name == "facility-multi-pak-ingame10" && !p[0].texture_dictionary);
    assert(p[1].name == "texturedict1/chunk-21-tstrm" && p[1].texture_dictionary);
    assert(p[2].name == "texturedict1/common-tstrm" && p[2].texture_dictionary);
    assert(level_sync::u2_level_lines(e, false, p, why) && p.size() == 1);   // texture streaming off: no package-ts
    e.body = "package main/pak22/foo-ingame\npackage ingame\npackage -ingame\npackagex y\n# note\n";
    assert(level_sync::u2_level_lines(e, true, p, why) && p.size() == 4);
    assert(p[0].name == "foo-ingame10" && p[1].name == "ingame" && p[2].name == "-ingame10" && p[3].name == "x");
    for (const char *refused : {"package\r\n", "actor box\n", "cache c\n", "module m\n", "sound-bank s\n", "package main/pak\n"}) {
        e.body = refused;
        assert(!level_sync::u2_level_lines(e, true, p, why) && !why.empty());
    }
    e.body.clear();
    for (int i = 0; i < 17; ++i) e.body += "package p" + std::to_string(i) + "\n";
    assert(!level_sync::u2_level_lines(e, true, p, why));
    e.body = std::string("package ") + std::string(128, 'a') + "\n";
    assert(!level_sync::u2_level_lines(e, true, p, why));   // longer than the reader's buffer
    // actor lines (art groups): read as they are (no ingame10 / main/pak rules), 128 at most; skipped while the
    // game's switch pair says the boot reader skips them; still refused without an actor list
    std::vector<std::string> a;
    e.body = "package snow-village-props\nactor anim-mp-nitemu\nactor  x-ingame\r\nactor main/pak22/y\npackage-ts t/c\n";
    assert(level_sync::u2_level_lines(e, true, p, why, &a) && p.size() == 2 && a.size() == 3);
    assert(a[0] == "anim-mp-nitemu" && a[1] == "x-ingame" && a[2] == "main/pak22/y");
    assert(level_sync::u2_level_lines(e, true, p, why, &a, false) && p.size() == 2 && a.empty());
    assert(!level_sync::u2_level_lines(e, true, p, why));
    e.body = "actor\n";
    assert(!level_sync::u2_level_lines(e, true, p, why, &a) && !why.empty());
    e.body = std::string("actor ") + std::string(128, 'a') + "\n";
    assert(!level_sync::u2_level_lines(e, true, p, why, &a));
    e.body.clear();
    for (int i = 0; i < 128; ++i) e.body += "actor a" + std::to_string(i) + "\n";
    assert(level_sync::u2_level_lines(e, true, p, why, &a) && a.size() == 128 && p.empty());
    e.body += "actor a128\n";
    assert(!level_sync::u2_level_lines(e, true, p, why, &a));
    for (const char *refused : {"cache c\n", "module m\n", "sound-bank s\n"}) {
        e.body = refused;
        assert(!level_sync::u2_level_lines(e, true, p, why, &a) && !why.empty());
    }

    struct Site {
        uint64_t at;
        std::vector<unsigned char> bytes;
    };
    static std::vector<Site> sites;
    level_sync::u2_level_table_sites(
        [](uint64_t at, const unsigned char *b, size_t n) { sites.push_back({at, std::vector<unsigned char>(b, b + n)}); });
    assert(sites.size() >= 10);
    const uint64_t size = 0x600000;
    std::vector<unsigned char> image(size);
    auto build = [&](size_t skip) {
        std::fill(image.begin(), image.end(), 0xcc);
        for (size_t i = 0; i < sites.size(); ++i)
            if (i != skip) std::copy(sites[i].bytes.begin(), sites[i].bytes.end(), image.begin() + sites[i].at);
    };
    build(SIZE_MAX);
    const std::vector<unsigned char> before = image;
    assert(level_sync::u2_level_table(image.data(), size) != nullptr && image == before);
    assert(level_sync::u2_level_table(image.data(), 0x500000) == nullptr);
    for (size_t skip = 0; skip < sites.size(); ++skip) {
        build(skip);
        assert(level_sync::u2_level_table(image.data(), size) == nullptr);
    }
    build(SIZE_MAX);
    set_env("UNCHARTED_U2_LEVEL_TABLE_UPDATE", "0");
    assert(level_sync::u2_level_table(image.data(), size) == nullptr);
    set_env("UNCHARTED_U2_LEVEL_TABLE_UPDATE", "");
    level_sync::RegistryChange change;
    change.ok = true;
    change.changed.push_back({"a", "package a\n"});
    level_sync::RegistryUpdater fn = level_sync::u2_level_table(image.data(), size);
    assert(fn);   // (the stand-in image is smaller than the game's: only the game check runs)
    assert(!fn(3, change, why));
}

// Uncharted 2's level registry room (u2_level_caps_install) on a stand-in image: raised only with all its bytes, the
// switch not 0 and a name cache in reach; exactly the bytes it names change; the updater is still offered after it
static unsigned char *g_names = nullptr;
static void u2_level_caps() {
    struct Site {
        uint64_t at;
        std::vector<unsigned char> bytes;
    };
    static std::vector<Site> sites, table_sites;
    level_sync::u2_level_caps_sites(
        [](uint64_t at, const unsigned char *b, size_t n) { sites.push_back({at, std::vector<unsigned char>(b, b + n)}); });
    level_sync::u2_level_table_sites(
        [](uint64_t at, const unsigned char *b, size_t n) { table_sites.push_back({at, std::vector<unsigned char>(b, b + n)}); });
    assert(sites.size() == 6);
    const uint64_t size = 0x600000;
    std::vector<unsigned char> image(size);
    auto build = [&](size_t skip) {
        std::fill(image.begin(), image.end(), 0xcc);
        for (const Site &s : table_sites) std::copy(s.bytes.begin(), s.bytes.end(), image.begin() + s.at);
        for (size_t i = 0; i < sites.size(); ++i)
            if (i != skip) std::copy(sites[i].bytes.begin(), sites[i].bytes.end(), image.begin() + sites[i].at);
        if (skip < sites.size())   // (some lie inside the updater's sites)
            std::fill_n(image.begin() + sites[skip].at, sites[skip].bytes.size(), 0xcc);
    };
    g_names = image.data() + 0x5a0000;   // in reach (past every site)
    auto near = [](size_t bytes) { return bytes <= 0x20000 ? g_names : nullptr; };
    auto none = [](size_t) -> unsigned char * { return nullptr; };
    std::string why;
    for (size_t skip = 0; skip < sites.size(); ++skip) {   // a byte missing: nothing changes
        build(skip);
        const std::vector<unsigned char> before = image;
        const level_sync::U2LevelCaps c = level_sync::u2_level_caps_install(image.data(), size, near, why);
        assert(c.entries == 0x200 && c.name_bytes == 0xb400 && image == before && !why.empty());
    }
    build(SIZE_MAX);
    std::vector<unsigned char> before = image;
    assert(level_sync::u2_level_caps_install(image.data(), 0x569000, near, why).entries == 0x200 && image == before);
    set_env("UNCHARTED_U2_LEVEL_CAPS", "0");
    assert(level_sync::u2_level_caps_install(image.data(), size, near, why).entries == 0x200 && image == before);
    set_env("UNCHARTED_U2_LEVEL_CAPS", "");
    assert(level_sync::u2_level_caps_install(image.data(), size, none, why).entries == 0x200 && image == before);
    assert(level_sync::u2_level_caps().entries == 0x200 && level_sync::u2_level_caps().name_bytes == 0xb400);

    why.clear();
    const level_sync::U2LevelCaps c = level_sync::u2_level_caps_install(image.data(), size, near, why);
    assert(c.entries == 0x400 && c.name_bytes == 0x20000 && why.empty());
    assert(level_sync::u2_level_caps().entries == 0x400 && level_sync::u2_level_caps().name_bytes == 0x20000);
    auto u32 = [&](uint64_t at) {
        uint32_t v;
        std::memcpy(&v, image.data() + at, 4);
        return v;
    };
    // the table block: mov rax, <own block>; jmp to the store of rax (0x569205); the store kept
    assert(image[0x5691e3] == 0x48 && image[0x5691e4] == 0xb8 && image[0x5691ed] == 0xeb && 0x5691ef + image[0x5691ee] == 0x569205);
    uint64_t block;
    std::memcpy(&block, image.data() + 0x5691e5, 8);
    assert(block != 0 && reinterpret_cast<const unsigned char *>(block)[0x3ff * 0x120 + 0x11f] == 0);   // zeroed, 0x400 entries
    assert(image[0x569205] == 0x49 && image[0x569206] == 0x89);
    assert(u32(0x56923b) == 0x3ff * 0x120 && u32(0x569832) == 0x400 && u32(0x5683fe) == 0x20000);
    // both leas reach the new cache
    assert(int64_t(int32_t(u32(0x5683a9))) == g_names - (image.data() + 0x5683ad));
    assert(int64_t(int32_t(u32(0x5683d3))) == g_names - (image.data() + 0x5683d7));
    // nothing else changed
    size_t changed = 0;
    for (uint64_t i = 0; i < size; ++i)
        if (image[i] != before[i]) {
            const bool named = (i >= 0x5691e3 && i < 0x569205) || (i >= 0x56923b && i < 0x56923f) ||
                               (i >= 0x569832 && i < 0x569836) || (i >= 0x5683a9 && i < 0x5683ad) ||
                               (i >= 0x5683d3 && i < 0x5683d7) || (i >= 0x5683fe && i < 0x568402) ||
                               (i >= 0x5a0000 && i < 0x5c0000);   // the cache (zeroed)
            assert(named);
            ++changed;
        }
    assert(changed > 0);
    // a second call on the raised image keeps it; the updater still takes the image
    assert(level_sync::u2_level_caps_install(image.data(), size, near, why).entries == 0x400 && why == "raised already");
    assert(level_sync::u2_level_table(image.data(), size) != nullptr);
}

// the text bank reloaders (runtime_text_banks.cpp) on stand-in images: offered only with all their bytes and the switch
// not 0; they change no byte; they refuse (no game code run) a file that is not a held bank's, a bank being read or
// without a buffer; a bank of another language or one not loaded needs nothing
static void text_banks() {
    for (int game : {3, 2}) {
        struct Site {
            uint64_t at;
            std::vector<unsigned char> bytes;
        };
        static std::vector<Site> sites;
        sites.clear();
        level_sync::text_banks_sites(game, [](uint64_t at, const unsigned char *b, size_t n) {
            sites.push_back({at, std::vector<unsigned char>(b, b + n)});
        });
        assert(sites.size() == 6);
        const uint64_t size = 0x1b00000;
        std::vector<unsigned char> image(size);
        auto build = [&](size_t skip) {
            std::fill(image.begin(), image.end(), 0xcc);
            for (size_t i = 0; i < sites.size(); ++i)
                if (i != skip) std::copy(sites[i].bytes.begin(), sites[i].bytes.end(), image.begin() + sites[i].at);
        };
        std::string why;
        for (size_t skip = 0; skip < sites.size(); ++skip) {
            build(skip);
            assert(!level_sync::text_banks(game, image.data(), size, why) && !why.empty());
        }
        build(SIZE_MAX);
        assert(!level_sync::text_banks(game == 3 ? 2 : 3, image.data(), size, why));   // the other game's bytes
        set_env("UNCHARTED_TEXT_BANK_RELOAD", "0");
        assert(!level_sync::text_banks(game, image.data(), size, why) && why == "UNCHARTED_TEXT_BANK_RELOAD=0");
        set_env("UNCHARTED_TEXT_BANK_RELOAD", "");
        const std::vector<unsigned char> before = image;
        const level_sync::TextReloader reload = level_sync::text_banks(game, image.data(), size, why);
        assert(reload && why.empty() && image == before);
        // the networking database: language 3 loaded, its file number 2, a buffer of 100 bytes
        static char ext[] = "networking";
        const uint64_t db_at = game == 3 ? 0x16ff538 : 0x1063848, languages = game == 3 ? 0x1acd198 : 0x1450d18;
        unsigned char *db = image.data() + db_at;
        auto put = [](unsigned char *p, auto v) { std::memcpy(p, &v, sizeof v); };
        const uint64_t others[2] = {game == 3 ? uint64_t{0x17026b8} : uint64_t{0x1066660},
                                    game == 3 ? uint64_t{0x16ff5a0} : uint64_t{0x10638b0}};
        for (uint64_t o : others) put(image.data() + o + 0x20, static_cast<const char *>(nullptr));
        put(db + 0x18, static_cast<void *>(image.data()));
        put(db + 0x20, static_cast<const char *>(ext));
        put(db + 0x28, int32_t{3});
        put(db + 0x34, int32_t{100});
        put(db + 0x40, uint64_t{0});
        put(db + 0x48, static_cast<void *>(image.data()));
        put(image.data() + languages + 3 * 0x38 + 0x14, int32_t{2});
        const std::string bank = "work/overlay-r3/u3data/build/main/text1/ps4/2.networking";
        assert(!reload(game == 3 ? 2 : 3, bank, 50, why));                                       // not offered for it
        assert(!reload(game, "work/b.bin", 50, why) && !why.empty());                             // not a text bank
        assert(!reload(game, "work/overlay-r3/u3data/build/main/text1/ps4/x.networking", 50, why));
        assert(!reload(game, "work/overlay-r3/u3data/build/main/text1/ps4/2.common", 50, why));   // no database holds it
        assert(!reload(game, bank, 0, why));                                                      // not read
        put(db + 0x40, uint64_t{1});
        assert(!reload(game, bank, 50, why) && why.find("being read") != std::string::npos);
        put(db + 0x40, uint64_t{0});
        put(db + 0x48, static_cast<void *>(nullptr));
        assert(!reload(game, bank, 50, why) && why.find("no file root") != std::string::npos);
        put(db + 0x48, static_cast<void *>(image.data()));
        assert(reload(game, "work/overlay-r3/u3data/build/main/text1/ps4/5.networking", 50, why));   // another language's
        put(db + 0x28, int32_t{-1});
        assert(reload(game, bank, 50, why));   // nothing loaded: its next load reads the new file
        put(db + 0x28, int32_t{40});
        assert(!reload(game, bank, 50, why));   // a language past the list
    }
}

static void whole_sync() {
    uint32_t step = 99;
    char note[200];
    assert(runtime_level_sync(1, &step, note, sizeof note) == LEVEL_SYNC_NONE);   // nothing started yet
    const std::string dir = "level-sync-test-dir";
    set_env("UNCHARTED_U3MP_SYNC", self + "\n--child-sync");
    set_env("UNCHARTED_U3MP_SYNC_DIR", dir);
    set_env("UNCHARTED_U3MP_SYNC_LOG", "level-sync-test.log");
    const std::string dir2 = "level-sync-test-u2";   // Uncharted 2's, handed at the same time (read once, at first use)
    set_env("UNCHARTED_U2MP_SYNC", self + "\n--child-sync-u2");
    set_env("UNCHARTED_U2MP_SYNC_DIR", dir2);
    set_env("UNCHARTED_U2MP_SYNC_LOG", "level-sync-test-u2.log");
    std::remove("level-sync-test.log");
    std::remove("level-sync-test-u2.log");
    runtime_level_sync_opened((dir + "/work/overlay-r3/u3data/build/main/dc1/ps4/NET.bin").c_str());   // read at boot
    runtime_level_sync_opened("elsewhere/work/b.bin");   // not the import's: not kept
    assert(runtime_level_sync(0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    int r = LEVEL_SYNC_RUNNING;
    for (int i = 0; i < 1000 && (r = runtime_level_sync(1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
#ifdef _WIN32
    assert(r == LEVEL_SYNC_RESTART);   // file names without case
#else
    assert(r == LEVEL_SYNC_DONE);      // NET.bin is another file here
#endif
    assert(step == 18 && reindexed == 1);
    assert(runtime_level_sync(5, &step, note, sizeof note) == LEVEL_SYNC_DONE);   // synced: no update due
    std::FILE *f = std::fopen("level-sync-test.log", "rb");
    assert(f);
    char buf[4096];
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    buf[n] = 0;
    assert(std::strstr(buf, "server set s0123456789 made") && std::strstr(buf, "the game's sync: done"));
    std::remove("level-sync-test.log");
    assert(runtime_level_sync_game(2, 1, &step, note, sizeof note) == LEVEL_SYNC_NONE);   // Uncharted 3's sync is not U2's

    // Uncharted 2: nothing of its import read yet (net-patch9 is read after the sync): done, no restart
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_DONE && step == 18 && reindexed == 2 && !note[0]);
    assert(runtime_level_sync(1, &step, note, sizeof note) == LEVEL_SYNC_NONE);   // and U2's is not U3's
    f = std::fopen("level-sync-test-u2.log", "rb");
    assert(f);
    const size_t n2 = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    buf[n2] = 0;
    assert(std::strstr(buf, "Uncharted 2 Multiplayer: server data sync") && std::strstr(buf, "the game's sync: done"));
    std::remove("level-sync-test-u2.log");

    // its registry read at boot, then changed by the server: the game's level table takes the changed and the new
    // entry on the thread that polls, and the game goes on (no restart)
    const std::string reg = dir2 + "/u2data/build/main/pak22_ps4.txt";
    std::filesystem::create_directories(dir2 + "/u2data/build/main");
    auto write = [](const std::string &path, const char *text) {
        std::FILE *w = std::fopen(path.c_str(), "wb");
        assert(w);
        std::fputs(text, w);
        std::fclose(w);
    };
    write(reg, REG_A);
    runtime_level_sync_opened(reg.c_str());
    level_sync::set_registry_updater(2, test_updater);
    set_env("LEVEL_SYNC_TEST_REGISTRY", reg);
    set_env("LEVEL_SYNC_TEST_REGISTRY_TEXT", "b");
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_DONE && !note[0]);
    assert(updates == 1 && updated_changed == 1 && updated_added == 1);
    assert(runtime_level_sync_game(2, 1, &step, note, sizeof note) == LEVEL_SYNC_DONE && updates == 1);   // taken once
    f = std::fopen("level-sync-test-u2.log", "rb");
    assert(f);
    const size_t n3 = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    buf[n3] = 0;
    assert(std::strstr(buf, "changed after the game read it: u2data/build/main/pak22_ps4.txt (level registry"));
    assert(std::strstr(buf, "level table took 1 changed and 1 new level entries"));
    std::remove("level-sync-test-u2.log");
    // a sync that changes nothing: the table holds the new text, nothing to take
    set_env("LEVEL_SYNC_TEST_REGISTRY_TEXT", "b");
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_DONE && updates == 1);
    // the server takes delta away (and beta back): no restart, beta is taken, delta stays in the table unused
    set_env("LEVEL_SYNC_TEST_REGISTRY_TEXT", "a");
    std::remove("level-sync-test-u2.log");
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_DONE && !note[0] && updates == 2 && updated_changed == 1 && updated_added == 0);
    f = std::fopen("level-sync-test-u2.log", "rb");
    assert(f);
    const size_t n5 = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    buf[n5] = 0;
    assert(std::strstr(buf, "level registry: 1 entries the server took away stay in the game's level table, unused"));
    // and back: the game's table still has delta, so it is read again as a changed entry (the updaters refuse a new
    // entry whose name they know); beta changes again
    set_env("LEVEL_SYNC_TEST_REGISTRY_TEXT", "b");
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_DONE && !note[0] && updates == 3 && updated_changed == 2 && updated_added == 0);
    // no updater (the log line names why): a restart, but not one kept for the run: the registry is compared by its
    // content at the next sync, which takes the change once there is an updater
    std::remove("level-sync-test-u2.log");
    level_sync::set_registry_updater(2, nullptr, "the test has none");
    set_env("LEVEL_SYNC_TEST_REGISTRY_TEXT", "c");
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_RESTART && note[0] && updates == 3);
    f = std::fopen("level-sync-test-u2.log", "rb");
    assert(f);
    const size_t n4 = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    buf[n4] = 0;
    assert(std::strstr(buf, "the game's level table cannot be updated in this run (the test has none)"));
    level_sync::set_registry_updater(2, test_updater);
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_DONE && !note[0] && updates == 4 && updated_changed == 1 && updated_added == 0);
    // the updater cannot take a change: a restart, and the later syncs of this run say so too
    update_ok = false;
    set_env("LEVEL_SYNC_TEST_REGISTRY_TEXT", "b");
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_RESTART && note[0] && updates == 5 && updated_changed == 1 && updated_added == 0);
    update_ok = true;
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_RESTART && updates == 5);   // not tried again: the restart stands
    set_env("LEVEL_SYNC_TEST_REGISTRY", "");
    std::remove(reg.c_str());

    // a registry the game read whose text could not be kept (here: not there): changed by the server, a restart
    runtime_level_sync_opened((dir2 + "/u2data/build/main/pak22_ps4.txt").c_str());
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_RESTART && note[0]);
    // the old registry stays loaded: a later sync of this run that changes nothing still asks for the restart
    set_env("LEVEL_SYNC_TEST_UNCHANGED", "1");
    assert(runtime_level_sync_game(2, 0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    for (int i = 0; i < 1000 && (r = runtime_level_sync_game(2, 1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(r == LEVEL_SYNC_RESTART && note[0]);
    std::remove("level-sync-test-u2.log");
}

// Uncharted 3 after a LAN game: the net script module was read, then a Play Online sync changes it. With the helper's
// op 2 the result is RELOAD (the helper loads it again, as PS3 loads the downloaded net data at each online start), not a
// restart; the switch UNCHARTED_U3_NET_RELOAD=0 and a runtime whose module memory does not follow the file sizes keep
// the restart. Each case runs in its own process: a restart is kept for the rest of a run.
static int net_reload_case(const char *which) {
    uint32_t step = 0;
    char note[200];
    const std::string dir = std::string("level-sync-test-reload-") + which;
    set_env("UNCHARTED_U3MP_SYNC", self + "\n--child-sync");
    set_env("UNCHARTED_U3MP_SYNC_DIR", dir);
    set_env("UNCHARTED_U3MP_SYNC_LOG", dir + ".log");
    std::remove((dir + ".log").c_str());
    set_env("LEVEL_SYNC_TEST_UNCHANGED", "");   // (the parent's whole_sync set it)
    set_env("UNCHARTED_U2MP_SYNC", "");
    if (!std::strcmp(which, "off")) set_env("UNCHARTED_U3_NET_RELOAD", "0");
    assert(runtime_level_sync_game(2, 2, &step, note, sizeof note) == LEVEL_SYNC_NONE);   // no command: nothing to sync
    if (!std::strcmp(which, "fixed")) level_sync::set_module_sizes_follow(3, false);
    // the import's PS3-only values, made anew by the sync: put into the game's /data when they differ
    const std::string data = dir + "-data";
    std::filesystem::create_directories(data);
    std::filesystem::create_directories(dir + "/work/ps3-values");
    level_sync::set_game_data_dir(data);
    {
        std::FILE *v = std::fopen((dir + "/work/ps3-values/u3-ps3-values.bin").c_str(), "wb");
        assert(v);
        std::fputs("new values", v);
        std::fclose(v);
        v = std::fopen((data + "/u3-ps3-values.bin").c_str(), "wb");
        assert(v);
        std::fputs("old", v);
        std::fclose(v);
    }
    runtime_level_sync_opened((dir + "/work/overlay-r3/u3data/build/main/dc1/ps4/net.bin").c_str());   // a LAN game read it
    if (std::strcmp(which, "old") != 0) assert(runtime_level_sync(2, &step, note, sizeof note) == LEVEL_SYNC_AVAILABLE);
    assert(runtime_level_sync(0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    int r = LEVEL_SYNC_RUNNING;
    for (int i = 0; i < 1000 && (r = runtime_level_sync(1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::FILE *f = std::fopen((dir + ".log").c_str(), "rb");
    assert(f);
    char buf[4096];
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    buf[n] = 0;
    std::remove((dir + ".log").c_str());
    {
        std::FILE *v = std::fopen((data + "/u3-ps3-values.bin").c_str(), "rb");
        assert(v);
        char got[32] = {};
        std::fread(got, 1, sizeof got - 1, v);
        std::fclose(v);
        assert(!std::strcmp(got, "new values"));
        assert(std::strstr(buf, "the PS3-only values (u3-ps3-values.bin) changed: put in the game's /data"));
    }
    auto sync_again = [&]() {   // a later sync that changes nothing
        set_env("LEVEL_SYNC_TEST_UNCHANGED", "1");
        assert(runtime_level_sync(0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
        int q = LEVEL_SYNC_RUNNING;
        for (int i = 0; i < 1000 && (q = runtime_level_sync(1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::remove((dir + ".log").c_str());
        return q;
    };
    if (!std::strcmp(which, "on")) {
        assert(r == LEVEL_SYNC_DONE && !note[0]);
        assert(std::strstr(buf, "dc1/ps4/net.bin (the net script module: loaded again from the new file"));
        assert(runtime_level_sync(4, &step, note, sizeof note) == LEVEL_SYNC_RELOAD);
        // the player leaves before the module was loaded again: a later sync changes nothing, it is still to be done
        assert(sync_again() == LEVEL_SYNC_DONE && !note[0]);
        assert(runtime_level_sync(4, &step, note, sizeof note) == LEVEL_SYNC_RELOAD);
        // loaded again: nothing more to do, and no restart was kept
        assert(runtime_level_sync(3, &step, note, sizeof note) == LEVEL_SYNC_DONE);
        assert(runtime_level_sync(4, &step, note, sizeof note) == LEVEL_SYNC_DONE);
        assert(sync_again() == LEVEL_SYNC_DONE && runtime_level_sync(4, &step, note, sizeof note) == LEVEL_SYNC_DONE);
    } else {
        assert(r == LEVEL_SYNC_RESTART && note[0]);   // old helper (no op 2), switch off, or module memory fixed at boot
        assert(std::strstr(buf, "dc1/ps4/net.bin (kept in memory by the game: a restart reads it)"));
        assert(runtime_level_sync(4, &step, note, sizeof note) == LEVEL_SYNC_DONE);   // nothing for the helper to load
        assert(sync_again() == LEVEL_SYNC_RESTART);   // the restart stands for the run
    }
    std::printf("net-reload %s ok\n", which);
    return 0;
}

// Uncharted 3: a text bank the game holds (the server's networking text) changed: with the game's reloader it is
// loaded again on the thread that polls and the game goes on; without one, or when it refuses, a restart (log says why)
static int text_reloads = 0;
static bool text_ok = true;
static uint64_t text_size = 0;
static bool test_text(int game, const std::string &rel, uint64_t size, std::string &why) {
    assert(game == 3 && rel == "work/overlay-r3/u3data/build/main/text1/ps4/2.networking");
    ++text_reloads;
    text_size = size;
    if (!text_ok) why = "the test says no";
    return text_ok;
}
static int text_case(const char *which) {
    uint32_t step = 0;
    char note[200];
    const std::string dir = std::string("level-sync-test-text-") + which;
    const std::string bank = "work/overlay-r3/u3data/build/main/text1/ps4/2.networking";
    set_env("UNCHARTED_U3MP_SYNC", self + "\n--child-sync");
    set_env("UNCHARTED_U3MP_SYNC_DIR", dir);
    set_env("UNCHARTED_U3MP_SYNC_LOG", dir + ".log");
    set_env("LEVEL_SYNC_TEST_UNCHANGED", "");
    set_env("LEVEL_SYNC_TEST_TEXT", bank);
    set_env("UNCHARTED_U2MP_SYNC", "");
    std::remove((dir + ".log").c_str());
    std::filesystem::create_directories(dir + "/work/overlay-r3/u3data/build/main/text1/ps4");
    {
        std::FILE *t = std::fopen((dir + "/" + bank).c_str(), "wb");
        assert(t);
        std::fputs("new bank", t);
        std::fclose(t);
    }
    if (!std::strcmp(which, "none")) level_sync::set_text_reloader(3, nullptr, "none in the test");
    else level_sync::set_text_reloader(3, test_text);
    text_ok = std::strcmp(which, "fail") != 0;
    runtime_level_sync_opened((dir + "/" + bank).c_str());   // read at boot
    assert(runtime_level_sync(0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    int r = LEVEL_SYNC_RUNNING;
    for (int i = 0; i < 1000 && (r = runtime_level_sync(1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::FILE *f = std::fopen((dir + ".log").c_str(), "rb");
    assert(f);
    char buf[4096];
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    buf[n] = 0;
    std::remove((dir + ".log").c_str());
    if (!std::strcmp(which, "on")) {
        assert(r == LEVEL_SYNC_DONE && !note[0] && text_reloads == 1 && text_size == 8);
        assert(std::strstr(buf, "text1/ps4/2.networking (text bank: the game's text database loads it again from the new file)"));
        assert(std::strstr(buf, "1 text banks loaded again: no restart needed"));
        // a later sync that changes it again: loaded again, no restart kept
        assert(runtime_level_sync(0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
        for (int i = 0; i < 1000 && (r = runtime_level_sync(1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(r == LEVEL_SYNC_DONE && text_reloads == 2);
    } else if (!std::strcmp(which, "none")) {
        assert(r == LEVEL_SYNC_RESTART && note[0] && text_reloads == 0);
        assert(std::strstr(buf, "(kept in memory by the game: a restart reads it (no text bank reload: none in the test))"));
    } else {
        assert(r == LEVEL_SYNC_RESTART && note[0] && text_reloads == 1);
        assert(std::strstr(buf, "could not take the sync's changes (work/overlay-r3/u3data/build/main/text1/ps4/2.networking: the test says no)"));
    }
    std::remove((dir + ".log").c_str());
    std::printf("text %s ok\n", which);
    return 0;
}

// A module list as the game reads it (PS4 DC): one module-list symbol with two entries of 0x28 bytes, their size words
// at 0x48 and 0x70. `net` is the second module's size; `other` changes a byte outside the size words.
static std::string module_list_bytes(uint64_t net, bool other = false) {
    std::string d(0x88, '\0');
    auto put = [&](size_t o, uint64_t v, int n) {
        for (int i = 0; i < n; ++i) d[o + i] = char(v >> (8 * i));
    };
    d.replace(0, 4, "00CD");
    put(0x14, 1, 4);            // one symbol
    put(0x18, 0x1234, 4);       // its id
    put(0x1c, 0x61183179, 4);   // the module-list type
    put(0x20, 0x28, 8);         // -> the list
    put(0x28, 2, 4);            // two entries
    put(0x30, 0x38, 8);         // -> the entries
    put(0x48, 0x1000, 8);       // entry 0: its size
    put(0x70, net, 8);          // entry 1 (net): its size
    if (other) d[0x40] = 1;
    return d;
}

static void module_sizes() {
    assert(level_sync::module_list("work/overlay-r3/u3data/build/main/dc1/ps4/modules.bin"));
    assert(!level_sync::module_list("work/overlay-r3/u3data/build/main/dc1/ps4/net.bin"));
    assert(!level_sync::module_list("work/modules.bin"));
    const std::string a = module_list_bytes(0xe5568);
    assert(level_sync::module_sizes_only(a, a));
    assert(level_sync::module_sizes_only(a, module_list_bytes(0xe564c)));            // another server's net.bin size
    assert(level_sync::module_sizes_only(a, module_list_bytes(0x2e564c)));
    assert(!level_sync::module_sizes_only(a, module_list_bytes(0xe5568, true)));     // a byte outside a size word
    assert(!level_sync::module_sizes_only(a, a.substr(0, a.size() - 1)));            // another length
    std::string b = module_list_bytes(0xe564c);
    b[0x14] = 0;   // no symbol any more: the table itself changed
    assert(!level_sync::module_sizes_only(a, b));
    std::string bad = a;
    bad[0x14] = char(0xff);   // a symbol count past the end
    assert(!level_sync::module_sizes_only(bad, bad) && !level_sync::module_sizes_only("", ""));
    std::printf("module sizes ok\n");
}

// Uncharted 3 joins another server: its net.bin has another size, so the converter changes that module's size word in the
// module list the game read at boot. With module memory following the file sizes that needs no restart ("follow"); a
// runtime without it ("fixed") and a list changed in any other way ("other") keep the restart.
static int modules_case(const char *which) {
    uint32_t step = 0;
    char note[200];
    const std::string dir = std::string("level-sync-test-modules-") + which;
    const std::string list = "work/overlay-r3/u3data/build/main/dc1/ps4/modules.bin";
    set_env("UNCHARTED_U3MP_SYNC", self + "\n--child-sync");
    set_env("UNCHARTED_U3MP_SYNC_DIR", dir);
    set_env("UNCHARTED_U3MP_SYNC_LOG", dir + ".log");
    set_env("LEVEL_SYNC_TEST_UNCHANGED", "");
    set_env("LEVEL_SYNC_TEST_TEXT", list);   // the one changed file the converter names
    set_env("UNCHARTED_U2MP_SYNC", "");
    std::remove((dir + ".log").c_str());
    std::filesystem::create_directories(dir + "/work/overlay-r3/u3data/build/main/dc1/ps4");
    auto write = [&](const std::string &path, const std::string &bytes) {
        std::FILE *t = std::fopen(path.c_str(), "wb");
        assert(t);
        std::fwrite(bytes.data(), 1, bytes.size(), t);
        std::fclose(t);
    };
    write(dir + "/" + list, module_list_bytes(0xe5568));   // the list the game read at boot
    write(dir + "-new.bin", module_list_bytes(0xe564c, !std::strcmp(which, "other")));
    set_env("LEVEL_SYNC_TEST_WRITE", dir + "/" + list + "\n" + dir + "-new.bin");   // the converter writes the new list
    if (!std::strcmp(which, "fixed")) level_sync::set_module_sizes_follow(3, false);
    runtime_level_sync_opened((dir + "/" + list).c_str());
    assert(runtime_level_sync(0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
    int r = LEVEL_SYNC_RUNNING;
    for (int i = 0; i < 1000 && (r = runtime_level_sync(1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::FILE *f = std::fopen((dir + ".log").c_str(), "rb");
    assert(f);
    char buf[4096];
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    buf[n] = 0;
    std::remove((dir + ".log").c_str());
    if (!std::strcmp(which, "follow")) {
        assert(r == LEVEL_SYNC_DONE && !note[0]);
        assert(std::strstr(buf, "dc1/ps4/modules.bin (module list: only module sizes changed"));
        // back to the first server: its size again, still no restart
        write(dir + "-new.bin", module_list_bytes(0xe5568));
        assert(runtime_level_sync(0, &step, note, sizeof note) == LEVEL_SYNC_RUNNING);
        for (int i = 0; i < 1000 && (r = runtime_level_sync(1, &step, note, sizeof note)) == LEVEL_SYNC_RUNNING; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(r == LEVEL_SYNC_DONE);
    } else {
        assert(r == LEVEL_SYNC_RESTART && note[0]);
        assert(std::strstr(buf, "dc1/ps4/modules.bin (kept in memory by the game: a restart reads it)"));
    }
    std::remove((dir + ".log").c_str());
    std::printf("modules %s ok\n", which);
    return 0;
}

static void net_reload() {
    for (const char *which : {"on", "old", "off", "fixed"}) {
        std::vector<std::string> out;
        const int code = level_sync::run_lines({self, "--net-reload-case", which}, [&](const std::string &l) { out.push_back(l); });
        const std::string want = std::string("net-reload ") + which + " ok";
        if (code != 0 || std::find(out.begin(), out.end(), want) == out.end()) {
            for (const std::string &l : out) std::fprintf(stderr, "  %s\n", l.c_str());
            std::fprintf(stderr, "net-reload case %s failed (exit %d)\n", which, code);
            std::abort();
        }
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--child-lines")) {
        std::fputs("first\ncrlf\r\n", stdout);
        for (int i = 2; i < argc; ++i) std::printf("%s\n", argv[i]);
        std::fputs("no line end", stdout);
        return 3;
    }
    if (argc > 1 && !std::strcmp(argv[1], "--child-sync")) {
        const char *unchanged_env = std::getenv("LEVEL_SYNC_TEST_UNCHANGED");
        const bool unchanged = unchanged_env && *unchanged_env;
        const char *text = std::getenv("LEVEL_SYNC_TEST_TEXT");
        if (const char *w = std::getenv("LEVEL_SYNC_TEST_WRITE"); w && *w) {   // "<target>\n<source>": copy source over target
            const std::string spec = w, to = spec.substr(0, spec.find('\n')), from = spec.substr(spec.find('\n') + 1);
            std::FILE *in = std::fopen(from.c_str(), "rb"), *out = in ? std::fopen(to.c_str(), "wb") : nullptr;
            if (!out) return 1;
            char b[4096];
            for (size_t k; (k = std::fread(b, 1, sizeof b, in)) > 0;) std::fwrite(b, 1, k, out);
            std::fclose(in);
            std::fclose(out);
        }
        for (const char *l : CONVERT)
            if (text && *text && std::strstr(l, "\"changed\"")) std::printf("@U3MP {\"phase\": \"server\", \"changed\": [\"%s\"]}\n", text);
            else if (!unchanged || !std::strstr(l, "\"changed\"")) std::printf("%s\n", l);
        return 0;
    }
    if (argc > 1 && !std::strcmp(argv[1], "--child-sync-u2")) {
        const char *unchanged_env = std::getenv("LEVEL_SYNC_TEST_UNCHANGED");
        const bool unchanged = unchanged_env && *unchanged_env;
        const char *reg = std::getenv("LEVEL_SYNC_TEST_REGISTRY");
        if (reg && *reg) {   // the server's registry into the import, as the converter writes it
            const char *which = std::getenv("LEVEL_SYNC_TEST_REGISTRY_TEXT");
            std::FILE *w = std::fopen(reg, "wb");
            if (!w) return 1;
            std::fputs(which && *which == 'c' ? REG_C : which && *which == 'a' ? REG_A : REG_B, w);
            std::fclose(w);
        }
        for (const char *l : CONVERT_U2)
            if (!unchanged || !std::strstr(l, "\"changed\"")) std::printf("%s\n", l);
        return 0;
    }
    self = argv[0];
#ifdef _WIN32
    if (self.size() < 4 || self.compare(self.size() - 4, 4, ".exe") != 0) self += ".exe";
#else
    if (self.find('/') == std::string::npos) self = "./" + self;
#endif
    if (argc > 2 && !std::strcmp(argv[1], "--net-reload-case")) return net_reload_case(argv[2]);
    if (argc > 2 && !std::strcmp(argv[1], "--text-case")) return text_case(argv[2]);
    if (argc > 2 && !std::strcmp(argv[1], "--modules-case")) return modules_case(argv[2]);
    module_sizes();
    for (const char *which : {"follow", "fixed", "other"}) {
        std::vector<std::string> out;
        const int code = level_sync::run_lines({self, "--modules-case", which}, [&](const std::string &l) { out.push_back(l); });
        if (code != 0 || std::find(out.begin(), out.end(), std::string("modules ") + which + " ok") == out.end()) {
            for (const std::string &l : out) std::fprintf(stderr, "  %s\n", l.c_str());
            std::fprintf(stderr, "modules case %s failed (exit %d)\n", which, code);
            std::abort();
        }
    }
    assert(level_sync::text_bank("work/overlay-r3/u3data/build/main/text1/ps4/2.networking"));
    assert(level_sync::text_bank("u2data\\build\\main\\TEXT1\\ps4\\0.Common") && !level_sync::text_bank("text1/ps4/2.bin"));
    assert(!level_sync::text_bank("build/main/other/2.networking"));
    progress_steps();
    outcomes();
    registry_entries();
    u2_level_table();
    u2_level_caps();
    lines_of_a_program();
    text_banks();
    whole_sync();
    net_reload();
    for (const char *which : {"on", "none", "fail"}) {
        std::vector<std::string> out;
        const int code = level_sync::run_lines({self, "--text-case", which}, [&](const std::string &l) { out.push_back(l); });
        if (code != 0 || std::find(out.begin(), out.end(), std::string("text ") + which + " ok") == out.end()) {
            for (const std::string &l : out) std::fprintf(stderr, "  %s\n", l.c_str());
            std::fprintf(stderr, "text case %s failed (exit %d)\n", which, code);
            std::abort();
        }
    }
    std::puts("level-sync-test ok");
    return 0;
}
