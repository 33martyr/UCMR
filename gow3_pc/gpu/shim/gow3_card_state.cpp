// SPDX-License-Identifier: GPL-2.0-or-later
#include "gow3_card_state.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <dlfcn.h>
#endif

namespace Gow3CardState {
namespace {

// ---- the one platform part: the driver's own NVML library and a function in it
#ifdef _WIN32
void* OpenNvml() { // from System32 only, where the driver puts it: never a file of that name beside the game
    return reinterpret_cast<void*>(LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
}
void* Function(void* library, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(library), name));
}
#elif defined(__linux__)
void* OpenNvml() {
    return dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL);
}
void* Function(void* library, const char* name) {
    return dlsym(library, name);
}
#else
void* OpenNvml() {
    return nullptr;
}
void* Function(void*, const char*) {
    return nullptr;
}
#endif

constexpr int GraphicsClock = 0, MemoryClock = 2, CardSensor = 0;

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

struct Nvml { // every function returns 0 for success
    using Device = void*;
    int (*count)(unsigned*) = nullptr;
    int (*at)(unsigned, Device*) = nullptr;
    int (*name)(Device, char*, unsigned) = nullptr;
    int (*clock)(Device, int, unsigned*) = nullptr;
    int (*max_clock)(Device, int, unsigned*) = nullptr;
    int (*load)(Device, unsigned*) = nullptr; // writes two numbers: the card's and its memory's load
    int (*power)(Device, unsigned*) = nullptr;
    int (*limit)(Device, unsigned*) = nullptr;
    int (*temperature)(Device, int, unsigned*) = nullptr;
    int (*reasons)(Device, unsigned long long*) = nullptr;
    Device device = nullptr;

    explicit Nvml(const std::string& vulkan_device) {
        void* library = OpenNvml(); // stays open until the game ends
        if (!library) {
            return;
        }
        int (*init)() = nullptr;
        const auto find = [library](auto& function, const char* wanted, const char* older = nullptr) {
            void* f = Function(library, wanted);
            if (!f && older) {
                f = Function(library, older);
            }
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(f);
        };
        find(init, "nvmlInit_v2", "nvmlInit");
        find(count, "nvmlDeviceGetCount_v2", "nvmlDeviceGetCount");
        find(at, "nvmlDeviceGetHandleByIndex_v2", "nvmlDeviceGetHandleByIndex");
        find(name, "nvmlDeviceGetName");
        find(clock, "nvmlDeviceGetClockInfo");
        find(max_clock, "nvmlDeviceGetMaxClockInfo");
        find(load, "nvmlDeviceGetUtilizationRates");
        find(power, "nvmlDeviceGetPowerUsage");
        find(limit, "nvmlDeviceGetEnforcedPowerLimit");
        find(temperature, "nvmlDeviceGetTemperature");
        find(reasons, "nvmlDeviceGetCurrentClocksEventReasons", "nvmlDeviceGetCurrentClocksThrottleReasons");
        unsigned cards = 0;
        if (!init || !count || !at || !name || init() != 0 || count(&cards) != 0) {
            return;
        }
        const std::string wanted = Lower(vulkan_device);
        for (unsigned i = 0; i < cards && !device; ++i) {
            Device card = nullptr;
            char text[96] = {};
            if (at(i, &card) != 0 || name(card, text, sizeof(text)) != 0 || !text[0] || wanted.empty()) {
                continue;
            }
            const std::string card_name = Lower(text);
            if (wanted.find(card_name) != std::string::npos || card_name.find(wanted) != std::string::npos) {
                device = card;
            }
        }
    }
};

} // namespace

std::string ReasonsText(long long reasons) {
    if (reasons <= 0) {
        return {};
    }
    static constexpr struct {
        long long bit;
        const char* text;
    } names[] = {{0x4, "power limit"},           {0x20, "heat"},          {0x40, "heat (hardware)"},
                 {0x80, "power supply"},         {0x8, "hardware slowdown"}, {0x2, "clock setting"},
                 {0x10, "other cards in sync"},  {0x100, "display clock setting"}};
    std::string text;
    for (const auto& n : names) {
        if (reasons & n.bit) {
            text += text.empty() ? "" : ", ";
            text += n.text;
        }
    }
    return text;
}

std::string Text(const Readings& r) {
    if (r.clock_mhz < 0) {
        return {};
    }
    char part[96];
    std::string text;
    const auto add = [&](int value, int most, const char* before, const char* unit) {
        if (value < 0) {
            return;
        }
        if (most > 0) {
            std::snprintf(part, sizeof(part), "%s%s%d of %d %s", text.empty() ? "" : ", ", before, value, most, unit);
        } else {
            std::snprintf(part, sizeof(part), "%s%s%d %s", text.empty() ? "" : ", ", before, value, unit);
        }
        text += part;
    };
    add(r.clock_mhz, r.clock_max_mhz, "clock ", "MHz");
    add(r.memory_mhz, r.memory_max_mhz, "memory ", "MHz");
    add(r.load_percent, -1, "load ", "%");
    add(r.power_w, r.power_limit_w, "", "W");
    add(r.temperature_c, -1, "", "C");
    const std::string held = ReasonsText(r.reasons);
    return held.empty() ? text : text + "; held back by: " + held;
}

Readings Read(const std::string& vulkan_device) {
    static const Nvml nvml{vulkan_device}; // the game keeps one card for its whole run
    Readings r;
    if (!nvml.device) {
        return r;
    }
    unsigned v = 0, two[2] = {};
    const auto take = [&v](int result, int divisor = 1) { return result == 0 ? static_cast<int>(v / divisor) : -1; };
    if (nvml.clock) {
        r.clock_mhz = take(nvml.clock(nvml.device, GraphicsClock, &v));
        r.memory_mhz = take(nvml.clock(nvml.device, MemoryClock, &v));
    }
    if (nvml.max_clock) {
        r.clock_max_mhz = take(nvml.max_clock(nvml.device, GraphicsClock, &v));
        r.memory_max_mhz = take(nvml.max_clock(nvml.device, MemoryClock, &v));
    }
    if (nvml.load && nvml.load(nvml.device, two) == 0) {
        r.load_percent = static_cast<int>(two[0]);
    }
    if (nvml.power) {
        r.power_w = take(nvml.power(nvml.device, &v), 1000);
    }
    if (nvml.limit) {
        r.power_limit_w = take(nvml.limit(nvml.device, &v), 1000);
    }
    if (nvml.temperature) {
        r.temperature_c = take(nvml.temperature(nvml.device, CardSensor, &v));
    }
    unsigned long long bits = 0;
    if (nvml.reasons && nvml.reasons(nvml.device, &bits) == 0) {
        r.reasons = static_cast<long long>(bits);
    }
    return r;
}

} // namespace Gow3CardState
