// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 10 Dec 2026: the performance log's own parts without the renderer (gow3_perf_log.h).
// Every system call sits in one small function per system below (#ifdef _WIN32 / __APPLE__ /
// __linux__); a value a system cannot give stays negative or empty and prints as "n/a".

#include "gow3_perf_log.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <thread>

#include "gow3_toggles.h"

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <notify.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>
extern char** environ;
#else
#include <fstream>
#include <pthread.h>
#include <sstream>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
extern char** environ;
#endif

namespace Gow3PerfLog {

bool Enabled() {
    static const bool on = [] {
        const char* env = std::getenv("GOW3_PERF_LOG");
        return !(env && env[0] == '0');
    }();
    return on;
}

std::int64_t NowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// ---------------------------------------------------------------- frame path

namespace {
std::atomic<std::uint64_t> flips{0};
std::atomic<std::int64_t> last_flip_ns{0};
std::uint64_t flip_base[NumFlipCounters]; ///< counters at the previous flip (flip thread only)
} // namespace

void ReadFlipCounters(std::uint64_t (&out)[NumFlipCounters]) {
    constexpr auto r = std::memory_order_relaxed;
    out[GpuIdle] = Gow3Stats::gpu_idle_ns.load(r);
    out[TickWait] = Gow3Stats::tick_wait_ns.load(r);
    out[RecorderWait] = Gow3Stats::sync_recording_ns.load(r);
    out[HostCopyWait] = Gow3Stats::host_copies_wait_ns.load(r);
    out[FrameWait] = Gow3Stats::frame_wait_ns.load(r);
    out[JobCounterWait] = Gow3Stats::guest_counter_wait_ns.load(r);
    out[Compiles] = compiles_total.load(r);
    out[CompileNs] = compile_ns_total.load(r);
    out[FileBytes] = file_bytes_read.load(r);
}

std::int64_t NoteFlip(std::int64_t now_ns, std::int64_t long_ns,
                      std::uint64_t (&delta)[NumFlipCounters]) {
    std::uint64_t now[NumFlipCounters];
    ReadFlipCounters(now);
    const std::int64_t last = last_flip_ns.exchange(now_ns, std::memory_order_relaxed);
    flips.fetch_add(1, std::memory_order_relaxed);
    const std::int64_t frame = last ? now_ns - last : 0;
    const bool is_long = last && frame > long_ns;
    for (unsigned i = 0; i < NumFlipCounters; ++i) {
        delta[i] = is_long ? now[i] - flip_base[i] : 0;
        flip_base[i] = now[i];
    }
    return is_long ? frame : 0;
}

std::uint64_t Flips() {
    return flips.load(std::memory_order_relaxed);
}

std::int64_t LastFlipNs() {
    return last_flip_ns.load(std::memory_order_relaxed);
}

// ---------------------------------------------------------------- thread processor time

namespace {
// One small platform part: a reference to a thread that another thread can read the processor
// time of, taken by the thread itself.
#ifdef _WIN32
using ThreadRef = HANDLE;
bool OpenSelf(ThreadRef& ref) {
    ref = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentThreadId());
    return ref != nullptr;
}
std::int64_t ReadCpu(ThreadRef ref) {
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(ref, &created, &exited, &kernel, &user)) {
        return -1;
    }
    const auto ns = [](const FILETIME& t) {
        return std::int64_t((std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 100;
    };
    return ns(kernel) + ns(user);
}
void Close(ThreadRef ref) {
    CloseHandle(ref);
}
#elif defined(__APPLE__)
using ThreadRef = mach_port_t; // no reference taken: valid while the thread lives
bool OpenSelf(ThreadRef& ref) {
    ref = pthread_mach_thread_np(pthread_self());
    return ref != MACH_PORT_NULL;
}
std::int64_t ReadCpu(ThreadRef ref) {
    thread_basic_info_data_t info{};
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    if (thread_info(ref, THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count) !=
        KERN_SUCCESS) {
        return -1;
    }
    const auto ns = [](const time_value_t& t) {
        return std::int64_t(t.seconds) * 1000000000 + std::int64_t(t.microseconds) * 1000;
    };
    return ns(info.user_time) + ns(info.system_time);
}
void Close(ThreadRef) {}
#else
using ThreadRef = clockid_t;
bool OpenSelf(ThreadRef& ref) {
    return pthread_getcpuclockid(pthread_self(), &ref) == 0;
}
std::int64_t ReadCpu(ThreadRef ref) {
    timespec ts{};
    if (clock_gettime(ref, &ts) != 0) {
        return -1;
    }
    return std::int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}
void Close(ThreadRef) {}
#endif

constexpr unsigned MaxSlots = 512, MaxGroups = 96;
struct Group {
    char name[32];
    std::int64_t ended_ns; ///< time of threads that ended in the window
    unsigned ended;        ///< threads that ended in the window
};
struct Slot {
    bool used;
    unsigned group;
    ThreadRef ref;
    std::int64_t base_ns; ///< processor time at the last sample
};
std::mutex registry_mutex;
Slot slots[MaxSlots];
Group groups[MaxGroups];
unsigned group_count = 0;

// "shadPS4:GpuCommandProcessor" -> "GpuCommandProcessor", "NdJobWorkerThread3" -> "NdJobWorkerThread"
void GroupName(const char* raw, char (&out)[32]) {
    std::string_view name{raw ? raw : ""};
    for (const std::string_view prefix : {"shadPS4:", "gow3:", "GoW3:", "GPU:"}) {
        if (name.substr(0, prefix.size()) == prefix) {
            name.remove_prefix(prefix.size());
            break;
        }
    }
    while (name.size() > 1 && std::isdigit(static_cast<unsigned char>(name.back()))) {
        name.remove_suffix(1);
    }
    if (name.empty()) {
        name = "unnamed";
    }
    const std::size_t n = std::min(name.size(), sizeof(out) - 1);
    std::memcpy(out, name.data(), n);
    out[n] = 0;
}

unsigned FindGroup(const char (&name)[32]) { // registry_mutex held
    for (unsigned g = 0; g < group_count; ++g) {
        if (std::strcmp(groups[g].name, name) == 0) {
            return g;
        }
    }
    if (group_count == MaxGroups) {
        return MaxGroups - 1; // the last group collects the rest
    }
    std::memcpy(groups[group_count].name, name, sizeof(name));
    return group_count++;
}

void Unregister(int slot) {
    std::scoped_lock lock{registry_mutex};
    Slot& s = slots[slot];
    if (!s.used) {
        return;
    }
    const std::int64_t now = ReadCpu(s.ref);
    if (now >= s.base_ns) {
        groups[s.group].ended_ns += now - s.base_ns;
    }
    ++groups[s.group].ended;
    Close(s.ref);
    s.used = false;
}

// The thread's slot; its destructor gives the slot back when the thread ends.
struct ThreadSlot {
    int slot = -1;
    ~ThreadSlot() {
        if (slot >= 0) {
            Unregister(slot);
        }
    }
};
thread_local ThreadSlot this_thread_slot;
} // namespace

void RegisterCurrentThread(const char* name) {
    if (!Enabled()) {
        return;
    }
    char group_name[32];
    GroupName(name, group_name);
    std::scoped_lock lock{registry_mutex};
    if (const int slot = this_thread_slot.slot; slot >= 0) {
        slots[slot].group = FindGroup(group_name); // renamed: counted under the new name from now on
        return;
    }
    for (unsigned i = 0; i < MaxSlots; ++i) {
        if (slots[i].used) {
            continue;
        }
        ThreadRef ref{};
        if (!OpenSelf(ref)) {
            return;
        }
        const std::int64_t now = ReadCpu(ref);
        slots[i] = Slot{true, FindGroup(group_name), ref, now < 0 ? 0 : now};
        this_thread_slot.slot = int(i);
        return;
    }
}

std::vector<ThreadGroup> SampleThreads() {
    std::vector<ThreadGroup> out;
    std::scoped_lock lock{registry_mutex};
    out.resize(group_count);
    for (unsigned g = 0; g < group_count; ++g) {
        out[g] = ThreadGroup{groups[g].name, groups[g].ended, double(groups[g].ended_ns)};
        groups[g].ended = 0;
        groups[g].ended_ns = 0;
    }
    for (Slot& s : slots) {
        if (!s.used) {
            continue;
        }
        const std::int64_t now = ReadCpu(s.ref);
        if (now < 0) { // gone without its destructor (a thread killed from outside)
            Close(s.ref);
            s.used = false;
            continue;
        }
        out[s.group].ns += double(std::max<std::int64_t>(0, now - s.base_ns));
        ++out[s.group].threads;
        s.base_ns = now;
    }
    out.erase(std::remove_if(out.begin(), out.end(), [](const ThreadGroup& g) { return g.threads == 0; }),
              out.end());
    std::sort(out.begin(), out.end(), [](const ThreadGroup& a, const ThreadGroup& b) { return a.ns > b.ns; });
    return out;
}

std::int64_t CurrentThreadCpuNs() {
    ThreadRef ref{};
    if (!OpenSelf(ref)) {
        return -1;
    }
    const std::int64_t ns = ReadCpu(ref);
    Close(ref);
    return ns;
}

// ---------------------------------------------------------------- system queries

namespace {
#if defined(__x86_64__) || defined(_M_X64)
[[maybe_unused]] std::string CpuidBrand() {
    unsigned regs[12] = {};
    for (unsigned i = 0; i < 3; ++i) {
        unsigned a, b, c, d;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000002u + i), "c"(0));
        regs[i * 4 + 0] = a;
        regs[i * 4 + 1] = b;
        regs[i * 4 + 2] = c;
        regs[i * 4 + 3] = d;
    }
    char text[49] = {};
    std::memcpy(text, regs, 48);
    std::string brand{text};
    const auto first = brand.find_first_not_of(' ');
    return first == std::string::npos ? std::string{} : brand.substr(first);
}
#endif

#ifdef __APPLE__
std::string SysctlText(const char* name) {
    char buffer[256] = {};
    std::size_t size = sizeof(buffer) - 1;
    return sysctlbyname(name, buffer, &size, nullptr, 0) == 0 ? std::string{buffer} : std::string{};
}
long long SysctlNumber(const char* name) {
    long long value = 0;
    std::size_t size = sizeof(value);
    if (sysctlbyname(name, &value, &size, nullptr, 0) != 0) {
        return -1;
    }
    return size == 4 ? (long long)(*reinterpret_cast<int*>(&value)) : value;
}
#endif

#ifdef __linux__
std::string FileText(const char* path) {
    std::ifstream file{path};
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}
long long MeminfoMib(const std::string& text, const char* key) {
    const auto at = text.find(key);
    return at == std::string::npos ? -1 : std::atoll(text.c_str() + at + std::strlen(key)) / 1024;
}
#endif
} // namespace

SystemInfo QuerySystem() {
    SystemInfo info;
    info.threads = int(std::thread::hardware_concurrency());
#ifdef _WIN32
    info.arch = "x86-64";
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    if (const auto get = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))
                               : nullptr;
        get && get(&version) == 0) {
        char text[96];
        std::snprintf(text, sizeof(text), "Windows %s (%lu.%lu.%lu)",
                      version.dwMajorVersion == 10 && version.dwBuildNumber >= 22000 ? "11"
                      : version.dwMajorVersion == 10                                 ? "10"
                                                                                     : "",
                      version.dwMajorVersion, version.dwMinorVersion, version.dwBuildNumber);
        info.os = text;
    }
    using WineVersionFn = const char*(CDECL*)();
    if (const auto wine = ntdll ? reinterpret_cast<WineVersionFn>(GetProcAddress(ntdll, "wine_get_version"))
                                : nullptr) {
        info.os += std::string(" under Wine ") + wine();
    }
    using IsWow64Process2Fn = BOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);
    if (const auto wow = reinterpret_cast<IsWow64Process2Fn>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"))) {
        USHORT process = 0, native = 0;
        if (wow(GetCurrentProcess(), &process, &native) && native == 0xAA64) { // IMAGE_FILE_MACHINE_ARM64
            info.arch += ", x64 emulation on Arm64";
        }
    }
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    std::vector<char> cores(bytes);
    if (bytes && GetLogicalProcessorInformationEx(
                     RelationProcessorCore,
                     reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(cores.data()), &bytes)) {
        info.cores = 0;
        for (DWORD at = 0; at < bytes;) {
            const auto* entry = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(cores.data() + at);
            ++info.cores;
            at += entry->Size;
        }
    }
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) {
        info.ram_mib = (long long)(memory.ullTotalPhys >> 20);
        info.ram_free_mib = (long long)(memory.ullAvailPhys >> 20);
    }
#if defined(__x86_64__) || defined(_M_X64)
    info.cpu = CpuidBrand();
#endif
#elif defined(__APPLE__)
    info.os = "macOS " + SysctlText("kern.osproductversion") + " (" + SysctlText("kern.osversion") + ")";
    info.arch = "x86-64";
    if (SysctlNumber("sysctl.proc_translated") == 1) {
        info.arch += ", Rosetta 2";
    }
    info.cpu = SysctlText("machdep.cpu.brand_string");
    const std::string model = SysctlText("hw.model");
    if (!model.empty()) {
        info.cpu += " (" + model + ")";
    }
    info.cores = int(SysctlNumber("hw.physicalcpu"));
    if (const long long p = SysctlNumber("hw.perflevel0.physicalcpu"),
        e = SysctlNumber("hw.perflevel1.physicalcpu");
        p > 0 && e > 0) {
        info.cpu += ", " + std::to_string(p) + " performance + " + std::to_string(e) + " efficiency cores";
    }
    info.ram_mib = SysctlNumber("hw.memsize") >> 20;
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) ==
        KERN_SUCCESS) {
        info.ram_free_mib =
            (long long)((std::uint64_t(vm.free_count) + vm.inactive_count) * std::uint64_t(getpagesize()) >> 20);
    }
#else
    utsname name{};
    uname(&name);
    const std::string release = FileText("/etc/os-release");
    std::string pretty = "Linux";
    if (const auto at = release.find("PRETTY_NAME="); at != std::string::npos) {
        pretty = release.substr(at + 12, release.find('\n', at) - at - 12);
        pretty.erase(std::remove(pretty.begin(), pretty.end(), '"'), pretty.end());
    }
    info.os = pretty + " (kernel " + name.release + ")";
    info.arch = name.machine;
    if (info.arch == "x86_64") {
        info.arch = "x86-64";
    }
#if defined(__x86_64__)
    info.cpu = CpuidBrand();
#endif
    const std::string cpuinfo = FileText("/proc/cpuinfo");
    std::vector<std::string> seen;
    std::istringstream lines{cpuinfo};
    std::string line, physical = "0";
    while (std::getline(lines, line)) {
        if (line.rfind("physical id", 0) == 0) {
            physical = line.substr(line.find(':') + 1);
        } else if (line.rfind("core id", 0) == 0) {
            const std::string key = physical + "/" + line.substr(line.find(':') + 1);
            if (std::find(seen.begin(), seen.end(), key) == seen.end()) {
                seen.push_back(key);
            }
        }
    }
    info.cores = seen.empty() ? -1 : int(seen.size());
    const std::string meminfo = FileText("/proc/meminfo");
    info.ram_mib = MeminfoMib(meminfo, "MemTotal:");
    info.ram_free_mib = MeminfoMib(meminfo, "MemAvailable:");
#endif
    return info;
}

ProcessTimes QueryProcess() {
    ProcessTimes times;
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        const auto ns = [](const FILETIME& t) {
            return (long long)((std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 100;
        };
        times.user_ns = ns(user);
        times.kernel_ns = ns(kernel);
    }
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
        times.faults = (long long)counters.PageFaultCount; // soft and hard: Windows does not tell them apart here
    }
#else
    if (rusage usage{}; getrusage(RUSAGE_SELF, &usage) == 0) {
        const auto ns = [](const timeval& t) { return (long long)t.tv_sec * 1000000000 + (long long)t.tv_usec * 1000; };
        times.user_ns = ns(usage.ru_utime);
        times.kernel_ns = ns(usage.ru_stime);
        times.faults = (long long)usage.ru_minflt + usage.ru_majflt;
        times.hard_faults = (long long)usage.ru_majflt;
    }
#endif
    return times;
}

SystemTimes QuerySystemTimes() {
    SystemTimes times;
#ifdef _WIN32
    FILETIME idle, kernel, user;
    if (GetSystemTimes(&idle, &kernel, &user)) {
        const auto ns = [](const FILETIME& t) {
            return (long long)((std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 100;
        };
        times.total = ns(kernel) + ns(user); // kernel time includes the idle time
        times.busy = times.total - ns(idle);
    }
#elif defined(__APPLE__)
    host_cpu_load_info_data_t load{};
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, reinterpret_cast<host_info_t>(&load), &count) ==
        KERN_SUCCESS) {
        const long long tick_ns = 1000000000LL / std::max(1L, sysconf(_SC_CLK_TCK));
        const long long busy = (long long)load.cpu_ticks[CPU_STATE_USER] + load.cpu_ticks[CPU_STATE_SYSTEM] +
                               load.cpu_ticks[CPU_STATE_NICE];
        times.busy = busy * tick_ns;
        times.total = (busy + load.cpu_ticks[CPU_STATE_IDLE]) * tick_ns;
    }
#else
    std::ifstream stat{"/proc/stat"};
    std::string cpu;
    long long v[8] = {};
    if (stat >> cpu >> v[0] >> v[1] >> v[2] >> v[3] >> v[4] >> v[5] >> v[6] >> v[7]; cpu == "cpu") {
        const long long tick_ns = 1000000000LL / std::max(1L, sysconf(_SC_CLK_TCK));
        long long total = 0;
        for (const long long x : v) {
            total += x;
        }
        times.total = total * tick_ns;
        times.busy = (total - v[3] - v[4]) * tick_ns; // without idle and I/O wait
    }
#endif
    return times;
}

std::string ThermalState() {
#ifdef __APPLE__
    // The thermal pressure the system publishes (what NSProcessInfo.thermalState follows).
    static int token = -1;
    if (token == -1 && notify_register_check("com.apple.system.thermalpressurelevel", &token) != 0) {
        token = -2;
    }
    std::uint64_t state = 0;
    if (token < 0 || notify_get_state(token, &state) != 0) {
        return {};
    }
    static constexpr const char* names[] = {"nominal", "moderate", "heavy", "trapping", "sleeping"};
    return state < 5 ? names[state] : "level " + std::to_string(state);
#else
    return {};
#endif
}

// ---------------------------------------------------------------- text helpers

std::string SafeEnvValue(std::string_view name, std::string_view value) {
    // Name words that mark an account, a server or a secret (whole words between underscores).
    static constexpr std::string_view secret_words[] = {
        "NAME",   "NPID",  "PASS",   "PASSWORD", "TOKEN",  "SECRET", "TICKET", "ACCOUNT", "LOGIN",
        "EMAIL",  "MAIL",  "SERVER", "RELAY",    "ADDR",   "ADDRESS", "IP",    "DNS",     "URL",
        "PEER",   "FRIEND", "ONLINE", "RPCN",    "PSN",    "ROOM",   "LOBBY",  "SESSION", "AUTH",
        "COOKIE", "CRED",  "CREDENTIALS", "HOSTNAME", "USER", "PLAYER", "NICK", "CLAN", "TAG",
        "TITLE",  "ID"};
    for (std::size_t at = 0; at <= name.size();) {
        std::size_t end = name.find('_', at);
        if (end == std::string_view::npos) {
            end = name.size();
        }
        const std::string_view word = name.substr(at, end - at);
        for (const std::string_view secret : secret_words) {
            if (word == secret) {
                return "<set>";
            }
        }
        if (end == name.size() && word == "KEY") {
            return "<set>";
        }
        at = end + 1;
    }
    if (value.find_first_of("/\\") != std::string_view::npos) {
        // A path: only its last part, and none when that is a user folder.
        const std::string hidden = HidePath(value);
        std::string_view last = hidden;
        while (!last.empty() && (last.back() == '/' || last.back() == '\\')) {
            last.remove_suffix(1);
        }
        const std::size_t slash = last.find_last_of("/\\");
        last = slash == std::string_view::npos ? last : last.substr(slash + 1);
        return last.empty() || last.size() > 48 || last == "<user>" ? "<path>" : "<path>/" + std::string{last};
    }
    if (value.find('@') != std::string_view::npos || value.find("://") != std::string_view::npos) {
        return "<set>";
    }
    // A host name or an address: a dot between letters, or four dotted numbers.
    unsigned dots = 0;
    bool only_digits_and_dots = !value.empty();
    for (std::size_t i = 0; i < value.size(); ++i) {
        const char c = value[i];
        if (c == '.') {
            ++dots;
            if (i > 0 && i + 1 < value.size() && std::isalpha(static_cast<unsigned char>(value[i - 1])) &&
                std::isalpha(static_cast<unsigned char>(value[i + 1]))) {
                return "<set>";
            }
        } else if (!std::isdigit(static_cast<unsigned char>(c))) {
            only_digits_and_dots = false;
        }
    }
    if (only_digits_and_dots && dots == 3) {
        return "<set>";
    }
    if (value.size() > 64) {
        return "<set, " + std::to_string(value.size()) + " characters>";
    }
    // Only values that look like a setting are printed: numbers, switches and short lowercase words
    // ("on", "auto", "pointers 256", "0.3"). Anything else (mixed case, other characters) could be a
    // name under a variable name not listed above, so it shows as <set>.
    if (value.size() > 32) {
        return "<set, " + std::to_string(value.size()) + " characters>";
    }
    for (const char c : value) {
        const bool fine = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' ||
                          c == ',' || c == ':' || c == '+' || c == '-' || c == '_' || c == 'x';
        if (!fine) {
            return "<set>";
        }
    }
    return std::string{value};
}

std::vector<std::string> EnvLines() {
    std::vector<std::pair<std::string, std::string>> vars;
    const auto take = [&vars](std::string entry) {
        const std::size_t eq = entry.find('=');
        if (eq == std::string::npos || eq == 0) {
            return;
        }
        const std::string name = entry.substr(0, eq);
        if (name.rfind("GOW3_", 0) == 0 || name.rfind("UNCHARTED_", 0) == 0 ||
            name.rfind("MVK_CONFIG_", 0) == 0 || name.rfind("ROSETTA_", 0) == 0) {
            vars.emplace_back(name, SafeEnvValue(name, std::string_view{entry}.substr(eq + 1)));
        }
    };
#ifdef _WIN32
    if (wchar_t* block = GetEnvironmentStringsW()) {
        for (const wchar_t* at = block; *at; at += std::wcslen(at) + 1) {
            const int size = WideCharToMultiByte(CP_UTF8, 0, at, -1, nullptr, 0, nullptr, nullptr);
            std::string entry(size > 0 ? size - 1 : 0, '\0');
            if (size > 1) {
                WideCharToMultiByte(CP_UTF8, 0, at, -1, entry.data(), size, nullptr, nullptr);
            }
            take(entry);
        }
        FreeEnvironmentStringsW(block);
    }
#else
    for (char** at = environ; at && *at; ++at) {
        take(*at);
    }
#endif
    std::sort(vars.begin(), vars.end());
    std::vector<std::string> lines;
    std::string line;
    for (const auto& [name, value] : vars) {
        std::string item = name + "=" + value;
        if (!line.empty() && line.size() + item.size() > 200) {
            lines.push_back(line);
            line.clear();
        }
        line += (line.empty() ? "" : " ") + item;
    }
    if (!line.empty()) {
        lines.push_back(line);
    }
    return lines;
}

FrameSummary SummarizeFrames(const double* sorted_ms, std::size_t count) {
    FrameSummary s;
    if (!count) {
        return s;
    }
    double sum = 0;
    for (std::size_t i = 0; i < count; ++i) {
        sum += sorted_ms[i];
        s.over_33 += sorted_ms[i] > 33.4;
        s.over_50 += sorted_ms[i] > 50.0;
        s.over_100 += sorted_ms[i] > 100.0;
    }
    s.avg_ms = sum / double(count);
    s.max_ms = sorted_ms[count - 1];
    // "1% low": the frame rate of the slowest 1% of frames (their average length), at least one.
    const auto low = [&](std::size_t per_mille) {
        const std::size_t n = std::max<std::size_t>(1, count * per_mille / 1000);
        double worst = 0;
        for (std::size_t i = count - n; i < count; ++i) {
            worst += sorted_ms[i];
        }
        return worst > 0 ? 1000.0 * double(n) / worst : 0.0;
    };
    s.low1_fps = low(10);
    s.low01_fps = low(1);
    return s;
}

} // namespace Gow3PerfLog
