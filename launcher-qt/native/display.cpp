// display.cpp - GPU and monitor helpers in uncharted_native.dll. Picks a Quick Setup preset from the GPU model,
// grades integrated GPUs, reads the display refresh rate, finds this PC's graphics card, memory and processor for
// Auto setup, and does the size math (resolution, aspect ratio, upscaling) plus the option tables used by the
// Display page.

#include "native.h"
#include "json.h"
#include "port.h"

#include <cctype>
#include <cstdlib>

#if !defined(_WIN32) && !defined(__APPLE__)
#include <vulkan/vulkan.h>
#endif
#ifdef _WIN32
#include <dxgi.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <regex>
#include <string>
#include <vector>

namespace {

using Pairs = std::vector<std::pair<std::string, std::string>>;
namespace fs = port::fs;

int give(const std::string &text, char *out, int cap) {
    if ((int)text.size() + 1 > cap) return -(int)(text.size() + 1);
    std::memcpy(out, text.c_str(), text.size() + 1);
    return 0;
}

bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }
bool found(const std::string &s, const std::regex &r) { return std::regex_search(s, r); }

// ------------------------------------------------------------------------------------------------ graphics cards

// normalizes a GPU name for matching: lowercased, "(tm)" and "(r)" removed, runs of whitespace collapsed to one space
std::string name_key(const std::string &name) {
    std::string s;
    for (char c : name) s += (char)std::tolower((unsigned char)c);
    for (const char *mark : {"(tm)", "(r)"})
        for (size_t at; (at = s.find(mark)) != std::string::npos;) s.replace(at, std::strlen(mark), " ");
    std::string out;
    bool space = false;
    for (char c : s) {
        if (std::isspace((unsigned char)c)) { space = !out.empty(); continue; }
        if (space) out += ' ';
        out += c;
        space = false;
    }
    return out;
}

const std::regex &integrated_amd() {
    static const std::regex r(R"(\bradeon\s*(?:610m|640m|660m|680m|740m|760m|780m|860m|880m|890m)\b)"
                              R"(|\bradeon\s+graphics\b|\bradeon\s+vega\b|\bvega\s*(?:3|6|7|8|9|10|11)\b)"
                              R"(|\bryzen\s+.*\bgraphics\b)");
    return r;
}
const std::regex &discrete_arc() { static const std::regex r(R"(\barc\s*(?:pro\s*)?[ab]\d{2,3})"); return r; }
const std::regex &strix_halo() { static const std::regex r(R"(\bradeon\s*80[4-6]0s\b)"); return r; }

// Ryzen AI Max parts (Radeon 8040S/8050S/8060S) are on-die GPUs yet far too fast to count as low-end
bool is_strix_halo(const std::string &n) { return found(n, strix_halo()); }

// true when the model name looks like a low-end on-die GPU, i.e. the kind the IGPU preset targets
bool is_integrated(const std::string &n) {
    if (n.empty() || is_strix_halo(n) || has(n, "nvidia") || has(n, "geforce")) return false;
    static const std::regex rx(R"(\brx\s*\d)");
    if (has(n, "vega 56") || has(n, "vega 64") || has(n, "radeon vii") || found(n, rx)) return false;
    if (has(n, "intel")) return !found(n, discrete_arc());
    return found(n, integrated_amd());
}

// grades an on-die GPU: "weak" (about 30 FPS), "mainstream" (60 FPS at 540p) or "strong" (60 FPS at 720p)
std::string igpu_strength(const std::string &name) {
    std::string n = name_key(name);
    static const std::regex strong(R"(\b(880m|890m)\b)"), mainstream(R"(\b(680m|760m|780m|860m)\b)"),
        weak(R"(\b(610m|640m|660m|740m)\b)");
    if ((has(n, "intel") && has(n, "arc")) || found(n, strong)) return "strong";
    if (found(n, mainstream) || (has(n, "intel") && has(n, "iris xe"))) return "mainstream";
    if (has(n, "intel") || has(n, "vega") || found(n, weak) || has(n, "radeon graphics")) return "weak";
    return "mainstream";
}

// maps a GPU model name to a Quick Setup preset; returns "" for names it cannot classify
std::string tier(const std::string &name) {
    std::string n = name_key(name);
    if (is_strix_halo(n)) return "medium";
    if (is_integrated(n)) return "igpu";
    static const std::regex nvidia_r(R"(\b(rtx|gtx|gt|mx)\s*(\d{3,4})\s*(ti)?\s*(super)?)"),
        amd_r(R"(\brx\s*(\d{3,4})\s*(xtx|xt|gre)?)"), arc_r(R"(\barc\s*([ab])(\d{3}))"), laptop_r(R"(\d{3,4}m\b)");
    std::smatch m;
    std::string t;
    if (std::regex_search(n, m, nvidia_r)) {
        std::string kind = m[1];
        int number = std::stoi(m[2]);
        bool ti = m[3].matched, super = m[4].matched;
        if (kind == "gt" || kind == "mx") t = "low";
        else if (kind == "gtx") {
            if (number == 1080 && ti) t = "high";
            else if ((1060 <= number && number < 1100) || (1660 <= number && number < 1700) || (number == 1650 && super)) t = "medium";
            else t = "low";
        } else {
            int series = number / 100, model = number % 100;
            if (model >= 80) t = series >= 30 ? "ultra" : "high";
            else if (model == 70) t = (series >= 40 && (ti || super)) ? "ultra" : "high";
            else if (model == 60) t = (ti || series >= 50) ? "high" : "medium";
            else t = "medium";
        }
    } else if (std::regex_search(n, m, amd_r)) {
        int number = std::stoi(m[1]);
        std::string suffix = m[2].matched ? std::string(m[2]) : std::string();
        if (number >= 9000) {
            int d = (number % 100) / 10;
            t = d == 7 ? "ultra" : d == 6 ? "high" : "medium";
        } else if (number >= 1000) {
            int series = number / 1000, model = (number % 1000) / 100;
            if (model >= 9) t = "ultra";
            else if (model == 8) t = suffix.rfind("xt", 0) == 0 ? "ultra" : "high";
            else if (model == 7) t = series == 5 ? "medium" : "high";
            else if (model == 6 || number == 5500) t = "medium";
            else t = "low";
        } else {
            t = (number == 470 || number == 480 || number == 570 || number == 580 || number == 590) ? "medium" : "low";
        }
    } else if (has(n, "vega 56") || has(n, "vega 64")) {
        t = "medium";
    } else if (has(n, "radeon vii")) {
        t = "high";
    } else if (std::regex_search(n, m, arc_r)) {
        t = std::stoi(m[2]) >= 500 ? "medium" : "low";
    } else if (has(n, "intel") || (has(n, "radeon") && has(n, "graphics"))) {
        t = "low";   // fallback for Intel (e.g. Arc Pro) and Radeon names none of the patterns above matched
    } else {
        return "";
    }
    if (has(n, "laptop") || has(n, "max-q") || has(n, "mobile") || found(n, laptop_r)) {
        if (t == "ultra") t = "high";
        else if (t == "high") t = "medium";
    }
    return t;
}

// Preset to suggest for a GPU. Low-end on-die GPUs get "igpu"; whether a GPU is on-die comes from the game log
// when it said so, otherwise from the name. Everything else gets tier(). Strix Halo is never sent to "igpu".
// `integrated`: 1 = on-die, 0 = discrete, -1 = unknown.
std::string recommendation(const std::string &name, int integrated) {
    std::string n = name_key(name);
    if (is_strix_halo(n)) return tier(n);
    static const std::regex separate(R"(\b(?:nvidia|geforce|radeon vii)\b|\brx\s*(?:\d|vega))");
    bool igpu = integrated == 1;
    if (integrated < 0 || found(n, discrete_arc()) || found(n, separate)) igpu = is_integrated(n);
    return igpu ? "igpu" : tier(name);
}

// Finds the GPU of the most recent game run. Logs are tried newest first; within the first 400 lines the
// "GPU: using <name>" line gives the name and the "GPU <n>: <name> (DiscreteGpu|IntegratedGpu)" lines give its type.
// Returns false if none of the logs contains a "using" line.
bool from_logs(const std::vector<fs::path> &logs, std::string &name, int &integrated) {
    struct Log { fs::path path; fs::file_time_type written; };
    std::vector<Log> present;
    for (const fs::path &p : logs) {
        std::error_code ec;
        const fs::file_time_type written = fs::last_write_time(p, ec);
        if (!ec) present.push_back({p, written});
    }
    std::sort(present.begin(), present.end(), [](const Log &a, const Log &b) { return a.written > b.written; });
    for (const Log &log : present) {
        std::vector<uint8_t> bytes;
        port::read_part(log.path, 0, 1 << 20, bytes);
        if (bytes.empty()) continue;
        const std::string text(bytes.begin(), bytes.end());
        std::string using_name;
        std::vector<std::pair<std::string, std::string>> kinds;
        size_t pos = 0;
        for (int number = 0; pos < text.size() && number <= 400; ++number) {
            size_t end = text.find('\n', pos);
            std::string line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
            pos = end == std::string::npos ? text.size() : end + 1;
            std::string stripped = line;
            while (!stripped.empty() && (stripped.back() == '\r' || stripped.back() == ' ' || stripped.back() == '\t')) stripped.pop_back();
            if (line.rfind("GPU: using ", 0) == 0) {
                using_name = stripped.substr(11);
                size_t a = using_name.find_first_not_of(" \t");
                using_name = a == std::string::npos ? "" : using_name.substr(a);
            } else if (line.rfind("GPU ", 0) == 0 && line.find(": ") != std::string::npos) {
                size_t colon = line.find(": ");
                std::string head = line.substr(4, colon - 4), card = stripped.substr(colon + 2);
                size_t a = head.find_first_not_of(" \t"), b = head.find_last_not_of(" \t");
                head = a == std::string::npos ? "" : head.substr(a, b - a + 1);
                if (!head.empty() && std::all_of(head.begin(), head.end(), ::isdigit) && !card.empty() && card.back() == ')') {
                    size_t open = card.rfind(" (");
                    if (open != std::string::npos)
                        kinds.push_back({card.substr(0, open), card.substr(open + 2, card.size() - open - 3)});
                }
            }
        }
        if (!using_name.empty()) {
            name = using_name;
            integrated = -1;
            for (auto &k : kinds)
                if (k.first == using_name) integrated = k.second == "IntegratedGpu" ? 1 : k.second == "DiscreteGpu" ? 0 : -1;
            return true;
        }
    }
    return false;
}

// a graphics card: its name, on-die or not, and its own video memory (on-die GPUs: what the system sets aside)
struct Adapter {
    std::string name;
    bool integrated = false;
    long long vram_mib = 0;
};

#ifdef _WIN32
// the DXGI adapters, skipping software renderers and duplicates. DXGI does not say which GPU is on-die: one with less
// than 1 GiB of its own memory (Intel's 128 MiB) or an on-die name (AMD APUs set aside more) counts as integrated
std::vector<Adapter> adapter_list() {
    std::vector<Adapter> out;
    IDXGIFactory1 *factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&factory))) return out;
    IDXGIAdapter1 *a = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            Adapter g;
            g.name = port::utf8(std::wstring(d.Description));
            g.vram_mib = (long long)(d.DedicatedVideoMemory >> 20);
            g.integrated = g.vram_mib < 1024 || is_integrated(name_key(g.name));
            bool seen = false;
            for (const Adapter &o : out) seen |= o.name == g.name;
            if (!g.name.empty() && !seen) out.push_back(g);
        }
        a->Release();
    }
    factory->Release();
    return out;
}
#elif defined(__APPLE__)
// macOS: the graphics are part of the chip and share the RAM; on Apple silicon they carry the chip's name ("Apple M2
// Pro"). The launcher does not start the Vulkan driver (MoltenVK) only to read that: in the launcher it aborted on a
// CI Mac. Every Mac gets the same Auto setup row anyway.
std::vector<Adapter> adapter_list() {
    Adapter g;
    g.integrated = true;
    char brand[256] = {};
    size_t size = sizeof brand - 1;
    if (sysctlbyname("machdep.cpu.brand_string", brand, &size, nullptr, 0) == 0 && std::strncmp(brand, "Apple", 5) == 0)
        g.name = brand;
    else
        g.name = port::machine_arm64() ? "Apple silicon graphics" : "Mac graphics";
    return {g};
}
#else
// Linux: the Vulkan devices, skipping CPU renderers and duplicates (the runtime renders through Vulkan too); video
// memory is the largest device-local heap, the size the runtime compares when it picks a device
std::vector<Adapter> adapter_list() {
    std::vector<Adapter> out;
    void *lib = port::load_library_name("libvulkan.so.1");
    if (!lib) return out;
    typedef VkResult (*CreateInstance)(const VkInstanceCreateInfo *, const VkAllocationCallbacks *, VkInstance *);
    typedef void (*DestroyInstance)(VkInstance, const VkAllocationCallbacks *);
    typedef VkResult (*EnumerateDevices)(VkInstance, uint32_t *, VkPhysicalDevice *);
    typedef void (*DeviceProperties)(VkPhysicalDevice, VkPhysicalDeviceProperties *);
    typedef void (*MemoryProperties)(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *);
    CreateInstance create = (CreateInstance)port::symbol(lib, "vkCreateInstance");
    DestroyInstance destroy = (DestroyInstance)port::symbol(lib, "vkDestroyInstance");
    EnumerateDevices enumerate = (EnumerateDevices)port::symbol(lib, "vkEnumeratePhysicalDevices");
    DeviceProperties properties = (DeviceProperties)port::symbol(lib, "vkGetPhysicalDeviceProperties");
    MemoryProperties memory = (MemoryProperties)port::symbol(lib, "vkGetPhysicalDeviceMemoryProperties");
    if (!create || !destroy || !enumerate || !properties || !memory) return out;
    VkInstanceCreateInfo info{};   // the loader refuses a null one
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    VkInstance instance = VK_NULL_HANDLE;
    if (create(&info, nullptr, &instance) != VK_SUCCESS) return out;
    uint32_t count = 0;
    if (enumerate(instance, &count, nullptr) == VK_SUCCESS && count) {
        std::vector<VkPhysicalDevice> devices(count);
        if (enumerate(instance, &count, devices.data()) == VK_SUCCESS) {
            for (uint32_t i = 0; i < count; ++i) {
                VkPhysicalDeviceProperties p;
                properties(devices[i], &p);
                if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
                Adapter g;
                g.name = p.deviceName;
                g.integrated = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
                VkPhysicalDeviceMemoryProperties m;
                memory(devices[i], &m);
                for (uint32_t h = 0; h < m.memoryHeapCount; ++h)
                    if (m.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                        g.vram_mib = std::max(g.vram_mib, (long long)(m.memoryHeaps[h].size >> 20));
                bool seen = false;
                for (const Adapter &o : out) seen |= o.name == g.name;
                if (!g.name.empty() && !seen) out.push_back(g);
            }
        }
    }
    destroy(instance, nullptr);
    return out;
}
#endif

std::vector<std::string> adapters() {
    std::vector<std::string> names;
    for (const Adapter &a : adapter_list()) names.push_back(a.name);
    return names;
}

// the graphics card the game will use: the one the newest game log names, else the one the runtime picks
// (vk_instance.cpp: a dedicated card before an on-die one, then the most video memory)
bool game_adapter(const std::vector<fs::path> &logs, Adapter &out) {
    std::vector<Adapter> list = adapter_list();
    if (list.empty()) return false;
    std::string used;
    int integrated = -1;
    if (from_logs(logs, used, integrated))
        for (const Adapter &a : list)
            if (a.name == used) { out = a; return true; }
    std::stable_sort(list.begin(), list.end(), [](const Adapter &a, const Adapter &b) {
        return a.integrated != b.integrated ? !a.integrated : a.vram_mib > b.vram_mib;
    });
    out = list[0];
    return true;
}

std::vector<fs::path> path_lines(const un_path_char *logs) {
    std::vector<fs::path> paths;
    const std::wstring all = port::wtext(logs, L"");
    for (size_t pos = 0; pos <= all.size();) {
        size_t end = all.find(L'\n', pos);
        std::wstring p = all.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos);
        if (!p.empty() && p.back() == L'\r') p.pop_back();
        if (!p.empty()) paths.push_back(port::path(p));
        if (end == std::wstring::npos) break;
        pos = end + 1;
    }
    return paths;
}

// ------------------------------------------------------------------------------------------------ screen and sizes

const char *const RESOLUTIONS[][2] = {{"960x540", "540p"},   {"1280x720", "720p"},   {"1600x900", "900p"},
                                      {"1920x1080", "1080p"}, {"2560x1440", "1440p"}, {"2880x1620", "1620p"},
                                      {"3840x2160", "4K"}};
const char *const ASPECTS[] = {"16:10", "16:9", "21:9", "32:9"};
const char *const UPSCALE_PRESETS[][2] = {{"off", "Native AA"}, {"quality", "Quality"}, {"balanced", "Balanced"},
                                          {"performance", "Performance"}, {"ultra", "Ultra Performance"}};

double aspect_width(const std::string &a) {
    if (a == "16:10") return 16.0 / 10;
    if (a == "16:9") return 16.0 / 9;
    if (a == "21:9") return 64.0 / 27;
    if (a == "32:9") return 32.0 / 9;
    return 0;
}

double upscale_scale(const std::string &q) {
    if (q == "quality") return 1.5;
    if (q == "balanced") return 1.7;
    if (q == "performance") return 2.0;
    if (q == "ultra") return 3.0;
    return 0;
}

bool temporal(const std::string &u) { return u == "fsr3" || u == "fsr4" || u == "fsr411" || u == "dlss"; }

long long half_even(double v) { return (long long)std::nearbyint(v); }

// Adjusts a 16:9 resolution to another aspect ratio. Wider ratios keep the height and round the width to a multiple
// of 16 (e.g. 1440p at 21:9 -> 3440x1440); narrower ones keep the width and round the height to a multiple of 4
// (e.g. 720p at 16:10 -> 1280x800).
std::string at_aspect(const std::string &resolution, const std::string &aspect) {
    long long width = std::stoll(resolution.substr(0, resolution.find('x'))), height = std::stoll(resolution.substr(resolution.find('x') + 1));
    double w = aspect_width(aspect);
    if (w == 0 || aspect == "16:9") return resolution;
    if (w < 16.0 / 9) height = half_even(width / w / 4) * 4;
    else if (aspect == "21:9" && (height == 1080 || height == 1440 || height == 1600))
        width = height == 1080 ? 2560 : height == 1440 ? 3440 : 3840;   // real ultrawide panel widths
    else width = half_even(height * w / 16) * 16;
    return std::to_string(width) + "x" + std::to_string(height);
}

}  // namespace

extern "C" {

// Suggests a preset. `logs` lists game log paths, one per line; the newest one naming a GPU decides. Without such
// a log, the highest-ranked DXGI adapter is used. Output: name\tintegrated(1/0/-1)\tpreset, preset possibly empty.
UN_API int un_gpu_recommendation(const un_path_char *logs, char *out, int cap) {
    const std::vector<fs::path> paths = path_lines(logs);
    std::string name;
    int integrated = -1;
    if (!from_logs(paths, name, integrated)) {
        std::vector<std::string> names = adapters();
        const char *order[] = {"igpu", "low", "medium", "high", "ultra"};
        int best = -1;
        for (const std::string &n : names) {
            std::string t = tier(n);
            int rank = -1;
            for (int k = 0; k < 5; ++k) if (t == order[k]) rank = k;
            if (rank > best) { best = rank; name = n; }
        }
        if (name.empty() && !names.empty()) name = names[0];
    }
    std::string preset = name.empty() ? "" : recommendation(name, integrated);
    return give(name + "\t" + std::to_string(integrated) + "\t" + preset, out, cap);
}

// What Auto setup (pages.cpp auto_setup) needs to know about this PC, as JSON: "gpu" (the card the game will use, ""
// when none was found), "integrated", "vram_mib" (its own video memory), "ram_mib", "threads" (logical processors),
// "os" (windows / linux / macos) and "arm64" (an Arm machine, where the x86-64 game runs through Rosetta 2 on a Mac,
// Windows' x64 emulation or FEX-Emu / box64 on Linux). `logs`: game logs as for un_gpu_recommendation. The screen
// comes from the window (core.cpp). Slow on some PCs (the GPU list): call it off the window's thread.
UN_API int un_machine_specs(const un_path_char *logs, char *out, int cap) {
    Adapter gpu;
    game_adapter(path_lines(logs), gpu);
    json::Value v = json::Value::object();
    v.set("gpu", json::Value::text(gpu.name));
    v.set("integrated", json::Value::boolean(gpu.integrated));
    v.set("vram_mib", json::Value::integer(gpu.vram_mib));
    v.set("ram_mib", json::Value::integer(port::ram_mib()));
    v.set("threads", json::Value::integer(port::hardware_threads()));
#if defined(_WIN32)
    v.set("os", json::Value::text("windows"));
#elif defined(__APPLE__)
    v.set("os", json::Value::text("macos"));
#else
    v.set("os", json::Value::text("linux"));
#endif
    v.set("arm64", json::Value::boolean(port::machine_arm64()));
    return give(json::dump(v, false), out, cap);
}

// How the settings of a game's last run held up, from its boot.log (the runtime's performance log, on by default), for
// Auto setup: did the frame rate stay at its limit? As JSON: "gpu" (the "GPU: using" card), "scene" (the size the game
// drew, GOW3_SCENE_SIZE), "upscaler" (the header's word: off, FSR 3.1, FSR 4, TAA, DLSS), "limit" (the FPS limit),
// "windows" (5 s windows that count), "at_limit" (those at 95% of the limit or more) and "busy" (windows left out
// because other programs used a quarter of the processor or more: a scratch build or a copy running beside the game
// says nothing about the game). Left out as well: the first two windows (the start, the first loading) and windows with
// fewer than half the draws per frame of the run's busiest one (menus and loading screens hold a limit that play may
// not). {} when the log has no performance lines.
UN_API int un_perf_measure(const un_path_char *log, char *out, int cap) {
    std::vector<uint8_t> bytes;
    port::read_part(port::path(port::wtext(log, L"")), 0, 16 << 20, bytes);
    const std::string text(bytes.begin(), bytes.end());
    std::string gpu, scene, upscaler;
    long long limit = 0, seen = 0;
    double other = 0;   // "other programs N%" of the window's Perf system line (printed before its Perf frames line)
    struct Window { double fps, other; long long draws; };
    std::vector<Window> list;
    auto after = [](const std::string &line, const char *key) {   // the text after `key`, "" without it
        const size_t at = line.find(key);
        return at == std::string::npos ? std::string() : line.substr(at + std::strlen(key));
    };
    for (size_t pos = 0; pos < text.size();) {
        const size_t end = std::min(text.find('\n', pos), text.size());
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (gpu.empty() && line.rfind("GPU: using ", 0) == 0) {
            gpu = line.substr(11);
        } else if (line.rfind("Perf header: display ", 0) == 0) {
            const std::string l = after(line, "FPS limit "), u = after(line, "; upscaler ");
            limit = std::atoll(l.c_str());
            upscaler = u.substr(0, u.find(" ("));
        } else if (line.rfind("Perf header: env: ", 0) == 0) {
            const std::string s = after(line, "GOW3_SCENE_SIZE=");
            if (!s.empty()) scene = s.substr(0, s.find(' '));
        } else if (line.rfind("Perf system (", 0) == 0) {
            other = std::atof(after(line, "other programs ").c_str());
        } else if (line.rfind("Perf frames (", 0) == 0) {
            if (++seen <= 2) continue;
            list.push_back({std::atof(after(line, "): ").c_str()), other, std::atoll(after(line, "per frame: ").c_str())});
        }
    }
    long long most = 0, windows = 0, at_limit = 0, busy = 0;
    for (const Window &w : list) most = std::max(most, w.draws);
    for (const Window &w : list) {
        if (w.draws * 2 < most) continue;
        if (w.other >= 25) { ++busy; continue; }
        ++windows;
        if (limit > 0 && w.fps >= 0.95 * (double)limit) ++at_limit;
    }
    json::Value v = json::Value::object();
    if (limit > 0 && seen > 0) {
        v.set("gpu", json::Value::text(gpu));
        v.set("scene", json::Value::text(scene));
        v.set("upscaler", json::Value::text(upscaler));
        v.set("limit", json::Value::integer(limit));
        v.set("windows", json::Value::integer(windows));
        v.set("at_limit", json::Value::integer(at_limit));
        v.set("busy", json::Value::integer(busy));
    }
    return give(json::dump(v, false), out, cap);
}

// single GPU lookup selected by `what`: "tier", "recommend", "igpu_class" or "integrated" (`integrated` arg: 1/0/-1)
UN_API int un_gpu_query(const char *what, const char *name, int integrated, char *out, int cap) {
    std::string w = what ? what : "", n = name ? name : "", r;
    if (w == "tier") r = tier(n);
    else if (w == "recommend") r = recommendation(n, integrated);
    else if (w == "igpu_class") r = igpu_strength(n);
    else if (w == "integrated") r = is_integrated(name_key(n)) ? "1" : "0";
    return give(r, out, cap);
}

UN_API int un_monitor_refresh_hz(void) {
#ifdef _WIN32
    HDC dc = GetDC(nullptr);
    int hz = dc ? GetDeviceCaps(dc, VREFRESH) : 0;
    if (dc) ReleaseDC(nullptr, dc);
    return hz > 1 ? hz : 60;
#else
    return 60;   // the Qt window knows the screen's rate; the core only reports the value the pages show
#endif
}

// fixed option lists by name: "resolutions" and "upscale_presets" give value\tlabel, "aspects" gives value\tvalue,
// "temporal_upscalers" gives one id per line
UN_API int un_display_table(const char *name, char *out, int cap) {
    std::string n = name ? name : "", text;
    if (n == "resolutions") for (auto &r : RESOLUTIONS) text += std::string(r[0]) + "\t" + r[1] + "\n";
    else if (n == "aspects") for (auto *a : ASPECTS) text += std::string(a) + "\t" + a + "\n";
    else if (n == "upscale_presets") for (auto &u : UPSCALE_PRESETS) text += std::string(u[0]) + "\t" + u[1] + "\n";
    else if (n == "temporal_upscalers") text = "fsr3\nfsr4\nfsr411\ndlss\n";
    return give(text, out, cap);
}

// value\tlabel per resolution, where the label is the height after aspect adjustment ("4K" when it is 2160)
UN_API int un_resolution_options(const char *aspect, char *out, int cap) {
    std::string text, a = aspect ? aspect : "16:9";
    for (auto &r : RESOLUTIONS) {
        std::string s = at_aspect(r[0], a);
        std::string h = s.substr(s.find('x') + 1);
        text += std::string(r[0]) + "\t" + (h == "2160" ? std::string("4K") : h + "p") + "\n";
    }
    return give(text, out, cap);
}

UN_API int un_aspect_resolution(const char *resolution, const char *aspect, char *out, int cap) {
    return give(at_aspect(resolution ? resolution : "1920x1080", aspect ? aspect : "16:9"), out, cap);
}

// Output "render\toutput". With an upscaler active, render is the reduced internal size (width rounded to 16, height
// to 4) and output the final size; without one, the first field is the plain size and the second stays empty.
UN_API int un_game_sizes(const char *resolution, const char *aspect, const char *upscale, const char *upscaling, char *out,
                         int cap) {
    std::string output = at_aspect(resolution ? resolution : "1920x1080", aspect ? aspect : "16:9");
    double scale = upscale_scale(upscale ? upscale : "off");
    std::string u = upscaling ? upscaling : "off";
    if (scale == 0 || (!temporal(u) && u != "fsr1")) return give(output + "\t", out, cap);
    long long width = std::stoll(output.substr(0, output.find('x'))), height = std::stoll(output.substr(output.find('x') + 1));
    std::string render = std::to_string(std::max(16LL, half_even(width / scale / 16) * 16)) + "x" +
                         std::to_string(std::max(4LL, half_even(height / scale / 4) * 4));
    return give(render + "\t" + output, out, cap);
}

// derive the upscaler choice from the stored settings (temporal upscaler if set, otherwise fsr1 if on, otherwise
// off); the next export does the same for anti-aliasing (taa or off)
UN_API int un_upscaling_choice(const char *upscaler, const char *fsr1, char *out, int cap) {
    std::string u = upscaler ? upscaler : "off";
    if (temporal(u)) return give(u, out, cap);
    return give(std::string(fsr1 && std::string(fsr1) == "1" ? "fsr1" : "off"), out, cap);
}

UN_API int un_anti_aliasing_choice(const char *upscaler, const char *launcher_aa, char *out, int cap) {
    std::string u = upscaler ? upscaler : "off";
    if (u == "off" || u == "taa") return give(u, out, cap);
    return give(std::string(launcher_aa && std::string(launcher_aa) == "taa" ? "taa" : "off"), out, cap);
}

// upscalers available in this install as value\tlabel: off, FSR 1 and FSR 3.1 always; FSR 4 only if AMD's two DLLs
// (Windows) or its model files (Linux) are present, DLSS only if both DLLs are. The game falls back to FSR 3.1 on a
// GPU that cannot run FSR 4.
UN_API int un_upscaling_options(const un_path_char *root, char *out, int cap) {
    const fs::path r = port::path(port::wtext(root, L"."));
    auto file = [&](const char *rel) {
        std::error_code ec;
        return fs::is_regular_file(r / rel, ec);
    };
    std::string text = "off\tOff\nfsr1\tFSR 1\nfsr3\tFSR 3.1\n";
    if (file("gow3_pc/fsr4_shaders/fsr4_model_v07_i8_native_1080_pre.spv") ||
        (file("gow3_pc/out/amd_fidelityfx_loader_vk.dll") && file("gow3_pc/out/amd_fidelityfx_upscaler_vk.dll")))
        text += "fsr4\tFSR 4\n";
    if (file("gow3_pc/out/gow3_dlss.dll") && file("gow3_pc/out/nvngx_dlss.dll")) text += "dlss\tDLSS\n";
    return give(text, out, cap);
}

}  // extern "C"
