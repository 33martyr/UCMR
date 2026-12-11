// Ten Uncharted 3 game fixes of src/u3fix (throw_tilt, recoil_rate, tie_team, netevent_align, probe_guard, spider_pairs,
// weapon_ik_guard, spawn_text, phase_rate, aim_assist) on a stand-in image: each fix's byte runs are put at the image
// offsets they have in the game. Checks that every fix changes exactly its bytes, changes nothing when a run is missing,
// doubled or its switch is 0, and, where the fix has stubs, runs them on small stand-in functions. Also the pure rules:
// the recoil follow fraction and hold, the UTF-8 cut of the spawn prompt, the net spider pairs and the PhaseSnapshot
// slots over whole simulated seconds. And the level table updater (level_defs.cpp): offered only with all its bytes.
// And the skeleton retarget watcher (retarget_mode.cpp): the multiplayer switch at a net game's start and end, kept
// while the net game runs.
#include "u3fix/u3fix.h"
#include "u3fix/u3fix_hook.h"
#include "../gpu/shim/gow3_aim_device.h"
#include "../gpu/shim/gow3_netgame.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace {

constexpr uint64_t kSize = 0x1e00000;   // past the script module loader's settings pointer 0x1da6958 (module_size.cpp)
unsigned char *g_img = nullptr;
std::vector<unsigned char> g_before;

using Bytes = std::vector<unsigned char>;

void put(uint64_t at, const Bytes &b) { std::memcpy(g_img + at, b.data(), b.size()); }

struct Asm {
    uint64_t at;
    void put(std::initializer_list<unsigned char> b) { for (unsigned char c : b) g_img[at++] = c; }
    void rel32(uint64_t target) {   // the displacement of an instruction that ends after these 4 bytes
        const int32_t d = static_cast<int32_t>(static_cast<int64_t>(target) - static_cast<int64_t>(at + 4));
        std::memcpy(g_img + at, &d, 4);
        at += 4;
    }
    void imm64(uint64_t v) { std::memcpy(g_img + at, &v, 8); at += 8; }
};

void set_switch(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

// the image offsets where the stand-in code and data go (no run of any fix is there)
constexpr uint64_t kCode = 0x1000, kData = 0x3000;

// ---- the runs of each fix, at their image offsets in the game ----
struct Run {
    uint64_t at;
    Bytes bytes;
    bool pattern;   // searched for (must be unique); otherwise a run the fix checks in place
};

const Bytes kAim = {0x83, 0xbc, 0x81, 0x2c, 0x52, 0x00, 0x00, 0x00, 0x0f, 0x84, 0xfa, 0x01, 0x00, 0x00};
const Bytes kSecond = {0x83, 0xbc, 0x81, 0x2c, 0x52, 0x00, 0x00, 0x00, 0x74, 0x36};

const Bytes kTie = {0x44, 0x89, 0xe8, 0x48, 0x69, 0xc0, 0x30, 0x01, 0x00, 0x00,
                    0x0f, 0xbf, 0x84, 0x03, 0x1a, 0x5c, 0x00, 0x00};

// aim assist: the reticle poll (its call at +9 goes to the reader), the reader's start, the option test (+15)
constexpr uint64_t kAimPoll = 0x92b92d, kAimReader = 0xe3a8e0, kAimOption = 0x92c398;
constexpr uint64_t kAimTest = kAimOption + 15, kAimBack = kAimTest + 11, kAimSkip = 0x92c5a1;
const Bytes kAimPollSite = {0x48, 0x8d, 0x3d, 0x9c, 0xb2, 0xf9, 0x00, 0x31, 0xf6, 0xe8, 0xa5, 0xef, 0x50, 0x00};
const Bytes kAimReaderStart = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48,
                               0x83, 0xec, 0x18, 0x48, 0x89, 0xfb, 0x4c, 0x8b, 0x63, 0x28, 0x4d, 0x85, 0xe4, 0x78};
const Bytes kAimOptionSite = {0x49, 0x63, 0x4d, 0x30, 0x48, 0xc1, 0xe1, 0x06, 0x48, 0x8d, 0x15, 0xf9, 0xd3,
                              0xec, 0x00, 0x80, 0x7c, 0x0a, 0x3d, 0x00, 0x0f, 0x85, 0xef, 0x01, 0x00, 0x00};

const uint64_t kAlignAt[5] = {0x6be564, 0x6c01cf, 0x6c58aa, 0x6c5c7f, 0x6c5d5d};
const Bytes kAlign[5] = {
    {0xbf, 0x90, 0x00, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x1d, 0x04, 0x6e, 0x00},
    {0xbf, 0x90, 0x00, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0xb2, 0xe7, 0x6d, 0x00},
    {0xbf, 0x90, 0x00, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0xd7, 0x90, 0x6d, 0x00},
    {0xbf, 0x00, 0x01, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x02, 0x8d, 0x6d, 0x00},
    {0xbf, 0xc0, 0x00, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x24, 0x8c, 0x6d, 0x00},
};
const Bytes kAllocator = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                          0x55, 0x41, 0x54, 0x53, 0x50, 0x41, 0x89, 0xd6};

constexpr uint64_t kProbe = 0x10b3b78, kProbeExit = 0x10b3bf3;
const Bytes kProbeSite = {0x48, 0x8b, 0xbb, 0x48, 0x01, 0x00, 0x00, 0x48, 0x8b,
                          0x07, 0x4c, 0x8d, 0x83, 0xf8, 0x02, 0x00, 0x00};
const Bytes kProbeExitBytes = {0x49, 0x8b, 0x06, 0x48, 0x3b, 0x84, 0x24, 0xb8, 0x01, 0x00, 0x00,
                               0x75, 0x09, 0x48, 0x8d, 0x65, 0xf0, 0x5b, 0x41, 0x5e, 0x5d, 0xc3};

constexpr uint64_t kSpider = 0xc92697;
const Bytes kSpiderSite = {0x39, 0xc3, 0x7c, 0x85, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};
const Bytes kSpiderEntry = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0x49, 0x89, 0xff, 0x65, 0x48, 0x8b};
const Bytes kSpiderSize = {0xbe, 0x90, 0xb8, 0x00, 0x00};

constexpr uint64_t kIk = 0xfe242e, kIkExit = 0xfe3823;
const Bytes kIkSite = {0x74, 0x59, 0x48, 0x8b, 0x05, 0x81, 0x03, 0xc1, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x4b};
const Bytes kIkExitBytes = {0x48, 0x8d, 0x05, 0xfe, 0x38, 0x70, 0x00, 0x48, 0x8b, 0x00, 0x48, 0x3b,
                            0x45, 0xd0, 0x75, 0x12, 0x48, 0x81, 0xc4, 0x68, 0x02, 0x00, 0x00, 0x5b,
                            0x41, 0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};

constexpr uint64_t kFormat = 0x70251a, kCopy = 0x7025dc, kSprintf = 0x139d090, kStrncpy = 0x139c740,
                   kSnprintf = 0x139cab0;
const Bytes kFormatSite = {0x48, 0x8d, 0x7d, 0x90, 0x31, 0xc0, 0x4c, 0x89, 0xe6,
                           0x4c, 0x89, 0xfa, 0xe8, 0x65, 0xab, 0xc9, 0x00};
const Bytes kCopySite = {0x48, 0x8d, 0xbb, 0xf0, 0x25, 0x00, 0x00, 0x48, 0x8d, 0x75, 0x90,
                         0xba, 0x80, 0x00, 0x00, 0x00, 0xe8, 0x4f, 0xa1, 0xc9, 0x00};

constexpr uint64_t kPhase = 0x6a5915;
const Bytes kPhaseSite = {0x44, 0x3b, 0x7b, 0x50, 0x7c, 0x10, 0xc5, 0xfa, 0xc2, 0xca, 0x00,
                          0xc5, 0xf9, 0x7e, 0xc8, 0x83, 0xe0, 0x01, 0x84, 0xc0, 0x74, 0x0b,
                          0x80, 0x7b, 0x5c, 0x00, 0x75, 0x05, 0x39, 0x73, 0x58, 0x74, 0x6c};

constexpr uint64_t kFollowA = 0x928f38, kFollowB = 0x928de5, kShot = 0x928ace, kNoShot = 0x928e50,
                   kReturn1 = 0x928e9b, kReturn2 = 0x928f05, kClockLea = 0x928e8a, kClockGlobal = kData;

// the import stubs of the spawn prompt: jmp [rip], the address after it
Bytes import_stub(const void *to) {
    Bytes b = {0xff, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const uint64_t a = reinterpret_cast<uint64_t>(to);
    std::memcpy(b.data() + 6, &a, 8);
    return b;
}

// the prompt function's own snprintf call, 0x34 bytes before the format run: mov rdi,r12; call target
constexpr uint64_t kOwnSnprintf = kFormat - 0x34;
Bytes own_snprintf_call(uint64_t target) {
    Bytes b = {0x4c, 0x89, 0xe7, 0xe8, 0, 0, 0, 0};
    const int32_t rel = static_cast<int32_t>(static_cast<int64_t>(target) - static_cast<int64_t>(kOwnSnprintf + 8));
    std::memcpy(b.data() + 4, &rel, 4);
    return b;
}

bool g_sprintf_called = false, g_strncpy_called = false;
__attribute__((sysv_abi)) int fake_sprintf(char *, const char *, const char *) {
    g_sprintf_called = true;
    return 0;
}
__attribute__((sysv_abi)) int fake_snprintf(char *buffer, uint64_t size, const char *format, const char *name) {
    return std::snprintf(buffer, size, format, name);
}
__attribute__((sysv_abi)) char *fake_strncpy(char *to, const char *from, uint64_t count) {
    g_strncpy_called = true;
    return std::strncpy(to, from, count);
}

std::vector<Run> runs_of(const std::string &fix) {
    if (fix == "throw") return {{0x5180e9, kAim, true}, {0xa130ae, kSecond, true}};
    if (fix == "tie") return {{0x77a948, kTie, true}};
    if (fix == "align") {
        std::vector<Run> r;
        for (int i = 0; i < 5; i++) r.push_back({kAlignAt[i], kAlign[i], true});
        r.push_back({0xd9e990, kAllocator, false});
        return r;
    }
    if (fix == "probe") return {{kProbe, kProbeSite, true}, {kProbeExit, kProbeExitBytes, false}};
    if (fix == "spider")
        return {{kSpider, kSpiderSite, true}, {kSpider - 0x137, kSpiderEntry, false}, {kSpider - 0x3e, kSpiderSize, false}};
    if (fix == "ik") return {{kIk, kIkSite, true}, {kIkExit, kIkExitBytes, false}};
    if (fix == "spawn")
        return {{kFormat, kFormatSite, true},
                {kOwnSnprintf, own_snprintf_call(kSnprintf), false},
                {kCopy, kCopySite, true},
                {kSprintf, import_stub(reinterpret_cast<const void *>(&fake_sprintf)), false},
                {kStrncpy, import_stub(reinterpret_cast<const void *>(&fake_strncpy)), false},
                {kSnprintf, import_stub(reinterpret_cast<const void *>(&fake_snprintf)), false}};
    if (fix == "phase")
        return {{kPhase, kPhaseSite, true},
                {kPhase - 0x1a4, {0x44, 0x8b, 0xba, 0x14, 0x02, 0x00, 0x00}, false},
                {kPhase + 0x7c, {0x41, 0x83, 0xc7, 0x5a}, false}};
    if (fix == "recoil") {
        Bytes lea = {0x48, 0x8d, 0x05, 0, 0, 0, 0};
        const int32_t d = static_cast<int32_t>(static_cast<int64_t>(kClockGlobal) - static_cast<int64_t>(kClockLea + 7));
        std::memcpy(lea.data() + 3, &d, 4);
        return {{kFollowA,
                 {0xc5, 0xfa, 0x58, 0xc1, 0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x18, 0xc5, 0xfa,
                  0x5c, 0xd1, 0xc4, 0xc1, 0x7a, 0x10, 0x46, 0x14, 0xc5, 0xf8, 0x2e, 0xe0},
                 true},
                {kFollowB,
                 {0xc4, 0xc1, 0x7a, 0x10, 0x57, 0x14, 0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x18, 0xc5,
                  0xea, 0x5c, 0xd9, 0xc4, 0xc1, 0x7a, 0x10, 0x56, 0x14, 0xc5, 0xf8, 0x2e, 0xc2},
                 true},
                {kShot, {0xc5, 0xf2, 0x59, 0xc0, 0xc4, 0xc1, 0x7a, 0x11, 0x47, 0x14, 0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x20}, true},
                {kNoShot,
                 {0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x04, 0xc4, 0xc1, 0x7a, 0x10, 0x47, 0x14, 0xc5, 0xf2, 0x59, 0xd1, 0xc5, 0xfa,
                  0x59, 0xd8},
                 true},
                {kReturn1, {0xc4, 0xc1, 0x7a, 0x10, 0x5e, 0x18, 0xc5, 0xe2, 0x59, 0x58, 0x14, 0xc5, 0xea, 0x5c, 0xdb}, true},
                {kReturn2, {0xc4, 0xc1, 0x7a, 0x10, 0x56, 0x1c, 0xc5, 0xea, 0x59, 0x50, 0x14, 0xc5, 0xf2, 0x5c, 0xd2}, true},
                {kClockLea, lea, false}};
    }
    if (fix == "aim")
        return {{kAimPoll, kAimPollSite, true}, {kAimReader, kAimReaderStart, true}, {kAimOption, kAimOptionSite, true}};
    assert(false);
    return {};
}

using Install = bool (*)(unsigned char *, uint64_t);
struct Fix {
    const char *name;
    const char *env;
    Install install;
};
const Fix kFixes[] = {
    {"throw", "UNCHARTED_U3_THROW_TILT", u3fix::install_throw_tilt},
    {"recoil", "UNCHARTED_U3_RECOIL_RATE", u3fix::install_recoil_rate},
    {"tie", "UNCHARTED_U3_TIE_TEAM", u3fix::install_tie_team},
    {"align", "UNCHARTED_U3_NETEVENT_ALIGN", u3fix::install_netevent_align},
    {"probe", "UNCHARTED_U3_PROBE_GUARD", u3fix::install_probe_guard},
    {"spider", "UNCHARTED_U3_SPIDER_PAIRS", u3fix::install_spider_pairs},
    {"ik", "UNCHARTED_U3_WEAPON_IK_GUARD", u3fix::install_weapon_ik_guard},
    {"spawn", "UNCHARTED_U3_SPAWN_TEXT", u3fix::install_spawn_text},
    {"phase", "UNCHARTED_U3_PHASE_RATE", u3fix::install_phase_rate},
    {"aim", "UNCHARTED_U3_AIM_ASSIST", u3fix::install_aim_assist},
};

// a fresh image with the fix's runs (the run `skip` left out, the run `twice` also put a second time far away)
void build(const std::vector<Run> &runs, int skip = -1, int twice = -1) {
    std::memset(g_img, 0xcc, kSize);
    for (int i = 0; i < static_cast<int>(runs.size()); i++) {
        if (i == skip) continue;
        put(runs[i].at, runs[i].bytes);
        if (i == twice) put(0x1700000, runs[i].bytes);
    }
    g_before.assign(g_img, g_img + kSize);
}

std::vector<uint64_t> changed() {
    std::vector<uint64_t> at;
    for (uint64_t i = 0; i < kSize; i++)
        if (g_img[i] != g_before[i]) at.push_back(i);
    return at;
}

// every fix: all runs -> installs; any run missing, a pattern doubled or the switch at 0 -> the image is unchanged
void all_or_nothing() {
    for (const Fix &f : kFixes) {
        const std::vector<Run> runs = runs_of(f.name);
        build(runs);
        assert(f.install(g_img, kSize));
        assert(!changed().empty());
        for (int i = 0; i < static_cast<int>(runs.size()); i++) {
            build(runs, i);
            assert(!f.install(g_img, kSize) && changed().empty());
            if (!runs[i].pattern) continue;
            build(runs, -1, i);
            assert(!f.install(g_img, kSize) && changed().empty());
        }
        set_switch(f.env, "0");
        build(runs);
        assert(!f.install(g_img, kSize) && changed().empty());
        set_switch(f.env, nullptr);
    }
    std::puts("all or nothing: ok");
}

// ---- the byte changes ----
void byte_patches() {
    build(runs_of("throw"));
    assert(u3fix::install_throw_tilt(g_img, kSize));
    assert((changed() == std::vector<uint64_t>{0x5180f1, 0x5180f2, 0xa130b6}));
    assert(g_img[0x5180f1] == 0x90 && g_img[0x5180f2] == 0xe9 && g_img[0xa130b6] == 0xeb);
    assert(std::memcmp(g_img + 0x5180f3, kAim.data() + 10, 4) == 0);   // the same displacement

    build(runs_of("tie"));
    assert(u3fix::install_tie_team(g_img, kSize));
    assert((changed() == std::vector<uint64_t>{0x77a948, 0x77a949, 0x77a94a}));
    assert(g_img[0x77a948] == 0x49 && g_img[0x77a949] == 0x63 && g_img[0x77a94a] == 0xc5);

    build(runs_of("align"));
    assert(u3fix::install_netevent_align(g_img, kSize));
    std::vector<uint64_t> want;
    for (uint64_t at : kAlignAt) want.push_back(at + 6);
    assert(changed() == want);
    for (uint64_t at : kAlignAt) assert(g_img[at + 6] == 0x10);
    build(runs_of("align"));
    g_img[0xd9e990] = 0x90;   // the calls do not reach the allocator
    g_before.assign(g_img, g_img + kSize);
    assert(!u3fix::install_netevent_align(g_img, kSize) && changed().empty());
    std::puts("byte patches: ok");
}

// ---- the stubs, run on stand-in functions ----
template <typename F> F fn(uint64_t at) { return reinterpret_cast<F>(g_img + at); }

void probe_guard_runs() {
    build(runs_of("probe"));
    assert(u3fix::install_probe_guard(g_img, kSize));
    assert(g_img[kProbe] == 0xe9 && g_img[kProbe + 5] == 0x90 && g_img[kProbe + 9] == 0x90);
    // after the site's lea: mov [rbx+0x10],rax; jmp exit
    Asm a{kProbe + 17};
    a.put({0x48, 0x89, 0x43, 0x10, 0xe9});
    a.rel32(kProbeExit);
    // the frame the exit unwinds: push rbp; mov rbp,rsp; push r14; push rbx; and rsp,-32; sub rsp,0x1c0;
    // r14 = the stack guard, its value at [rsp+0x1b8]; rbx = the object; jmp site
    a = Asm{kCode};
    a.put({0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x83, 0xe4, 0xe0, 0x48, 0x81, 0xec, 0xc0, 0x01, 0x00, 0x00});
    a.put({0x49, 0xbe});
    a.imm64(reinterpret_cast<uint64_t>(g_img + kData + 0x800));
    a.put({0x49, 0x8b, 0x06, 0x48, 0x89, 0x84, 0x24, 0xb8, 0x01, 0x00, 0x00, 0x48, 0x89, 0xfb, 0xe9});
    a.rel32(kProbe);
    const uint64_t guard = 0x5eed5eed5eedull;
    std::memcpy(g_img + kData + 0x800, &guard, 8);
    using Probe = void(__attribute__((sysv_abi)) *)(unsigned char *);
    alignas(16) unsigned char object[0x400] = {}, part[16] = {};
    const uint64_t vtable = reinterpret_cast<uint64_t>(g_img + 0x123450), marker = 0x1234;
    std::memcpy(object, &vtable, 8);
    std::memcpy(part, &marker, 8);
    const uint64_t skips = u3fix::probe_skips();
    fn<Probe>(kCode)(object);   // no part: through the exit, nothing loaded, counted
    uint64_t seen;
    std::memcpy(&seen, object + 0x10, 8);
    assert(seen == 0 && u3fix::probe_skips() == skips + 1);
    // 65 more classes without a part: the class list holds 64 (the ones past it are not printed, which this test
    // cannot see), but every skip is counted
    for (uint64_t i = 1; i <= 65; i++) {
        const uint64_t other = vtable + 0x100 * i;
        std::memcpy(object, &other, 8);
        fn<Probe>(kCode)(object);
    }
    assert(u3fix::probe_skips() == skips + 66);
    std::memcpy(object, &vtable, 8);
    const unsigned char *p = part;
    std::memcpy(object + 0x148, &p, 8);
    fn<Probe>(kCode)(object);   // a part: rax = its first word, as before, not counted
    std::memcpy(&seen, object + 0x10, 8);
    assert(seen == marker && u3fix::probe_skips() == skips + 66);
    std::puts("probe guard: ok");
}

void spider_pairs_runs() {
    // the fill on its own: 0 groups -> nothing, 1 -> one pair, 2 and 3 -> two pairs
    for (int32_t groups = 0; groups <= 3; groups++) {
        unsigned char self[0x360];
        std::memset(self, 0xee, sizeof self);
        const uint64_t settings = 0x5e77, g0 = 0x6a0, g1 = 0x6a1;
        std::memcpy(self + 0x328, &settings, 8);
        std::memcpy(self + 0x330, &g0, 8);
        std::memcpy(self + 0x338, &g1, 8);
        unsigned char before[0x360];
        std::memcpy(before, self, sizeof self);
        u3fix::fill_spider_pairs(self, groups);
        const int pairs = groups < 2 ? groups : 2;
        for (int i = 0; i < 2; i++) {
            uint64_t group, set;
            std::memcpy(&group, self + 0x340 + 0x10 * i, 8);
            std::memcpy(&set, self + 0x348 + 0x10 * i, 8);
            if (i < pairs) assert(group == (i ? g1 : g0) && set == settings);
            else assert(std::memcmp(self + 0x340 + 0x10 * i, before + 0x340 + 0x10 * i, 16) == 0);
        }
        assert(std::memcmp(self, before, 0x340) == 0);
    }
    // through the stub: the init's prologue, r15 = the manager, ebx = groups made, eax = 0x55aa, then its epilogue
    build(runs_of("spider"));
    assert(u3fix::install_spider_pairs(g_img, kSize));
    Asm a{kCode};
    a.put({0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0x49, 0x89, 0xff, 0x89, 0xf3});
    a.put({0xb8, 0xaa, 0x55, 0x00, 0x00, 0xe9});
    a.rel32(kSpider + 4);
    using Init = uint64_t(__attribute__((sysv_abi)) *)(unsigned char *, int32_t);
    unsigned char self[0x360] = {};
    const uint64_t settings = 0x5e77, g0 = 0x6a0, g1 = 0x6a1;
    std::memcpy(self + 0x328, &settings, 8);
    std::memcpy(self + 0x330, &g0, 8);
    std::memcpy(self + 0x338, &g1, 8);
    assert((fn<Init>(kCode)(self, 2) & 0xffffffff) == 0x55aa);   // rax kept
    uint64_t v;
    std::memcpy(&v, self + 0x350, 8);
    assert(v == g1);
    std::memcpy(&v, self + 0x358, 8);
    assert(v == settings);
    std::puts("spider pairs: ok");
}

void weapon_ik_runs() {
    build(runs_of("ik"));
    assert(u3fix::install_weapon_ik_guard(g_img, kSize));
    assert(g_img[kIk] == 0x74 && g_img[kIk + 2] == 0xe9 && g_img[kIk + 7] == 0x90 && g_img[kIk + 8] == 0x90);
    // the solver's frame: push rbp; mov rbp,rsp; push r15..r12, rbx; sub rsp,0x268; the guard at [rbp-0x30];
    // then into the assertion block (the exit checks the guard and unwinds the frame)
    const uint64_t guard_at = kIkExit + 7 + 0x7038fe;
    const uint64_t guard = 0x1c1c1c1c;
    std::memcpy(g_img + guard_at, &guard, 8);
    Asm a{kCode};
    a.put({0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53});
    a.put({0x48, 0x81, 0xec, 0x68, 0x02, 0x00, 0x00, 0x48, 0x8b, 0x05});
    a.rel32(guard_at);
    a.put({0x48, 0x89, 0x45, 0xd0, 0xe9});
    a.rel32(kIk + 2);
    using Solve = void(__attribute__((sysv_abi)) *)();
    const uint64_t skips = u3fix::weapon_ik_skips();
    fn<Solve>(kCode)();
    fn<Solve>(kCode)();
    assert(u3fix::weapon_ik_skips() == skips + 2);
    std::puts("weapon IK guard: ok");
}

void spawn_text_runs() {
    // the UTF-8 cut
    const char *ascii = "abcdefghij";
    assert(u3fix::utf8_prefix(ascii, 10, 4) == 4);
    assert(u3fix::utf8_prefix(ascii, 10, 20) == 10);
    const char three[] = "ab\xe3\x81\x82" "c";   // a 3-byte character at 2..4
    assert(u3fix::utf8_prefix(three, 6, 5) == 5);
    assert(u3fix::utf8_prefix(three, 6, 4) == 2 && u3fix::utf8_prefix(three, 6, 3) == 2);
    const char four[] = "a\xf0\x9f\x98\x80";   // a 4-byte character at 1..4
    assert(u3fix::utf8_prefix(four, 5, 5) == 5);
    assert(u3fix::utf8_prefix(four, 5, 4) == 1 && u3fix::utf8_prefix(four, 5, 2) == 1);
    assert(u3fix::utf8_prefix(three, 5, 5) == 5);   // shorter than the limit: unchanged
    assert(u3fix::utf8_prefix("\xe3\x81", 2, 10) == 0);   // ends inside a character (an earlier cut)

    // the function's own snprintf call reaching another import stub (one that is there): nothing is patched
    build(runs_of("spawn"));
    put(kSnprintf - 0x10, import_stub(reinterpret_cast<const void *>(&fake_snprintf)));
    put(kOwnSnprintf, own_snprintf_call(kSnprintf - 0x10));
    g_before.assign(g_img, g_img + kSize);
    assert(!u3fix::install_spawn_text(g_img, kSize) && changed().empty());
    build(runs_of("spawn"));
    g_img[kOwnSnprintf + 3] = 0xe9;   // not a call
    g_before.assign(g_img, g_img + kSize);
    assert(!u3fix::install_spawn_text(g_img, kSize) && changed().empty());

    build(runs_of("spawn"));
    assert(u3fix::install_spawn_text(g_img, kSize));
    assert((changed().size() <= 8));   // only the two calls' displacements
    assert(g_img[kFormat + 12] == 0xe8 && g_img[kCopy + 16] == 0xe8);   // still calls
    auto target = [](uint64_t call) {
        int32_t rel;
        std::memcpy(&rel, g_img + call + 1, 4);
        return g_img + call + 5 + rel;
    };
    using Format = int(__attribute__((sysv_abi)) *)(char *, const char *, const char *);
    using Copy = char *(__attribute__((sysv_abi)) *)(char *, const char *, uint64_t);
    const Format format = reinterpret_cast<Format>(target(kFormat + 12));
    const Copy copy = reinterpret_cast<Copy>(target(kCopy + 16));
    // a long text of 3-byte characters with a name: 30 * 3 + 2 + 40 = 132 bytes
    std::string text;
    for (int i = 0; i < 30; i++) text += "\xe3\x81\x82";
    text += ": %s";
    const std::string name(40, 'n');
    char stack[64 + 16];
    std::memset(stack, 0x7f, sizeof stack);
    const int n = format(stack, text.c_str(), name.c_str());
    assert(n == 30 * 3 + 2 + 40);
    assert(!g_sprintf_called);
    assert(std::strlen(stack) == 63 && stack[63] == 0 && static_cast<unsigned char>(stack[64]) == 0x7f);   // 21 whole
    char hud[0x80 + 1];
    std::memset(hud, 0x7f, sizeof hud);
    assert(copy(hud, stack, 0x80) == hud);
    assert(!g_strncpy_called);
    // the HUD text: the side text cut to whole characters within 127 bytes: 30 * 3 + 2 + 35 = 127
    assert(std::strlen(hud) == 127 && std::memcmp(hud, text.c_str(), 90) == 0 && hud[127] == 0);
    assert(static_cast<unsigned char>(hud[0x80]) == 0x7f);
    // any other source (or the same one again) goes to the game's strncpy
    char other[0x80];
    assert(copy(other, stack, 0x80) == other && g_strncpy_called);
    assert(std::strcmp(other, stack) == 0);
    // a cut inside a 3-byte character at the HUD limit: 41 characters = 123 bytes, then "xyz" + "\xe3\x81\x82"
    text.clear();
    for (int i = 0; i < 41; i++) text += "\xe3\x81\x82";
    text += "%s";
    format(stack, text.c_str(), "xyz\xe3\x81\x82");
    copy(hud, stack, 0x80);
    assert(std::strlen(hud) == 126 && std::strlen(stack) == 63);
    std::puts("spawn prompt: ok");
}

// PhaseSnapshot: the game's decision around the stub, the stub's own choice run in the image
struct Controller {
    unsigned char bytes[0x80] = {};
    int32_t due() const { int32_t v; std::memcpy(&v, bytes + 0x50, 4); return v; }
    void set_due(int32_t v) { std::memcpy(bytes + 0x50, &v, 4); }
    bool moving() const { return bytes[0x5c] != 0; }
    void set_moving(bool on) { bytes[0x5c] = on; }
};

int64_t slot(int64_t t) { return t >= 0 ? t / 10 : -((-t + 9) / 10); }

void phase_rate_runs() {
    assert(slot(-1) == -1 && slot(9) == 0 && slot(10) == 1 && slot(-10) == -1 && slot(-11) == -2);
    build(runs_of("phase"));
    assert(u3fix::install_phase_rate(g_img, kSize));
    assert(g_img[kPhase + 0x16] == 0xe9 && g_img[kPhase + 0x1b] == 0x90);
    put(kPhase + 0x1c, {0x31, 0xc0, 0xc3});                     // the index test: xor eax,eax; ret
    put(kPhase + 0x21, {0xb8, 0x01, 0x00, 0x00, 0x00, 0xc3});   // send: mov eax,1; ret
    // push rbx; push r15; mov rbx,rdi; mov r15d,esi; call site; pop r15; pop rbx; ret
    Asm a{kCode};
    a.put({0x53, 0x41, 0x57, 0x48, 0x89, 0xfb, 0x41, 0x89, 0xf7, 0xe8});
    a.rel32(kPhase + 0x16);
    a.put({0x41, 0x5f, 0x5b, 0xc3});
    using Decide = int(__attribute__((sysv_abi)) *)(Controller *, int32_t);
    const Decide stub_sends = fn<Decide>(kCode);
    // the stub alone: the flag clear never sends; set, it sends unless the last send (due - 90) is in now's slot
    Controller c;
    c.set_due(90 + 25);   // last send at 25 (slot 2)
    assert(stub_sends(&c, 26) == 0);
    c.set_moving(true);
    assert(stub_sends(&c, 26) == 0 && stub_sends(&c, 29) == 0 && stub_sends(&c, 30) == 1 && stub_sends(&c, 19) == 1);
    c.set_due(90 - 5);    // last send at -5 (slot -1)
    assert(stub_sends(&c, -1) == 0 && stub_sends(&c, -10) == 0 && stub_sends(&c, -11) == 1 && stub_sends(&c, 0) == 1);

    // 10 s of a moving object (it stops after 9 s) at each frame rate, ticks of the 300 Hz clock rounded per frame
    for (int fps : {20, 30, 31, 45, 59, 60, 144, 240}) {
        Controller ctl;
        float last_phase = -1.0f;
        int sends_moving = 0;
        int64_t last_slot = INT64_MIN, stop_tick = -1, final_sent = -1;
        const int frames = 10 * fps;
        for (int i = 0; i < frames; i++) {
            const int32_t now = static_cast<int32_t>(std::llround(i * 300.0 / fps));
            const bool moving_now = now < 9 * 300;
            const float phase = moving_now ? static_cast<float>(i) : static_cast<float>(-2);
            if (!moving_now && stop_tick < 0) stop_tick = now;
            bool send = false;
            if (now >= ctl.due() && phase != last_phase) send = true;
            else send = stub_sends(&ctl, now) != 0;   // the index never changes here
            if (send) {
                assert(slot(now) != last_slot);   // never two in one slot
                last_slot = slot(now);
                ctl.set_moving(phase != last_phase);
                last_phase = phase;
                ctl.set_due(now + 90);
                if (moving_now) sends_moving++;
                if (!moving_now && final_sent < 0) final_sent = now;
            }
            if (phase != last_phase) ctl.set_moving(true);
            if (fps <= 30 && moving_now) assert(send);   // every frame at 30 FPS and below
        }
        const double per_second = sends_moving / 9.0, want = fps < 30 ? fps : 30;
        assert(std::fabs(per_second - want) <= 1.0);
        assert(final_sent >= 0 && slot(final_sent) - slot(stop_tick) <= 1);   // the last phase within one slot
        std::printf("phase rate: %d FPS -> %.2f sends a second\n", fps, per_second);
    }
    std::puts("phase rate: ok");
}

// ---- recoil ----
void recoil_rules() {
    const float r = 30.0f;
    for (float c : {0.0f, 0.1f, 0.35f, 0.9f, 1.0f}) {
        assert(std::fabs(u3fix::recoil_follow_fraction(c, 1.0f / r, r) - c) < 1e-6f);
        const float two = 1.0f - (1.0f - c) * (1.0f - c);
        assert(std::fabs(u3fix::recoil_follow_fraction(c, 2.0f / r, r) - two) < 1e-6f);
        assert(u3fix::recoil_follow_fraction(c, 0.0f, r) == c && u3fix::recoil_follow_fraction(c, -1.0f, r) == c);
        assert(u3fix::recoil_follow_fraction(c, NAN, r) == c && u3fix::recoil_follow_fraction(c, INFINITY, r) == c);
    }
    assert(u3fix::recoil_follow_fraction(0.0f, 1.0f / 144, r) == 0.0f);   // fixed points
    assert(u3fix::recoil_follow_fraction(1.0f, 1.0f / 144, r) == 1.0f);
    assert(u3fix::recoil_follow_fraction(2.0f, 1.0f / 30, r) == 1.0f && u3fix::recoil_follow_fraction(NAN, 1.0f / 30, r) == 1.0f);
    assert(u3fix::recoil_follow_fraction(-1.0f, 1.0f / 30, r) == 0.0f);

    // follow toward a constant target for 1 s: at every point where the frames meet the 30 FPS grid the value is the
    // 30 FPS run's
    auto run = [&](int fps, std::vector<float> &at_grid) {
        float v = 0.0f;
        const float target = 1.0f, k = 0.2f, dt = 1.0f / fps;
        at_grid.assign(31, -1.0f);
        at_grid[0] = v;
        for (int i = 1; i <= fps; i++) {
            v += u3fix::recoil_follow_fraction(k, dt, r) * (target - v);
            if ((i * 30) % fps == 0) at_grid[i * 30 / fps] = v;
        }
    };
    std::vector<float> base, other;
    run(30, base);
    for (int fps : {60, 144, 240}) {
        run(fps, other);
        for (int g = 0; g <= 30; g++)
            if (other[g] >= 0.0f) assert(std::fabs(other[g] - base[g]) < 1e-5f);
    }

    // hold: shots every 0.1 s for 1 s; per shot interval the return runs for (interval - 1/30) s at every rate
    for (int fps : {30, 60, 144, 240}) {
        const float dt = 1.0f / fps;
        float hold = 0.0f, returned = 0.0f;
        int last_shot = -1, intervals = 0;
        for (int i = 0; i <= fps; i++) {
            const bool shot = i == 0 || (i * 10) / fps != ((i - 1) * 10) / fps;
            if (shot) {
                if (last_shot >= 0) {
                    const float interval = (i - last_shot) * dt;
                    assert(std::fabs(returned - (interval - 1.0f / 30)) < 1e-5f);
                    intervals++;
                }
                hold = u3fix::recoil_hold_after_shot(dt, r);
                returned = 0.0f;
                last_shot = i;
            } else {
                returned += u3fix::recoil_return_time(hold, dt);
            }
        }
        assert(intervals == 10);
    }
    float hold = 0.5f;
    assert(u3fix::recoil_return_time(hold, 0.0f) == 0.0f && hold == 0.5f);   // dt not above 0: unchanged
    assert(std::isnan(u3fix::recoil_return_time(hold, NAN)) && hold == 0.5f);
    assert(u3fix::recoil_hold_after_shot(1.0f / 20, r) == 0.0f && u3fix::recoil_hold_after_shot(NAN, r) == 0.0f);
    std::puts("recoil rules: ok");
}

void recoil_runs() {
    build(runs_of("recoil"));
    assert(u3fix::install_recoil_rate(g_img, kSize));
    const uint64_t hooks[6] = {kFollowA + 14, kFollowB + 16, kShot + 4, kNoShot, kReturn1 + 6, kReturn2 + 6};
    for (uint64_t h : hooks) assert(g_img[h] == 0xe9);
    // the clock: global -> object, +0xa0 -> clock, +0x14 the frame time
    unsigned char *object = g_img + kData + 0x100, *clock = g_img + kData + 0x200;
    std::memcpy(g_img + kClockGlobal, &object, 8);
    std::memcpy(object + 0xa0, &clock, 8);
    auto set_dt = [&](float dt) { std::memcpy(clock + 0x14, &dt, 4); };
    // after each hook a ret (where the function goes on)
    g_img[kFollowA + 20] = 0xc3;
    g_img[kShot + 10] = 0xc3;
    g_img[kNoShot + 6] = 0xc3;
    g_img[kReturn1 + 11] = 0xc3;
    // follow: push r14; mov r14,rdi; call; pop r14; ret (xmm0 = the fraction)
    Asm a{kCode};
    a.put({0x41, 0x56, 0x49, 0x89, 0xfe, 0xe8});
    a.rel32(kFollowA + 14);
    a.put({0x41, 0x5e, 0xc3});
    // shot / no-shot: push r15; mov r15,rdi; call; pop r15; ret
    const uint64_t shot = a.at;
    a.put({0x41, 0x57, 0x49, 0x89, 0xff, 0xe8});
    a.rel32(kShot + 4);
    a.put({0x41, 0x5f, 0xc3});
    const uint64_t no_shot = a.at;
    a.put({0x41, 0x57, 0x49, 0x89, 0xff, 0xe8});
    a.rel32(kNoShot);
    a.put({0x41, 0x5f, 0xc3});
    // return 1: mov rax,rdi (the clock); vmovaps xmm3,xmm0; call; vmovaps xmm0,xmm3; ret
    const uint64_t ret1 = a.at;
    a.put({0x48, 0x89, 0xf8, 0xc5, 0xf8, 0x28, 0xd8, 0xe8});
    a.rel32(kReturn1 + 6);
    a.put({0xc5, 0xf8, 0x28, 0xc3, 0xc3});
    // the two hooks that write xmm2, each with xmm2 = the float argument before the call and returned after it:
    // follow B: push r14; mov r14,rdi; vmovaps xmm2,xmm0; call; pop r14; vmovaps xmm0,xmm2; ret
    g_img[kFollowB + 22] = 0xc3;
    g_img[kReturn2 + 11] = 0xc3;
    const uint64_t follow_b = a.at;
    a.put({0x41, 0x56, 0x49, 0x89, 0xfe, 0xc5, 0xf8, 0x28, 0xd0, 0xe8});
    a.rel32(kFollowB + 16);
    a.put({0x41, 0x5e, 0xc5, 0xf8, 0x28, 0xc2, 0xc3});
    // return 2: mov rax,rdi (the clock); vmovaps xmm2,xmm0; call; vmovaps xmm0,xmm2; ret
    const uint64_t ret2 = a.at;
    a.put({0x48, 0x89, 0xf8, 0xc5, 0xf8, 0x28, 0xd0, 0xe8});
    a.rel32(kReturn2 + 6);
    a.put({0xc5, 0xf8, 0x28, 0xc2, 0xc3});

    using Follow = float(__attribute__((sysv_abi)) *)(const unsigned char *);
    using State = void(__attribute__((sysv_abi)) *)(unsigned char *, float);
    using Return = float(__attribute__((sysv_abi)) *)(const unsigned char *, float);
    unsigned char params[0x60] = {};
    const float k = 0.25f;
    std::memcpy(params + 0x14, &k, 4);
    set_dt(1.0f / 60);
    assert(std::fabs(fn<Follow>(kCode)(params) - k) < 1e-6f);   // the campaign at 60 FPS: unchanged
    set_dt(1.0f / 120);
    assert(std::fabs(fn<Follow>(kCode)(params) - (1.0f - std::sqrt(0.75f))) < 1e-6f);
    using FollowB = float(__attribute__((sysv_abi)) *)(const unsigned char *, float);
    assert(std::fabs(fn<FollowB>(follow_b)(params, 99.0f) - (1.0f - std::sqrt(0.75f))) < 1e-6f);   // into xmm2
    static volatile unsigned char net_game = 1;
    Gow3NetGame::Watch(&net_game);
    set_dt(1.0f / 60);
    assert(std::fabs(fn<Follow>(kCode)(params) - (1.0f - std::sqrt(0.75f))) < 1e-6f);   // net game: 30 Hz
    Gow3NetGame::Watch(nullptr);

    // the campaign (60 Hz) at 240 FPS: a shot holds the return for 3 frames, the shot's kick is stored as before
    unsigned char state[0x40] = {};
    set_dt(1.0f / 240);
    fn<State>(shot)(state, 0.75f);
    float kick;
    std::memcpy(&kick, state + 0x14, 4);
    assert(kick == 0.75f);
    for (int frame = 0; frame < 4; frame++) {
        fn<State>(no_shot)(state, 0.0f);
        const float back = fn<Return>(ret1)(clock, 2.0f), back2 = fn<Return>(ret2)(clock, 3.0f);
        if (frame < 3) assert(back < 1e-6f && back2 < 1e-6f);
        else assert(std::fabs(back - 2.0f / 240) < 1e-6f && std::fabs(back2 - 3.0f / 240) < 1e-6f);
    }
    std::puts("recoil stubs: ok");
}

// ---- aim assist ----
struct ReticleResult {
    int64_t count, frame;
    bool done;   // false: no query finished
};
std::vector<ReticleResult> g_reticle_script;
size_t g_reticle_next = 0;

// the reader as the fix sees it: a kept answer (count >= 0) is given again; otherwise the next scripted result is kept
// and given, count 0 and frame 0 when no query finished
__attribute__((sysv_abi)) uint64_t fake_reticle_reader(unsigned char *query, uint64_t *frame) {
    int64_t count, at;
    std::memcpy(&count, query + u3fix::kReticleCount, 8);
    if (count < 0) {
        ReticleResult r{0, 0, false};
        if (g_reticle_next < g_reticle_script.size()) r = g_reticle_script[g_reticle_next++];
        count = r.done ? r.count : 0;
        at = r.done ? r.frame : 0;
        std::memcpy(query + u3fix::kReticleCount, &count, 8);
        std::memcpy(query + u3fix::kReticleFrame, &at, 8);
    }
    std::memcpy(&at, query + u3fix::kReticleFrame, 8);
    if (frame) *frame = static_cast<uint64_t>(at);
    return static_cast<uint32_t>(count);
}

void aim_assist_runs() {
    build(runs_of("aim"));
    assert(u3fix::install_aim_assist(g_img, kSize));
    for (uint64_t at : changed())
        assert((at >= kAimPoll + 10 && at < kAimPoll + 14) || (at >= kAimTest && at < kAimTest + 11));
    assert(g_img[kAimTest] == 0xe9 && g_img[kAimTest + 5] == 0x90 && g_img[kAimTest + 10] == 0x90);
    volatile unsigned char net_game = 1;

    // the option test: rcx = player * 64, rdx = the option table, rax kept. Aim assist runs -> ret (rax as it was);
    // skipped -> not rax; ret. The stand-in sets rcx and rdx itself and enters at the (patched) test.
    Asm a{kCode + 0x40};
    a.put({0x48, 0x89, 0xd0, 0x48, 0x89, 0xf9, 0x48, 0x89, 0xf2, 0xe9});   // mov rax,rdx; mov rcx,rdi; mov rdx,rsi; jmp
    a.rel32(kAimTest);
    g_img[kAimBack] = 0xc3;
    a = Asm{kAimSkip};
    a.put({0x48, 0xf7, 0xd0, 0xc3});
    unsigned char *options = g_img + kData;
    std::memset(options, 0, 8 * 64);   // the options of players 0..7
    using Test = uint64_t(__attribute__((sysv_abi)) *)(uint64_t, unsigned char *, uint64_t);
    const uint64_t marker = 0x5eed5eedull;
    const auto assists = [&](uint64_t player) {
        const uint64_t r = fn<Test>(kCode + 0x40)(player * 64, options, marker);
        assert(r == marker || r == ~marker);
        return r == marker;
    };
    Gow3AimDevice::Set(0, true);
    Gow3NetGame::Watch(nullptr);
    assert(assists(0));   // the campaign: the game's own rule
    Gow3NetGame::Watch(&net_game);
    assert(!assists(0));   // mouse and keyboard: none
    Gow3AimDevice::Set(0, false);
    assert(assists(0));   // controller: the game's aim assist
    options[0x3d] = 1;
    assert(!assists(0));   // the game's "aim assist off" option still counts
    options[0x3d] = 0;
    Gow3AimDevice::Set(1, true);
    assert(!assists(1) && assists(0));   // a split-screen guest with the mouse
    for (unsigned p = 0; p < Gow3AimDevice::kPlayers; p++) Gow3AimDevice::Set(p, true);
    assert(assists(5));   // a player past the device bytes: the game's own rule
    net_game = 0;
    assert(assists(0));   // net game over: the game's own rule
    for (unsigned p = 0; p < Gow3AimDevice::kPlayers; p++) Gow3AimDevice::Set(p, false);

    // the reticle poll: the reader goes to the fake; a stand-in enters at the poll's xor esi,esi with rdi = the query
    a = Asm{kAimReader};
    a.put({0xff, 0x25, 0, 0, 0, 0});
    a.imm64(reinterpret_cast<uint64_t>(&fake_reticle_reader));
    a = Asm{kCode + 0x100};
    a.put({0x48, 0x83, 0xec, 0x08, 0xe9});   // sub rsp,8; jmp
    a.rel32(kAimPoll + 7);
    a = Asm{kAimPoll + 14};
    a.put({0x48, 0x83, 0xc4, 0x08, 0xc3});   // add rsp,8; ret
    using Poll = uint64_t(__attribute__((sysv_abi)) *)(unsigned char *);
    alignas(16) unsigned char query[0x40] = {};   // count 0, frame 0: the "nothing" the game kept at its first poll
    const auto poll = [&] { return fn<Poll>(kCode + 0x100)(query); };
    const auto kept = [&](int64_t count, int64_t frame) {
        int64_t c, f;
        std::memcpy(&c, query + u3fix::kReticleCount, 8);
        std::memcpy(&f, query + u3fix::kReticleFrame, 8);
        return c == count && f == frame;
    };
    net_game = 1;
    g_reticle_script = {{5, 100, true}, {0, 0, false}, {0, 0, false}, {0, 103, true}, {0, 0, false}, {7, 200, true}};
    g_reticle_next = 0;
    assert(poll() == 5 && kept(5, 100));   // asked again: the GPU's answer, not the kept "nothing"
    assert(poll() == 5 && kept(5, 100));   // nothing finished: the last answer stays
    assert(poll() == 5 && kept(5, 100));
    assert(poll() == 0 && kept(0, 103));   // a real "nothing under the reticle"
    assert(poll() == 0 && kept(0, 103));
    assert(poll() == 7 && kept(7, 200));
    for (unsigned i = 0; i < u3fix::kKeepPolls; i++) assert(poll() == 7 && kept(7, 200));
    assert(poll() == 0 && kept(0, 0));   // too long without a finished query: the reader's "nothing"
    assert(g_reticle_next == g_reticle_script.size());
    // the campaign asks again too, with the same keep: a runtime accuracy fix for the whole game
    net_game = 0;
    Gow3NetGame::Watch(nullptr);
    const int64_t five = 5, nine = 9;
    std::memcpy(query + u3fix::kReticleCount, &five, 8);
    std::memcpy(query + u3fix::kReticleFrame, &nine, 8);
    g_reticle_script = {{1, 300, true}, {0, 0, false}, {0, 301, true}};
    g_reticle_next = 0;
    assert(poll() == 1 && kept(1, 300));   // not the kept 5
    assert(poll() == 1 && kept(1, 300));   // nothing finished: the last answer stays
    assert(poll() == 0 && kept(0, 301));
    assert(g_reticle_next == g_reticle_script.size());
    std::puts("aim assist: ok");
}

// the level table updater (level_defs.cpp): offered only when every checked byte is there and its switch is not 0; it
// changes no byte of the image
struct LevelSite {
    uint64_t at;
    std::vector<unsigned char> bytes;
};
std::vector<LevelSite> g_level_sites;
void level_defs_runs() {
    u3fix::level_defs_sites(
        [](uint64_t at, const unsigned char *b, size_t n) { g_level_sites.push_back({at, std::vector<unsigned char>(b, b + n)}); });
    assert(g_level_sites.size() >= 10);
    auto build_level = [](size_t skip) {
        std::memset(g_img, 0xcc, kSize);
        for (size_t i = 0; i < g_level_sites.size(); i++)
            if (i != skip) std::memcpy(g_img + g_level_sites[i].at, g_level_sites[i].bytes.data(), g_level_sites[i].bytes.size());
        g_before.assign(g_img, g_img + kSize);
    };
    build_level(SIZE_MAX);
    assert(u3fix::install_level_defs(g_img, kSize) && u3fix::level_table_updater() != nullptr);
    assert(changed().empty());
    assert(!u3fix::install_level_defs(g_img, 0x1000000) && u3fix::level_table_updater() == nullptr);   // image too small
    for (size_t skip = 0; skip < g_level_sites.size(); skip++) {
        build_level(skip);
        assert(!u3fix::install_level_defs(g_img, kSize) && u3fix::level_table_updater() == nullptr);
    }
    build_level(SIZE_MAX);
    set_switch("UNCHARTED_U3_LEVEL_TABLE_UPDATE", "0");
    assert(!u3fix::install_level_defs(g_img, kSize) && u3fix::level_table_updater() == nullptr);
    assert(std::string(u3fix::level_table_unavailable()).find("UNCHARTED_U3_LEVEL_TABLE_UPDATE") != std::string::npos);
    set_switch("UNCHARTED_U3_LEVEL_TABLE_UPDATE", nullptr);
    // the multiplayer image the helper links holds a bigger table (0x44c entries): the capacity is read from the loader
    auto u32 = [](uint64_t at, uint32_t v) { std::memcpy(g_img + at, &v, 4); };
    auto capacity = [&](uint32_t fill, uint32_t full, uint32_t entries, uint32_t sorted) {
        build_level(SIZE_MAX);
        u32(0x10e9d41, fill);
        u32(0x10ea0b4, full);
        u32(0x10eb00c, entries);
        u32(0x10eb090, sorted);
        const bool ok = u3fix::install_level_defs(g_img, kSize);
        assert(ok == (u3fix::level_table_updater() != nullptr));
        assert(ok == (*u3fix::level_table_unavailable() == 0));
        return ok;
    };
    assert(capacity(0x320, 0x320, 0x320 * 0xd0, 0x5020));
    assert(capacity(0x44c, 0x44c, 0x44c * 0xd0, 0x5020));
    assert(!capacity(0x44c, 0x320, 0x44c * 0xd0, 0x5020));    // the "table full" check says otherwise
    assert(!capacity(0x44c, 0x44c, 0x320 * 0xd0, 0x5020));    // the entries array is the old size
    assert(!capacity(0xa10, 0xa10, 0xa10 * 0xd0, 0x5020));    // the sorted pointers have no room for them all
    assert(!capacity(0x100, 0x100, 0x100 * 0xd0, 0x5020));    // smaller than the 1.02 table
    // a site that differs: the reason names its address
    build_level(0);
    assert(!u3fix::install_level_defs(g_img, kSize));
    assert(std::string(u3fix::level_table_unavailable()).find("0x10e9d20") != std::string::npos);
    // another game's image: no updater, no line
    std::memset(g_img, 0xcc, kSize);
    assert(!u3fix::install_level_defs(g_img, kSize));
    std::puts("level table updater: ok");
}

// the script module reservation (module_size.cpp): offered only with all its bytes; its hook raises the queued size to
// the file's, never lowers it, and drops a cached file size that is not the file's
struct ModuleFile {
    std::string path;
    int64_t size;
};
std::vector<ModuleFile> g_module_files;
std::vector<std::string> g_module_asked;
int64_t module_file_size(const char *guest) {
    g_module_asked.push_back(guest);
    for (const ModuleFile &f : g_module_files)
        if (f.path == guest) return f.size;
    return -1;
}
void module_size_runs() {
    std::vector<LevelSite> sites;
    static std::vector<LevelSite> *collect;
    collect = &sites;
    u3fix::module_size_sites([](uint64_t at, const unsigned char *b, size_t n) { collect->push_back({at, std::vector<unsigned char>(b, b + n)}); });
    assert(sites.size() == 6);
    auto build = [&](size_t skip) {
        std::memset(g_img, 0xcc, kSize);
        for (size_t i = 0; i < sites.size(); i++)
            if (i != skip) std::memcpy(g_img + sites[i].at, sites[i].bytes.data(), sites[i].bytes.size());
    };
    for (size_t skip = 0; skip < sites.size(); skip++) {
        build(skip);
        assert(!u3fix::install_module_size(g_img, kSize) && !u3fix::module_sizes_follow_files());
    }
    build(SIZE_MAX);
    set_switch("UNCHARTED_U3_MODULE_SIZE", "0");
    assert(!u3fix::install_module_size(g_img, kSize) && !u3fix::module_sizes_follow_files());
    set_switch("UNCHARTED_U3_MODULE_SIZE", nullptr);
    build(SIZE_MAX);
    std::vector<unsigned char> before(g_img, g_img + kSize);
    assert(u3fix::install_module_size(g_img, kSize) && u3fix::module_sizes_follow_files());
    // the hook: a jump at the size choice, its 10 bytes taken into the stub; nothing else changed
    assert(g_img[0x11fe471] == 0xe9);
    for (uint64_t i = 0; i < kSize; i++)
        if (i < 0x11fe471 || i >= 0x11fe471 + 10) assert(g_img[i] == before[i]);
    for (uint64_t i = 0x11fe471 + 5; i < 0x11fe471 + 10; i++) assert(g_img[i] == 0x90);

    // the loader's settings: roots at +0x408 (flag 0) and +0x8 (flag set)
    static unsigned char settings[0x500];
    std::memset(settings, 0, sizeof settings);
    std::strcpy(reinterpret_cast<char *>(settings + 0x408), "/app0/u3data");
    std::strcpy(reinterpret_cast<char *>(settings + 0x8), "/hostapp/u3data");
    unsigned char *settings_at = settings;
    std::memcpy(g_img + 0x1da6958, &settings_at, 8);
    unsigned char queued[0x40], request[0x30], module[0x4b0];
    const char *name = "net";
    auto reset = [&](int32_t queued_size, int64_t request_size, uint64_t cached, const char *own, unsigned char flag) {
        std::memset(queued, 0, sizeof queued);
        std::memset(request, 0, sizeof request);
        std::memset(module, 0, sizeof module);
        std::memcpy(queued + 0x18, &own, 8);
        std::memcpy(queued + 0x28, &queued_size, 4);
        queued[0x2d] = flag;
        std::memcpy(request + 0x10, &name, 8);
        std::memcpy(request + 0x20, &request_size, 8);
        std::memcpy(module + 0x420, &cached, 8);
        g_module_asked.clear();
    };
    auto queued_size = [&] {
        int32_t v;
        std::memcpy(&v, queued + 0x28, 4);
        return v;
    };
    auto cached = [&] {
        uint64_t v;
        std::memcpy(&v, module + 0x420, 8);
        return v;
    };
    // no file size function yet: nothing changes
    u3fix::set_guest_file_size(nullptr);
    reset(327751, 0, 0, nullptr, 0);
    u3fix::u3fix_module_size(queued, request, module);
    assert(queued_size() == 327751);
    u3fix::set_guest_file_size(module_file_size);
    g_module_files = {{"/app0/u3data/build/main/dc1/ps4/net.bin", 939596}, {"/hostapp/u3data/build/main/dc1/ps4/net.bin", 5000},
                      {"/app0/other/net.bin", 400000}};
    // the server's bigger net.bin: the reservation follows it; a cached old size is dropped
    reset(327751, 0, 327751, nullptr, 0);
    u3fix::u3fix_module_size(queued, request, module);
    assert(g_module_asked.size() == 1 && g_module_asked[0] == "/app0/u3data/build/main/dc1/ps4/net.bin");
    assert(queued_size() == 939596 && cached() == 0);
    // the file's size cached: kept
    reset(327751, 0, 939596, nullptr, 0);
    u3fix::u3fix_module_size(queued, request, module);
    assert(queued_size() == 939596 && cached() == 939596);
    // the other root (flag +0x2d): a smaller file never lowers the reservation
    reset(327751, 0, 0, nullptr, 1);
    u3fix::u3fix_module_size(queued, request, module);
    assert(g_module_asked[0] == "/hostapp/u3data/build/main/dc1/ps4/net.bin" && queued_size() == 327751);
    // the request's size already covers it
    reset(1000, 1000000, 0, nullptr, 0);
    u3fix::u3fix_module_size(queued, request, module);
    assert(queued_size() == 1000);
    // the queued module's own path
    reset(1000, 0, 0, "/app0/other/net.bin", 0);
    u3fix::u3fix_module_size(queued, request, module);
    assert(g_module_asked[0] == "/app0/other/net.bin" && queued_size() == 400000);
    // no such file: nothing changes
    g_module_files.clear();
    reset(1000, 0, 77, nullptr, 0);
    u3fix::u3fix_module_size(queued, request, module);
    assert(queued_size() == 1000 && cached() == 77);
    u3fix::set_guest_file_size(nullptr);
    std::puts("script module reservation: ok");
}

// retarget_mode.cpp: the multiplayer switch at the net game's start and end, and kept while it runs
void retarget_mode_runs() {
    constexpr uint64_t kTable = 0x1c09d00, kCount = 0x1c0a480, kNet = 0x17d5c61;
    std::memset(g_img, 0, kSize);
    // three list entries of 0x30 bytes: in use, single player, multiplayer, source, target
    const uint32_t rows[3][5] = {{1, 1, 0, 0x6a52e4b9, 0x1003d654}, {1, 1, 1, 0xb70b7eaf, 0xd0b04a60}, {0, 1, 0, 1, 2}};
    std::vector<unsigned char> list(3 * 0x30), list2(3 * 0x30);
    auto fill = [&](std::vector<unsigned char> &l) {
        for (int i = 0; i < 3; i++) std::memcpy(&l[0x30 * i], rows[i], sizeof rows[i]);
    };
    auto point = [&](std::vector<unsigned char> &l) {
        for (int i = 0; i < 3; i++) {
            unsigned char *p = &l[0x30 * i];
            std::memcpy(g_img + kTable + 0x28 * i, &p, sizeof p);
        }
    };
    auto use = [](const std::vector<unsigned char> &l, int i) { uint32_t v; std::memcpy(&v, &l[0x30 * i], 4); return v; };
    auto set_use = [](std::vector<unsigned char> &l, int i, uint32_t v) { std::memcpy(&l[0x30 * i], &v, 4); };
    fill(list);
    point(list);
    const uint32_t three = 3;
    std::memcpy(g_img + kCount, &three, 4);
    u3fix::RetargetModeState s;

    assert(u3fix::retarget_mode_look(g_img, s) == 0);   // campaign: nothing changes
    assert(use(list, 0) == 1 && use(list, 1) == 1 && use(list, 2) == 0);
    g_img[kNet] = 1;
    assert(u3fix::retarget_mode_look(g_img, s) == u3fix::kRetargetSwitched);
    assert(use(list, 0) == 0 && use(list, 1) == 1 && use(list, 2) == 0);
    assert(u3fix::retarget_mode_look(g_img, s) == 0);

    // the game's own 0 is kept; a non-zero value coming back is set to the multiplayer value again
    set_use(list, 1, 0);
    assert(u3fix::retarget_mode_look(g_img, s) == 0 && use(list, 1) == 0);
    set_use(list, 0, 1);
    set_use(list, 1, 1);
    assert(u3fix::retarget_mode_look(g_img, s) == u3fix::kRetargetPutBack);
    assert(use(list, 0) == 0 && use(list, 1) == 0 && s.put_back == 2);

    // the list loaded again elsewhere: its entries take the multiplayer values
    fill(list2);
    point(list2);
    assert(u3fix::retarget_mode_look(g_img, s) == u3fix::kRetargetListAgain);
    assert(use(list2, 0) == 0 && use(list2, 1) == 1 && use(list2, 2) == 0);

    // the net game ends: the values from before the switch come back
    g_img[kNet] = 0;
    assert(u3fix::retarget_mode_look(g_img, s) == u3fix::kRetargetSwitched);
    assert(use(list2, 0) == 1 && use(list2, 1) == 1 && use(list2, 2) == 0);
    set_use(list2, 0, 0);   // the campaign is left alone
    assert(u3fix::retarget_mode_look(g_img, s) == 0 && use(list2, 0) == 0);

    // more entries than the table holds: told once, nothing written
    const uint32_t many = 60;
    std::memcpy(g_img + kCount, &many, 4);
    g_img[kNet] = 1;
    assert(u3fix::retarget_mode_look(g_img, s) == u3fix::kRetargetTooMany && s.too_many_told);
    assert(use(list2, 0) == 0 && use(list2, 1) == 1);
    std::memset(g_img, 0xcc, kSize);
    std::puts("skeleton retarget mode: ok");
}

}  // namespace

int main() {
#ifdef _WIN32
    g_img = static_cast<unsigned char *>(VirtualAlloc(nullptr, kSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
#else
#ifdef __APPLE__   // (a test program's first 4 GiB are its page zero)
    void *m = mmap(nullptr, kSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#else
    void *m = mmap(nullptr, kSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
#endif
    g_img = m == MAP_FAILED ? nullptr : static_cast<unsigned char *>(m);
#endif
    assert(g_img);
    for (const Fix &f : kFixes) set_switch(f.env, nullptr);
    all_or_nothing();
    byte_patches();
    probe_guard_runs();
    spider_pairs_runs();
    weapon_ik_runs();
    spawn_text_runs();
    phase_rate_runs();
    recoil_rules();
    recoil_runs();
    aim_assist_runs();
    level_defs_runs();
    module_size_runs();
    retarget_mode_runs();
    std::puts("u3 game fixes: ok");
    return 0;
}
