// The performance log's own parts (gow3_perf_log.h): no user folder, account or server in the
// log, the frame summary, per-thread processor time, long frames, and what the frame path and
// the 5 s queries cost (printed: "cost:" lines, the numbers for the pull request).
#include "test_environment.h" // SetTestEnv
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include "gow3_card_state.h"
#include "gow3_perf_log.h"

namespace L = Gow3PerfLog;

static bool Contains(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}

static double NsPerCall(std::chrono::steady_clock::duration total, double calls) {
    return double(std::chrono::duration_cast<std::chrono::nanoseconds>(total).count()) / calls;
}

int main() {
    // ---- no user folder in a path
    assert(L::HidePath("C:\\Users\\bob\\Games\\UCMR\\probe-u3.ini") == "<user>\\Games\\UCMR\\probe-u3.ini");
    assert(L::HidePath("/Users/bob/Library/Application Support/UCMR/x.ini") ==
           "<user>/Library/Application Support/UCMR/x.ini");
    assert(L::HidePath("/home/bob/.local/share/UCMR") == "<user>/.local/share/UCMR");
    assert(L::HidePath("/run/media/bob/disk/game") == "<user>/disk/game");
    assert(L::HidePath("D:\\1. PC Games\\Uncharted Collection\\x") == "D:\\1. PC Games\\Uncharted Collection\\x");
    assert(L::HidePath("relative/path") == "relative/path");

    // ---- environment values: numbers and switches as they are; paths, accounts, servers hidden
    assert(L::SafeEnvValue("GOW3_FPS_LIMIT", "60") == "60");
    assert(L::SafeEnvValue("GOW3_DMA_SYNC", "pointers 256") == "pointers 256");
    assert(L::SafeEnvValue("GOW3_SHARPNESS", "0.3") == "0.3");
    assert(L::SafeEnvValue("UNCHARTED_LAUNCHER_VERSION", "0.86.015") == "0.86.015");
    assert(L::SafeEnvValue("GOW3_USER_NAME", "bob") == "<set>");
    assert(L::SafeEnvValue("GOW3_TITLE", "Uncharted 3") == "<set>");
    assert(L::SafeEnvValue("GOW3_USER_ID", "1000") == "<set>");
    assert(L::SafeEnvValue("GOW3_SOMETHING_NEW", "SomePlayer") == "<set>");   // mixed case: maybe a name
    assert(L::SafeEnvValue("GOW3_SOMETHING_NEW", "some player!") == "<set>");
    assert(L::SafeEnvValue("GOW3_UPSCALER", "fsr3") == "fsr3");
    assert(L::SafeEnvValue("GOW3_FSR4_PRESET", "balanced") == "balanced");
    assert(L::SafeEnvValue("UNCHARTED_U2MP_NPID", "bob123") == "<set>");
    assert(L::SafeEnvValue("UNCHARTED_U2MP_RELAY", "1.2.3.4:31313") == "<set>");
    assert(L::SafeEnvValue("UNCHARTED_ONLINE_TOKEN", "abcdef0123456789") == "<set>");
    assert(L::SafeEnvValue("UNCHARTED_VOICE_PTT_KEY", "T") == "<set>");
    assert(L::SafeEnvValue("GOW3_SOMETHING", "192.168.1.20") == "<set>");
    assert(L::SafeEnvValue("GOW3_SOMETHING", "rpcn.example.net") == "<set>");
    assert(L::SafeEnvValue("GOW3_SOMETHING", "someone@example") == "<set>");
    assert(L::SafeEnvValue("GOW3_CONFIG", "C:\\Users\\bob\\UCMR\\probe-u3.ini") == "<path>/probe-u3.ini");
    assert(L::SafeEnvValue("GOW3_PAD_FILE", "/Users/bob/Library/UCMR/probe-pad.txt") == "<path>/probe-pad.txt");
    assert(L::SafeEnvValue("GOW3_SHADER_DIR", "/home/bob/") == "<path>");
    assert(L::SafeEnvValue("GOW3_SHADER_DIR", "C:\\Users\\bob") == "<path>");
    assert(Contains(L::SafeEnvValue("GOW3_JITTER_PS", std::string(100, 'a')), "100 characters"));

    SetTestEnv("GOW3_TEST_PERF_PATH", "/Users/secretperson/Library/file.txt");
    SetTestEnv("UNCHARTED_TEST_PERF_NAME", "secretperson");
    SetTestEnv("GOW3_TEST_PERF_NUMBER", "42");
    bool path_seen = false, number_seen = false;
    for (const std::string& line : L::EnvLines()) {
        assert(!Contains(line, "secretperson"));
        assert(line.size() <= 260);
        path_seen |= Contains(line, "GOW3_TEST_PERF_PATH=<path>/file.txt");
        number_seen |= Contains(line, "GOW3_TEST_PERF_NUMBER=42");
    }
    assert(path_seen && number_seen);
    // A user folder name in a path, the user's own (gow3: the home folder's name).
    assert(!Contains(L::SafeEnvValue("GOW3_GPU_USER_DIR", "C:\\Users\\secretperson\\UCMR\\cache"), "secretperson"));

    // ---- frame summary
    std::vector<double> frames(198, 16.0);
    frames.push_back(50.0);
    frames.push_back(150.0); // sorted ascending
    const L::FrameSummary f = L::SummarizeFrames(frames.data(), frames.size());
    assert(f.max_ms == 150.0 && f.over_33 == 2 && f.over_50 == 1 && f.over_100 == 1);
    assert(f.low1_fps > 9.9 && f.low1_fps < 10.1);   // the slowest 2 of 200: 50 + 150 ms -> 10 FPS
    assert(f.low01_fps > 6.6 && f.low01_fps < 6.7);  // the slowest 1: 150 ms
    assert(f.avg_ms > 16.8 && f.avg_ms < 16.9);
    assert(L::SummarizeFrames(nullptr, 0).avg_ms == 0.0);

    // ---- long frames: the counters' change over the frame
    std::uint64_t delta[L::NumFlipCounters];
    const std::int64_t t0 = 1'000'000'000;
    assert(L::NoteFlip(t0, 250'000'000, delta) == 0);                   // the first flip
    assert(L::NoteFlip(t0 + 16'000'000, 250'000'000, delta) == 0);      // 16 ms: not long
    L::file_bytes_read.fetch_add(5u << 20);
    assert(L::NoteFlip(t0 + 316'000'000, 250'000'000, delta) == 300'000'000);
    assert(delta[L::FileBytes] == (5u << 20));
    assert(L::Flips() == 3 && L::LastFlipNs() == t0 + 316'000'000);

    // ---- per-thread processor time: a busy and an idle thread, one that ended
    std::atomic<bool> stop{false};
    std::thread busy{[&] {
        L::RegisterCurrentThread("gow3:TestBusy7");
        while (!stop.load()) {
        }
    }};
    std::thread idle{[&] {
        L::RegisterCurrentThread("TestIdle");
        while (!stop.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }};
    std::thread{[] {
        L::RegisterCurrentThread("TestEnded");
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(60);
        while (std::chrono::steady_clock::now() < end) {
        }
    }}.join();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    (void)L::SampleThreads(); // the window starts here
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const std::vector<L::ThreadGroup> groups = L::SampleThreads();
    double busy_ns = -1, idle_ns = -1;
    for (const auto& g : groups) {
        if (g.name == "TestBusy") busy_ns = g.ns; // prefix and trailing digits gone
        if (g.name == "TestIdle") idle_ns = g.ns;
    }
    assert(busy_ns > 30e6 && idle_ns >= 0 && idle_ns < busy_ns / 2);
    assert(L::CurrentThreadCpuNs() >= 0); // Windows counts in 15.6 ms steps: 0 for a thread that mostly slept

    // ---- system queries answer on this system
    const L::SystemInfo sys = L::QuerySystem();
    assert(!sys.os.empty() && sys.threads > 0 && sys.ram_mib > 0);
    std::printf("system: %s, %s; %s, %d cores / %d threads; RAM %lld MiB (%lld free)\n", sys.os.c_str(),
                sys.arch.c_str(), sys.cpu.c_str(), sys.cores, sys.threads, sys.ram_mib, sys.ram_free_mib);
    assert(L::QueryProcess().user_ns >= 0 && L::QuerySystemTimes().total > 0);

    // ---- cost. Frame path: NoteFlip (what OnFlip adds per flip besides a call_once check).
    using Clock = std::chrono::steady_clock;
    constexpr int Flips = 2'000'000;
    auto start = Clock::now();
    std::int64_t now_ns = t0 + 400'000'000;
    for (int i = 0; i < Flips; ++i) {
        now_ns += 16'000'000;
        L::NoteFlip(L::NowNs() + now_ns, 250'000'000, delta);
    }
    const double flip_ns = NsPerCall(Clock::now() - start, Flips);
    // The GPU thread's processor time the 5 s statistics already read on every flip (existing).
    constexpr int Reads = 200'000;
    start = Clock::now();
    for (int i = 0; i < Reads; ++i) {
        (void)L::CurrentThreadCpuNs();
    }
    const double thread_time_ns = NsPerCall(Clock::now() - start, Reads);
    // The log thread's 5 s queries with 64 more named threads registered.
    std::vector<std::thread> sleepers;
    std::atomic<bool> release{false};
    for (int i = 0; i < 64; ++i) {
        sleepers.emplace_back([&] {
            L::RegisterCurrentThread("TestSleeper");
            while (!release.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    constexpr int Samples = 200;
    start = Clock::now();
    for (int i = 0; i < Samples; ++i) {
        (void)L::SampleThreads();
        (void)L::QueryProcess();
        (void)L::QuerySystemTimes();
        (void)L::ThermalState();
    }
    const double sample_us = NsPerCall(Clock::now() - start, Samples) / 1e3;
    release = true;
    for (auto& t : sleepers) {
        t.join();
    }
    stop = true;
    busy.join();
    idle.join();

    std::printf("cost: NoteFlip %.1f ns per flip (%.4f%% of a 16.7 ms frame)\n", flip_ns, flip_ns / 16.7e6 * 100);
    std::printf("cost: thread processor time read %.0f ns (the 5 s statistics' existing per-flip read)\n",
                thread_time_ns);
    std::printf("cost: 5 s queries (%zu+ named threads, process, system, thermal) %.0f us per 5 s on the log "
                "thread (%.4f%% of one core)\n",
                std::size_t(64 + 2), sample_us, sample_us / 5e6 * 100);
    assert(flip_ns < 2000.0); // generous: a few counter loads and a clock read
    { // the graphics card line
        namespace C = Gow3CardState;
        assert(C::Text({}).empty());
        C::Readings r;
        r.clock_mhz = 210, r.clock_max_mhz = 2370, r.memory_mhz = 405, r.memory_max_mhz = 8001;
        r.load_percent = 99, r.power_w = 9, r.power_limit_w = 35, r.temperature_c = 48, r.reasons = 0x4 | 0x20;
        assert(C::Text(r) == "clock 210 of 2370 MHz, memory 405 of 8001 MHz, load 99 %, 9 of 35 W, 48 C; "
                             "held back by: power limit, heat");
        r.power_limit_w = -1, r.temperature_c = -1, r.reasons = 0x1; // idle is not held back
        assert(C::Text(r) == "clock 210 of 2370 MHz, memory 405 of 8001 MHz, load 99 %, 9 W");
        assert(C::ReasonsText(-1).empty() && C::ReasonsText(0x40) == "heat (hardware)");
        assert(C::Read("no such card").clock_mhz == -1);
    }

    std::printf("perf-log-test: ok\n");
    return 0;
}
