// GOW3_POKE=<entry>[,<entry>...]: values the runtime keeps set in guest memory, rewritten every 250 ms.
//
// An entry is <offset>[=<value>] (hex image offset; the value is 1 when it is left out) or *<offset>+<add>[=<value>]
// (the value lives <add> bytes past the pointer stored at <offset>) or @<row>[=<value>] (the value a row of The Last of
// Us' debug menus changes, runtime_tlou_settings.cpp). A value of one or two hex digits is one byte; a
// longer one (the launcher always writes eight digits) is a 32-bit little-endian word, for example the bits of a float
// such as a clock multiplier. Reads and
// writes go through Read/WriteProcessMemory, so an address that is not mapped (yet) is skipped, and a value is only
// written when it differs. The launcher builds the list (launcher-qt/native/runtime_env.cpp).
//
// GOW3_LIVE_POKE=<name>:<entry>[,<entry>...][;<name>:...]: switches the player turns on and off while the game runs.
// The launcher's live settings file (UNCHARTED_VOICE_SETTINGS, rewritten whenever a setting changes; its time and size
// looked at every 250 ms) says "<name>=1" while one is on: its entries are then held like GOW3_POKE's. When the switch
// goes off, each entry is written back once: with the value its "=<value>/<off>" form gives (for game data that the
// game sets only after start-up, such as a flag or the clock multiplier), else with the value the game had before the
// first write (code). Switches that go off are handled before those that go on, so two switches on the same address
// (the game speeds) hand over cleanly.
// The launcher's cheats and game speeds are live switches as well ("cheat_<name>", "game_speed_<value>"). In a game
// started with multiplayer (Uncharted 3's multiplayer image, or Uncharted 2's multiplayer, set) they are held only
// while the file also carries the cheat password's key (switch_allowed); the launcher starts a game in which one is on
// without it with the campaign only.
#include "pokes.h"
#include "../../launcher-qt/native/cheat_lock.h"   // the cheat password's key (shared with the launcher)

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#endif

namespace pokes {

std::vector<Poke> parse(const char *text) {
    std::vector<Poke> list;
    const char *p = text ? text : "";
    while (*p) {
        Poke k;
        char *end = nullptr;
        if (*p == '*') {
            k.deref = true;
            ++p;
        }
        if (*p == '@') {
            const char *name = ++p;
            while (*p && *p != '=' && *p != ',') ++p;
            k.row.assign(name, p);
        } else {
            k.offset = std::strtoull(p, &end, 16);
            p = end;
        }
        if (k.deref && *p == '+') {
            k.add = std::strtoull(p + 1, &end, 16);
            p = end;
        }
        if (*p == '=') {
            k.value = static_cast<uint32_t>(std::strtoul(p + 1, &end, 16));
            k.width = end - (p + 1) > 2 ? 4 : 1;
            if (k.width == 1) k.value &= 0xff;
            p = end;
            if (*p == '/') {   // the value a live switch writes when it goes off
                k.has_off = true;
                k.off = static_cast<uint32_t>(std::strtoul(p + 1, &end, 16));
                if (k.width == 1) k.off &= 0xff;
                p = end;
            }
        }
        list.push_back(k);
        while (*p && *p != ',') ++p;
        if (*p == ',') ++p;
    }
    return list;
}

namespace {

unsigned char *base;
std::vector<Poke> held;

// Reads / writes size bytes of this process's own memory at address; false (nothing done) where it is not mapped.
// Windows: Read/WriteProcessMemory on the own process. Linux: /proc/self/mem, which likewise skips unmapped pages
// (EIO) and writes through a read-only page as WriteProcessMemory does.
#ifdef _WIN32
bool safe_read(uintptr_t address, void *out, size_t size) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), out, size, &got) && got == size;
}
void safe_write(uintptr_t address, const void *data, size_t size) {
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(address), data, size, nullptr);
}
#elif defined(__APPLE__)
// macOS: Mach reads and writes of the own task; a write to a read-only page makes it writable for that write and puts
// its protection back, as WriteProcessMemory does
bool safe_read(uintptr_t address, void *out, size_t size) {
    mach_vm_size_t got = 0;
    return mach_vm_read_overwrite(mach_task_self(), address, size, reinterpret_cast<mach_vm_address_t>(out), &got) ==
               KERN_SUCCESS && got == size;
}
void safe_write(uintptr_t address, const void *data, size_t size) {
    mach_vm_address_t region = address;
    mach_vm_size_t region_size = 0;
    vm_region_basic_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    if (mach_vm_region(mach_task_self(), &region, &region_size, VM_REGION_BASIC_INFO_64,
                       reinterpret_cast<vm_region_info_t>(&info), &count, &object) != KERN_SUCCESS || region > address)
        return;   // not mapped
    const mach_vm_address_t page = address & ~mach_vm_address_t(vm_page_size - 1);
    const mach_vm_size_t span = ((address + size + vm_page_size - 1) & ~mach_vm_address_t(vm_page_size - 1)) - page;
    const bool writable = info.protection & VM_PROT_WRITE;
    if (!writable && mach_vm_protect(mach_task_self(), page, span, false, info.protection | VM_PROT_WRITE | VM_PROT_COPY) !=
                         KERN_SUCCESS)
        return;
    std::memcpy(reinterpret_cast<void *>(address), data, size);
    if (!writable) mach_vm_protect(mach_task_self(), page, span, false, info.protection);
}
#else
int self_memory() {
    static const int fd = open("/proc/self/mem", O_RDWR | O_CLOEXEC);
    return fd;
}
bool safe_read(uintptr_t address, void *out, size_t size) {
    return self_memory() >= 0 && pread(self_memory(), out, size, static_cast<off_t>(address)) == static_cast<ssize_t>(size);
}
void safe_write(uintptr_t address, const void *data, size_t size) {
    if (self_memory() >= 0 && pwrite(self_memory(), data, size, static_cast<off_t>(address)) < 0) {}
}
#endif

// where a poke's value lives now (0 when its pointer is not set or not readable)
uintptr_t where(const Poke &k) {
    if (!k.row.empty()) return row_value ? row_value(k.row) : 0;
    uintptr_t address = reinterpret_cast<uintptr_t>(base) + static_cast<uintptr_t>(k.offset);
    if (!k.deref) return address;
    uint64_t pointer = 0;
    if (!safe_read(address, &pointer, sizeof pointer) || !pointer) return 0;
    return static_cast<uintptr_t>(pointer) + static_cast<uintptr_t>(k.add);
}

// sets the value where it differs; with `before`, the value found there the first time is kept in it
void apply(const Poke &k, uint32_t *before = nullptr, bool *have_before = nullptr) {
    const uintptr_t address = where(k);
    uint32_t current = 0;
    if (!address || !safe_read(address, &current, k.width)) return;
    if (before && !*have_before) {
        *before = current;
        *have_before = true;
    }
    if (std::memcmp(&current, &k.value, k.width) != 0) safe_write(address, &k.value, k.width);
}

// a switch of GOW3_LIVE_POKE: its name in the settings file, its entries, the game's values from before
struct Live {
    std::string name;
    std::vector<Poke> entries;
    std::vector<uint32_t> before;
    std::vector<bool> have_before;
    bool on = false;
};
std::vector<Live> live;

std::vector<Live> parse_live(const char *text) {
    std::vector<Live> list;
    std::string all = text ? text : "";
    size_t start = 0;
    while (start < all.size()) {
        size_t end = all.find(';', start);
        if (end == std::string::npos) end = all.size();
        const std::string part = all.substr(start, end - start);
        const size_t colon = part.find(':');
        if (colon != std::string::npos && colon > 0) {
            Live s;
            s.name = part.substr(0, colon);
            s.entries = parse(part.c_str() + colon + 1);
            s.before.assign(s.entries.size(), 0);
            s.have_before.assign(s.entries.size(), false);
            if (!s.entries.empty()) list.push_back(std::move(s));
        }
        start = end + 1;
    }
    return list;
}


// the text after "<name>=" among the settings file's lines ("" when it has none)
std::string value_of(const std::string &text, const std::string &name) {
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.compare(0, name.size() + 1, name + "=") == 0) return line.substr(name.size() + 1);
        at = end + 1;
    }
    return "";
}

// "<name>=1" (or "on" / "true") among the settings file's lines
bool switched_on(const std::string &text, const std::string &name) {
    const std::string v = value_of(text, name);
    return v == "1" || v == "on" || v == "true";
}

// a game with multiplayer: the launcher set Uncharted 3's multiplayer image, Uncharted 2's multiplayer or The Last of Us' online play
bool multiplayer_run() {
    const char *u3 = std::getenv("UNCHARTED_U3MP_IMAGE"), *u2 = std::getenv("UNCHARTED_U2MP"), *tlou = std::getenv("UNCHARTED_TLOU_RELAY");
    return (u3 && *u3) || (u2 && std::strcmp(u2, "1") == 0) || (tlou && *tlou);
}

}  // namespace

uintptr_t (*row_value)(const std::string &name);
bool read_memory(uintptr_t address, void *out, size_t size) { return safe_read(address, out, size); }

bool switch_allowed(const std::string &name, const std::string &text, bool multiplayer) {
    const bool locked = name.compare(0, 6, "cheat_") == 0 || name.compare(0, 11, "game_speed_") == 0;
    return !locked || !multiplayer || cheat_lock::key_valid(value_of(text, "cheat_key"));
}

namespace {

// The live settings file (UNCHARTED_VOICE_SETTINGS; the path in the system's own form), read again when its time or
// size changed. changed() is true with the text when that differs from the last complete text (its last line "end").
struct LiveFile {
    std::filesystem::path path;
    bool stamped = false;
    std::filesystem::file_time_type time{};
    uintmax_t size = 0;
    std::string last;

    LiveFile() {
#ifdef _WIN32
        const wchar_t *v = _wgetenv(L"UNCHARTED_VOICE_SETTINGS");
#else
        const char *v = std::getenv("UNCHARTED_VOICE_SETTINGS");
#endif
        if (v && *v) path = v;
    }
    bool changed(std::string &text) {
        if (path.empty()) return false;
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(path, ec);
        if (ec) return false;
        const uintmax_t s = std::filesystem::file_size(path, ec);
        if (ec || (stamped && t == time && s == size)) return false;
        std::ifstream in(path, std::ios::binary);
        std::string read((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (read.find("\nend") == std::string::npos) return false;   // still being written: looked at again next time
        stamped = true;
        time = t;
        size = s;
        if (read == last) return false;
        last = text = read;
        return true;
    }
};

void hold() {
    LiveFile settings;
    const bool multiplayer = multiplayer_run();
    for (;;) {
        for (const Poke &k : held) apply(k);
        std::string text;
        if (!live.empty() && settings.changed(text))
            for (const bool pass_on : {false, true})   // the switches that go off first, then those that go on
                for (Live &s : live) {
                    bool on = switched_on(text, s.name);
                    if (on && !switch_allowed(s.name, text, multiplayer)) {
                        on = false;
                        if (pass_on) {
                            std::printf("Runtime: %s refused: a game with multiplayer needs the cheat password\n",
                                        s.name.c_str());
                            std::fflush(stdout);
                        }
                    }
                    if (on == s.on || on != pass_on) continue;
                    s.on = on;
                    if (!on)   // the game's values back, once
                        for (size_t i = 0; i < s.entries.size(); ++i) {
                            Poke back = s.entries[i];
                            if (back.has_off) back.value = back.off;
                            else if (s.have_before[i]) back.value = s.before[i];
                            else continue;
                            apply(back);
                            s.have_before[i] = false;
                        }
                    std::printf("Runtime: %s %s while the game runs\n", s.name.c_str(), on ? "on" : "off");
                    std::fflush(stdout);
                }
        for (Live &s : live)
            if (s.on)
                for (size_t i = 0; i < s.entries.size(); ++i) {
                    uint32_t before = s.before[i];
                    bool have = s.have_before[i];
                    apply(s.entries[i], &before, &have);
                    s.before[i] = before;
                    s.have_before[i] = have;
                }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

}  // namespace

}  // namespace pokes

extern "C" void pokes_start(unsigned char *image) {
    const char *env = std::getenv("GOW3_POKE"), *live = std::getenv("GOW3_LIVE_POKE");
    if (!image || ((!env || !*env) && (!live || !*live))) return;
    pokes::base = image;
    pokes::held = pokes::parse(env);
    pokes::live = pokes::parse_live(live);
    if (!pokes::held.empty()) std::printf("Runtime: %zu memory switches kept set (GOW3_POKE: %s)\n", pokes::held.size(), env);
    if (!pokes::live.empty()) std::printf("Runtime: %zu switches that change while the game runs (GOW3_LIVE_POKE: %s)\n",
                                          pokes::live.size(), live);
    std::fflush(stdout);
    std::thread(pokes::hold).detach();
}
