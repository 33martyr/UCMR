// gamepads.cpp - live controller input for the Controls page (uncharted_native.dll). It loads the same SDL3 build the
// game uses (gow3_pc/out in a release package, the MSYS2 copy when running from source) and reports which buttons are
// currently pressed and whether the first pad is a PlayStation model. SDL's background-events hint lets input through
// even though the launcher never creates an SDL window.

#include "native.h"
#include "port.h"

#include <cstdint>
#include <cstdlib>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#ifdef _WIN32
#define UN_CDECL __cdecl
#else
#define UN_CDECL
#endif

namespace {

typedef bool(UN_CDECL *SetHint)(const char *, const char *);
typedef bool(UN_CDECL *Init)(uint32_t);
typedef uint32_t *(UN_CDECL *GetGamepads)(int *);
typedef void *(UN_CDECL *OpenGamepad)(uint32_t);
typedef void(UN_CDECL *CloseGamepad)(void *);
typedef bool(UN_CDECL *GetButton)(void *, int);
typedef int16_t(UN_CDECL *GetAxis)(void *, int);
typedef int(UN_CDECL *GetType)(void *);
typedef void(UN_CDECL *Free)(void *);
typedef void(UN_CDECL *Void)(void);

struct Sdl {
    bool ready = false;
    GetGamepads get_gamepads = nullptr;
    OpenGamepad open = nullptr;
    CloseGamepad close = nullptr;
    GetButton button = nullptr;
    GetAxis axis = nullptr;
    GetType type = nullptr;
    Free free = nullptr;
    Void pump = nullptr, update = nullptr;
    std::map<uint32_t, void *> pads;   // open SDL_Gamepad handles keyed by joystick id
    std::vector<uint32_t> order;       // joystick ids in first-seen order
} sdl;
bool tried = false;

// indexed like SDL3's SDL_GamepadButton values
const char *const BUTTONS[] = {"a", "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick", "leftshoulder",
                               "rightshoulder", "dpup", "dpdown", "dpleft", "dpright", "misc1", "paddle1", "paddle2",
                               "paddle3", "paddle4", "touchpad"};

// The SDL3 build the game uses, in the order it is searched: its own copy in a release package, then the MSYS2 copy
// when running from source. On Linux the system's own SDL3 is the last try (libSDL3.so.0). An arm64 package's game
// runtime is x86-64 with an x86-64 SDL3 this launcher can't load, so that package brings an arm64 SDL3 beside the
// launcher core (launcher/native), searched first.
std::vector<port::fs::path> sdl_paths(const port::fs::path &root) {
    std::vector<port::fs::path> out;
#ifdef _WIN32
#if defined(_M_ARM64) || defined(__aarch64__)
    const char *const env = "clangarm64";
    out.push_back(root / "launcher" / "native" / "SDL3.dll");
#else
    const char *const env = "clang64";
#endif
    out.push_back(root / "gow3_pc" / "out" / "SDL3.dll");
    std::string msys;
    if (!port::env("MSYS2_ROOT", msys)) msys = "C:/msys64";
    const port::fs::path msys_dir = port::path_utf8(msys);
    out.push_back(msys_dir / env / "bin" / "SDL3.dll");
    out.push_back(root.parent_path() / "msys64" / env / "bin" / "SDL3.dll");
#elif defined(__APPLE__)
#if defined(__aarch64__)
    out.push_back(root / "launcher" / "native" / "libSDL3.0.dylib");
#endif
    out.push_back(root / "gow3_pc" / "out" / "libSDL3.0.dylib");
#else
#if !defined(__x86_64__)
    out.push_back(root / "launcher" / "native" / "libSDL3.so.0");
#endif
    out.push_back(root / "gow3_pc" / "out" / "libSDL3.so.0");
#endif
    return out;
}

template <class F> F proc(void *m, const char *name) { return (F)port::symbol(m, name); }

// takes every SDL function the launcher reads from one loaded SDL3
void use(void *m) {
    SetHint hint = proc<SetHint>(m, "SDL_SetHint");
    Init init = proc<Init>(m, "SDL_Init");
    sdl.get_gamepads = proc<GetGamepads>(m, "SDL_GetGamepads");
    sdl.open = proc<OpenGamepad>(m, "SDL_OpenGamepad");
    sdl.close = proc<CloseGamepad>(m, "SDL_CloseGamepad");
    sdl.button = proc<GetButton>(m, "SDL_GetGamepadButton");
    sdl.axis = proc<GetAxis>(m, "SDL_GetGamepadAxis");
    sdl.type = proc<GetType>(m, "SDL_GetGamepadType");
    sdl.free = proc<Free>(m, "SDL_free");
    sdl.pump = proc<Void>(m, "SDL_PumpEvents");
    sdl.update = proc<Void>(m, "SDL_UpdateGamepads");
    bool all = hint && init && sdl.get_gamepads && sdl.open && sdl.close && sdl.button && sdl.axis && sdl.type &&
               sdl.free && sdl.pump && sdl.update;
    if (all) {
        hint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
        sdl.ready = init(0x2000);   // SDL_INIT_GAMEPAD
    }
}

void load(const port::fs::path &root) {
    for (const port::fs::path &path : sdl_paths(root)) {
        if (!port::fs::is_regular_file(path)) continue;
        void *m = port::load_library(path);
        if (!m) continue;
        use(m);
        return;
    }
#ifdef __APPLE__
    if (void *m = port::load_library_name("libSDL3.0.dylib")) use(m);
#elif !defined(_WIN32)
    if (void *m = port::load_library_name("libSDL3.so.0")) use(m);
#endif
}

// opens newly connected pads, closes vanished ones, and returns the open handles in first-seen order
std::vector<void *> refresh() {
    std::vector<void *> out;
    if (!sdl.ready) return out;
    sdl.pump();
    int count = 0;
    uint32_t *ids = sdl.get_gamepads(&count);
    std::vector<uint32_t> current(ids ? ids : nullptr, ids ? ids + count : nullptr);
    if (ids) sdl.free(ids);
    for (uint32_t id : current)
        if (!sdl.pads.count(id)) {
            void *pad = sdl.open(id);
            if (pad) { sdl.pads[id] = pad; sdl.order.push_back(id); }
        }
    for (size_t i = 0; i < sdl.order.size();) {
        uint32_t id = sdl.order[i];
        bool still = false;
        for (uint32_t c : current) still = still || c == id;
        if (still) { ++i; continue; }
        sdl.close(sdl.pads[id]);
        sdl.pads.erase(id);
        sdl.order.erase(sdl.order.begin() + i);
    }
    sdl.update();
    for (uint32_t id : sdl.order) out.push_back(sdl.pads[id]);
    return out;
}

int give(const std::string &s, char *out, int cap) {
    if ((int)s.size() + 1 > cap) return -(int)(s.size() + 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
    return 0;
}

}  // namespace

extern "C" {

// one-time SDL3 load, searching relative to `root` (the launcher folder); returns 1 if gamepad input is available
UN_API int un_pad_init(const un_path_char *root) {
    if (!tried) {
        tried = true;
        load(root && *root ? port::path(root) : port::fs::path("."));
    }
    return sdl.ready ? 1 : 0;
}

// Writes three lines to `out`: pad count; button style of the first pad ("playstation", "xbox", or empty with no
// pad); and a space-separated list of everything pressed on any pad - SDL buttons in enum order, then
// lefttrigger / righttrigger, then lstick / rstick when a stick is deflected.
UN_API int un_pad_state(char *out, int cap) {
    std::vector<void *> pads = refresh();
    std::string style, held;
    if (!pads.empty()) {
        int t = sdl.type(pads[0]);
        style = (t == 4 || t == 5 || t == 6) ? "playstation" : "xbox";   // SDL_GAMEPAD_TYPE_PS3, PS4, PS5
    }
    std::vector<std::string> down;
    for (void *pad : pads) {
        for (int i = 0; i < (int)(sizeof BUTTONS / sizeof *BUTTONS); ++i)
            if (sdl.button(pad, i)) down.push_back(BUTTONS[i]);
        if (sdl.axis(pad, 4) > 16000) down.push_back("lefttrigger");
        if (sdl.axis(pad, 5) > 16000) down.push_back("righttrigger");
        // count a stick as used only when it is deflected far beyond the dead zone (Move / Look bind whole sticks)
        auto pushed = [&](int x, int y) { return std::abs((int)sdl.axis(pad, x)) > 20000 || std::abs((int)sdl.axis(pad, y)) > 20000; };
        if (pushed(0, 1)) down.push_back("lstick");
        if (pushed(2, 3)) down.push_back("rstick");
    }
    for (auto &b : down) held += (held.empty() ? "" : " ") + b;
    return give(std::to_string(pads.size()) + "\n" + style + "\n" + held, out, cap);
}

// The launcher window's menu navigation: `buttons` gets every button held on any pad as bit (1 << SDL button index),
// plus bit 21 / 22 for the left / right trigger pulled past half; `lx` / `ly` get the left stick's furthest push on
// any pad (-32768..32767, y down). Returns the number of pads, or -1 when SDL3 is not loaded (un_pad_init).
UN_API int un_pad_nav(unsigned *buttons, int *lx, int *ly) {
    unsigned held = 0;
    int x = 0, y = 0;
    if (!sdl.ready) {
        if (buttons) *buttons = 0;
        if (lx) *lx = 0;
        if (ly) *ly = 0;
        return -1;
    }
    std::vector<void *> pads = refresh();
    for (void *pad : pads) {
        for (int i = 0; i < (int)(sizeof BUTTONS / sizeof *BUTTONS); ++i)
            if (sdl.button(pad, i)) held |= 1u << i;
        if (sdl.axis(pad, 4) > 16000) held |= 1u << 21;
        if (sdl.axis(pad, 5) > 16000) held |= 1u << 22;
        const int ax = sdl.axis(pad, 0), ay = sdl.axis(pad, 1);
        if (std::abs(ax) > std::abs(x)) x = ax;
        if (std::abs(ay) > std::abs(y)) y = ay;
    }
    if (buttons) *buttons = held;
    if (lx) *lx = x;
    if (ly) *ly = y;
    return (int)pads.size();
}

}  // extern "C"
