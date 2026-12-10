// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 10 Dec 2026: the performance log ("Perf ..." lines in boot.log, docs/PERFORMANCE-LOG.md).
// Mac and Windows speed reports took several rounds each: a rerun with an extra variable for the
// GPU thread's processor time, a screenshot of the system's memory pressure, the player's processor
// and graphics card asked for by message. This log answers those in the first run:
//   - "Perf header:" once at start: system, processor, memory, graphics card and driver, display,
//     the speed settings and the GOW3_*/UNCHARTED_* variables (no user folders, no account values);
//   - "Perf threads (5 s):" / "Perf system (5 s):" / "Perf frames (5 s):" with the Performance log
//     switch (GOW3_FRAME_STATS=1), from a thread of their own that wakes once a second;
//   - "Perf event:" lines, also with the switch off: long frames, no frames, loading, shader
//     compile bursts, out of memory, a lost device, a stop.
// Cost on the frame path: a clock read and relaxed atomic loads per flip (NoteFlip), nothing per
// draw. Operating-system queries run at most once per 5 s, on the log's own thread.
// GOW3_PERF_LOG=0 turns all of it off (for a same-build comparison).
//
// This file and gow3_perf_log.cpp have no Vulkan dependency (tests link them alone);
// gow3_perf_report.cpp holds the parts that read the renderer.

#pragma once

#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Vulkan {
class Instance;
}

namespace Gow3PerfLog {

/// GOW3_PERF_LOG is not "0".
bool Enabled();

// ---- counters other modules feed (relaxed atomics, no lock) ----
/// Bytes the guest read from files, and files opened (src/runtime_file.cpp).
inline std::atomic<std::uint64_t> file_bytes_read{0}, files_opened{0};
/// Shader and pipeline compiles on the GPU thread and their time in ns, never reset
/// (vk_pipeline_cache.cpp CompileTimer).
inline std::atomic<std::uint64_t> compiles_total{0}, compile_ns_total{0};

// ---- frame path ----
/// Counters a long frame is broken down by: all of them are counted with the switch off too.
enum FlipCounter : unsigned {
    GpuIdle,       ///< GPU command thread waiting for the game's submissions (ns)
    TickWait,      ///< waits for GPU ticks (ns)
    RecorderWait,  ///< waits for the Vulkan recording thread (ns)
    HostCopyWait,  ///< waits for guest copies into staging (ns)
    FrameWait,     ///< waits for a free presentation frame (ns)
    JobCounterWait,///< Uncharted 3 threads that run no jobs waiting on job counters (ns)
    Compiles,      ///< shader and pipeline compiles on the GPU thread
    CompileNs,     ///< their time (ns)
    FileBytes,     ///< bytes the game read from files
    NumFlipCounters
};
/// The FlipCounter values now (relaxed loads).
void ReadFlipCounters(std::uint64_t (&out)[NumFlipCounters]);
/// One flip: frame count, time of the flip (read by the log thread for "no frame" events) and,
/// for a frame over `long_ns`, the counters' change over it. Returns that frame's length in ns,
/// or 0 when the frame was not long (or is the first). Only relaxed atomics and no system call.
std::int64_t NoteFlip(std::int64_t now_ns, std::int64_t long_ns, std::uint64_t (&delta)[NumFlipCounters]);
/// Flips so far and the steady-clock time (ns) of the last one (0 before the first).
std::uint64_t Flips();
std::int64_t LastFlipNs();
std::int64_t NowNs(); ///< steady clock, ns

// ---- per-thread processor time ----
/// Called by a thread when it gets its name (Common::SetCurrentThreadName, guest threads in
/// runtime_thread.cpp): from then on its processor time is counted under that name, until it ends.
void RegisterCurrentThread(const char* name);
struct ThreadGroup {
    std::string name;   ///< thread name without its "shadPS4:"/"gow3:" prefix and trailing digits
    unsigned threads;   ///< threads of that name seen in the window
    double ns;          ///< processor time in the window, ended threads included
};
/// Processor time of every named thread since the previous call, by name, busiest first.
std::vector<ThreadGroup> SampleThreads();
/// Processor time (ns) of the calling thread; -1 where the system cannot tell.
std::int64_t CurrentThreadCpuNs();

// ---- system queries (one-time header, or once per 5 s from the log thread) ----
struct SystemInfo {
    std::string os;           ///< e.g. "Windows 11 (10.0.26100)", "macOS 15.1 (24B83)", "Ubuntu 24.04.1 LTS"
    std::string arch;         ///< "x86-64", plus "Rosetta 2" / "x64 emulation on Arm64"
    std::string cpu;          ///< processor model
    int cores = -1, threads = -1;
    long long ram_mib = -1, ram_free_mib = -1;
};
SystemInfo QuerySystem();
/// Processor time of the whole process (user, kernel; ns) and its page faults (all, from disk).
struct ProcessTimes {
    long long user_ns = -1, kernel_ns = -1, faults = -1, hard_faults = -1;
};
ProcessTimes QueryProcess();
/// The system's processor time, busy and total (ns summed over all processors); -1 if unknown.
struct SystemTimes {
    long long busy = -1, total = -1;
};
SystemTimes QuerySystemTimes();
/// macOS thermal pressure: "nominal", "moderate", "heavy", "trapping", "sleeping"; empty elsewhere.
std::string ThermalState();

// ---- text helpers (tested in tests/test_perf_log.cpp) ----
/// A path with the user's own folder and any folder under Users/home replaced: never prints a
/// user name. "C:\Users\bob\x\y" -> "<user>\x\y", "/Users/bob/a" -> "<user>/a".
inline std::string HidePath(std::string_view path) {
    // Folders whose next part is a user name: Users (Windows, macOS), home (Linux), media
    // (removable drives under /media/<user> and /run/media/<user>), Documents and Settings.
    const auto lower = [](std::string_view s) {
        std::string out{s};
        for (char& c : out) {
            c = char(std::tolower(static_cast<unsigned char>(c)));
        }
        return out;
    };
    std::string out;
    std::size_t at = 0;
    bool hide_next = false;
    while (at <= path.size()) {
        std::size_t end = path.find_first_of("/\\", at);
        if (end == std::string_view::npos) {
            end = path.size();
        }
        const std::string_view part = path.substr(at, end - at);
        if (hide_next && !part.empty()) {
            out = "<user>";
            hide_next = false;
        } else {
            out += part;
            const std::string name = lower(part);
            hide_next = name == "users" || name == "home" || name == "media" || name == "documents and settings";
        }
        if (end < path.size()) {
            out += path[end];
        }
        at = end + 1;
    }
    return out;
}
/// What the log prints for an environment variable: its value when that cannot hold an account
/// name, a server or a secret and is no path; a path's last part; "<set>" otherwise.
std::string SafeEnvValue(std::string_view name, std::string_view value);
/// "Perf header: env:" lines for every GOW3_*, UNCHARTED_* and MVK_CONFIG_* variable, sorted,
/// up to ~200 characters per line.
std::vector<std::string> EnvLines();

/// Frame-time summary of a window (frame lengths in ms, sorted ascending).
struct FrameSummary {
    double avg_ms = 0, max_ms = 0, low1_fps = 0, low01_fps = 0;
    unsigned over_33 = 0, over_50 = 0, over_100 = 0;
};
FrameSummary SummarizeFrames(const double* sorted_ms, std::size_t count);

// ---- gow3_perf_report.cpp ----
/// At the first flip: prints the header and starts the log thread (once).
void Start(const Vulkan::Instance& instance);
/// Every flip (videoout driver.cpp): NoteFlip plus the long-frame event.
void OnFlip();
// A normal end ("window closed", "program end"): one "Perf event: exit" line; the log thread stops.
void NoteExit(const char* why);
/// With the switch on, from the 5 s frame statistics (flip thread, no system call): the
/// "Perf frames (5 s)" line. `sorted_ms` are the window's frame lengths, sorted.
void ReportFrames(const double* sorted_ms, std::size_t count, double window_s);

} // namespace Gow3PerfLog
