// test_level_sync.cpp - the Uncharted 3 and Uncharted 2 multiplayer level sync (src/runtime_level_sync.cpp): the
// converter's events as the Connecting bar's steps, the result (done, kept, restart), the converter run with its output
// read line by line, and a whole sync of each game through runtime_level_sync(_game) with this program standing in for
// the converter.
#include "runtime_level_sync.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
    // its registry read at boot, then changed by the server: a restart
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

int main(int argc, char **argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--child-lines")) {
        std::fputs("first\ncrlf\r\n", stdout);
        for (int i = 2; i < argc; ++i) std::printf("%s\n", argv[i]);
        std::fputs("no line end", stdout);
        return 3;
    }
    if (argc > 1 && !std::strcmp(argv[1], "--child-sync")) {
        for (const char *l : CONVERT) std::printf("%s\n", l);
        return 0;
    }
    if (argc > 1 && !std::strcmp(argv[1], "--child-sync-u2")) {
        const bool unchanged = std::getenv("LEVEL_SYNC_TEST_UNCHANGED") != nullptr;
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
    progress_steps();
    outcomes();
    lines_of_a_program();
    whole_sync();
    std::puts("level-sync-test ok");
    return 0;
}
