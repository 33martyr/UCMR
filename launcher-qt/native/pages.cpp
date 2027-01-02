// pages.cpp - the launcher's pages built natively, part of uncharted_native.dll. A page is the tree the Qt window
// (launcher-qt, src/page.cpp NodeView / PageView) draws: sections, rows, separators, labels and controls, as JSON. A click
// on one of its controls comes back to un_page_act, which says what changes: settings keys of launcher.json for now
// (the launcher's Python side still writes that file, so there is one writer).
//
//   un_page(name, state)                          the page, or status 2 when the page is not a native one
//   un_page_act(name, id, kind, value, state)     {"config", "ini", "game"}: the settings the click changes
// state: {"config": launcher.json, "ini": the selected game's settings file (analysis/uncharted-user/probe-*.ini)}.
//
// Pages: cheats (the games' developer switches), performance (frame rate, processor, video memory), display (resolution,
// upscaling, picture, performance counter), setup (Quick Setup's preset cards), advanced (game, extra quality, unlocks,
// launcher switches), tools (the launcher's actions: a click returns {"call": {"name", "value"}}, which the Python side
// runs), launcher (its updates), controls (mouse, controller and the key / controller bindings; a click on a slot
// returns {"ui": ...}, the window's new state for the page: which slot waits for an input, the hint line), u3mp and
// multiplayer (the Uncharted 3 and 2 imports: state["mp"]; their buttons are launcher actions). state also has "root": the launcher's
// folder (which upscalers it has), and "gpu": {"name", "recommended"}: the graphics card the launcher found and its preset,
// and "specs": this PC for the Setup tab's Auto setup (graphics card, memory, processor, screen).

#include <array>
#include <functional>
#include <set>
#include "native.h"
#include "json.h"
#include "stick_zones.h"
#include "cheat_lock.h"   // the cheat password (Cheats page)
#include "port.h"
#include "ps3titles.h"    // the games' PS3 title ids
#include "ps3updates.h"   // the releases with an update on Sony's server (the PS3 package maker's list)

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

extern "C" UN_API int un_monitor_refresh_hz(void);   // display.cpp
extern "C" {   // display.cpp
UN_API int un_display_table(const char *name, char *out, int cap);
UN_API int un_resolution_options(const char *aspect, char *out, int cap);
UN_API int un_aspect_resolution(const char *resolution, const char *aspect, char *out, int cap);
UN_API int un_game_sizes(const char *resolution, const char *aspect, const char *upscale, const char *upscaling, char *out,
                         int cap);
UN_API int un_upscaling_choice(const char *upscaler, const char *fsr1, char *out, int cap);
UN_API int un_anti_aliasing_choice(const char *upscaler, const char *launcher_aa, char *out, int cap);
UN_API int un_upscaling_options(const un_path_char *root, char *out, int cap);
UN_API int un_gpu_query(const char *what, const char *name, int integrated, char *out, int cap);
}
extern "C" {   // controls.cpp, gamepads.cpp
UN_API int un_controls_tables(char *out, int cap);
UN_API int un_controls(const char *what, const char *in_json, char *out, int cap);
UN_API int un_pad_init(const un_path_char *root);
UN_API int un_pad_state(char *out, int cap);
}

namespace {

using json::Value;

// The launcher's state a page is built from, and what a click changes.
struct State {
    Value config = Value::object();
    Value ini = Value::object();
    std::string root = ".";   // the launcher's folder
    Value gpu = Value::object();   // {"name", "recommended"}
    Value game_dir;                // the game folder (the launcher's game_dir())
    Value tools = Value::object(); // TOOLS' lines: {"game_dir", "update", "ini"}
    Value ui = Value::object();    // what the window keeps for the page (CONTROLS: the slot waiting for an input)
    Value online_page = Value();       // the online library's sections, for the Multiplayer setup's account step
    Value overview = Value::object();  // OVERVIEW: saves, the DNS check, mp_setup (core.cpp overview_state)
    Value mp = Value::object();    // the Multiplayer tabs' imports (state, running, progress ...): {"u3", "u2"}
    Value specs = Value::object(); // this PC for Auto setup (core.cpp detect_specs); empty until it was looked at
    Value measured = Value::object(); // how the game's settings held up in its last run (core.cpp measure_last_run)
    Value release_notes = Value::object(); // RELEASE NOTES: {"state", "releases", "error"} (core.cpp release_notes_state)
    Value trophies;                // TROPHIES: the three games' lists (core.cpp trophies_state); null until read
};
struct Changes {
    Value config = Value::object();   // launcher.json keys
    Value ini = Value::object();      // the selected game's settings file
    Value game = Value::object();     // the selected game's launcher settings (config["games"][game])
    Value ini_all = Value::object();  // all three games' settings files, without making the preset Custom
    Value call;                       // a launcher action to run: {"name", "value" (optional)}
    Value ui;                         // the window's new ui state for the page (null: unchanged)
};

bool read_state(const char *state_json, State &state) {
    Value v;
    if (!json::parse(state_json ? state_json : "{}", v) || !v.is_object()) return false;
    if (const Value *c = v.get("config")) { if (!c->is_object()) return false; state.config = *c; }
    if (const Value *i = v.get("ini")) { if (!i->is_object()) return false; state.ini = *i; }
    if (const Value *r = v.get("root")) if (r->kind == Value::String && !r->s.empty()) state.root = r->s;
    if (const Value *g = v.get("gpu")) if (g->is_object()) state.gpu = *g;
    if (const Value *d = v.get("game_dir")) state.game_dir = *d;
    if (const Value *t = v.get("tools")) if (t->is_object()) state.tools = *t;
    if (const Value *u = v.get("ui")) if (u->is_object()) state.ui = *u;
    if (const Value *m = v.get("mp")) if (m->is_object()) state.mp = *m;
    if (const Value *o = v.get("overview")) if (o->is_object()) state.overview = *o;
    if (const Value *o = v.get("online_page")) if (o->kind == Value::Array) state.online_page = *o;
    if (const Value *s = v.get("specs")) if (s->is_object()) state.specs = *s;
    if (const Value *m = v.get("measured")) if (m->is_object()) state.measured = *m;
    if (const Value *r = v.get("release_notes")) if (r->is_object()) state.release_notes = *r;
    if (const Value *t = v.get("trophies")) if (t->kind == Value::Array) state.trophies = *t;
    return true;
}

int give(const std::string &s, char *out, int cap) {
    if ((int)s.size() + 1 > cap) return -(int)(s.size() + 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
    return 0;
}

Value array() {
    Value v;
    v.kind = Value::Array;
    return v;
}

// The colours of the launcher's look (launcher-qt's src/theme.h): page and section backgrounds, text.
const char *const BG = "#0c0c0e";
const char *const CARD = "#151519";
const char *const MUTED = "#a3a09a";
const char *const DIM = "#6c6a70";
const char *const GOLD = "#e8b23e";

Value label(const std::string &id, const std::string &text, const char *fg, const char *bg, int size) {
    Value l = Value::object();
    l.set("t", Value::text("label"));
    l.set("id", Value::text(id));
    l.set("text", Value::text(text));
    l.set("fg", Value::text(fg));
    l.set("bg", Value::text(bg));
    l.set("size", Value::integer(size));
    l.set("bold", Value::boolean(false));
    l.set("serif", Value::boolean(false));
    l.set("image", Value::text(""));
    l.set("click", Value::boolean(false));
    l.set("rclick", Value::boolean(false));
    l.set("mono", Value::boolean(false));
    l.set("slot", Value::boolean(false));
    return l;
}

Value separator() {
    Value s = Value::object();
    s.set("t", Value::text("sep"));
    return s;
}

Value row(const std::string &id, const std::string &title, const std::string &hint, Value control) {
    Value r = Value::object();
    r.set("t", Value::text("row"));
    r.set("id", Value::text(id));
    r.set("title", Value::text(title));
    r.set("hint", Value::text(hint));
    r.set("control", std::move(control));
    r.set("extra", array());
    return r;
}

Value toggle(const std::string &id, bool on) {
    Value t = Value::object();
    t.set("t", Value::text("toggle"));
    t.set("id", Value::text(id));
    t.set("v", Value::boolean(on));
    return t;
}

// a slider of whole numbers from lo to hi, shown with unit after the number (GitHub #195)
Value slider(const std::string &id, int v, int lo, int hi, const std::string &unit) {
    Value s = Value::object();
    s.set("t", Value::text("slider"));
    s.set("id", Value::text(id));
    s.set("v", Value::integer(v));
    s.set("min", Value::integer(lo));
    s.set("max", Value::integer(hi));
    s.set("unit", Value::text(unit));
    return s;
}

// a segmented choice; the recommended option's label carries a star (Segmented.text)
Value choice(const std::string &id, const Value &v, const std::vector<std::pair<std::string, std::string>> &options,
             const std::string &recommended) {
    Value c = Value::object();
    c.set("t", Value::text("choice"));
    c.set("id", Value::text(id));
    c.set("v", v);
    c.set("en", Value::boolean(true));
    Value opts = array();
    for (auto &o : options) {
        Value pair = array();
        pair.items = {Value::text(o.first), Value::text(o.first == recommended ? o.second + "  \xe2\x98\x85" : o.second)};
        opts.items.push_back(std::move(pair));
    }
    c.set("opts", std::move(opts));
    return c;
}

Value section(const std::string &id, const std::string &title, Value items) {
    Value s = Value::object();
    s.set("t", Value::text("section"));
    s.set("id", Value::text(id));
    s.set("title", Value::text(title));
    s.set("note", Value::text(""));
    s.set("items", std::move(items));
    s.set("column", Value::text(""));
    return s;
}

bool config_flag(const Value &config, const std::string &key) {
    const Value *v = config.get(key);
    return v && v->truthy();
}

// ------------------------------------------------------------------------------------------------ cheats

// (name, title, hint, section) of the games' developer switches (system.cpp's table, as the game starter applies them)
std::vector<std::vector<std::string>> cheat_list() {
    std::vector<std::vector<std::string>> list;
    std::string text(1 << 16, '\0');
    if (un_system_tables(&text[0], (int)text.size()) != 0) return list;
    Value tables;
    if (!json::parse(text.c_str(), tables)) return list;
    if (const Value *c = tables.get("CHEATS"))
        for (auto &item : c->items)
            if (item.items.size() == 4)
                list.push_back({item.items[0].s, item.items[1].s, item.items[2].s, item.items[3].s});
    return list;
}

// Debug mode -> Game speed: the game's own clock presets (its Dev Menu, Clock: Super Slo-Mo, Slo-Mo, Normal Speed,
// Fast-Mo; Uncharted 1 has a free slider instead); runtime_env.cpp holds the chosen master clock multiplier
const std::vector<std::pair<std::string, std::string>> GAME_SPEEDS = {
    {"1", "Normal"}, {"0.2", "0.2x"}, {"0.5", "0.5x"}, {"1.75", "1.75x"}};

Value unlocks_section(const State &state);   // defined with ADVANCED's toggles
Value tlou_unlocks_section(const State &state);
std::string config_str(const State &state, const std::string &key, const std::string &fallback);
bool is_tlou(const State &state) { return config_str(state, "game", "u1") == "tlou"; }
std::string text_of(const Value &v);
Value box(const std::string &id, const char *dir, Value items);
Value packed_fill(Value item, const char *side, const char *fill);

// Every switch here and the game speed can be turned on by anyone. The cheat password (cheat_lock.h) is needed only to
// keep multiplayer with one of them on; the unlocks (the right column) never need it. Once it was given on this PC,
// launcher.json holds its key (cheat_key; core.cpp cheat_unlock).
bool cheats_unlocked(const State &state) { return cheat_lock::key_valid(config_str(state, "cheat_key", "")); }

// the password box: typing goes to the core's memory only (call cheat_password), Enter or Unlock checks it
Value cheat_password_row(bool last) {
    Value entry = Value::object();
    entry.set("t", Value::text("entry"));
    entry.set("id", Value::text("native:cheats:field:password"));
    entry.set("v", Value::text(""));   // the password is never sent back to the page
    entry.set("secret", Value::boolean(true));
    Value button = Value::object();
    button.set("id", Value::text("native:cheats:unlock"));
    button.set("text", Value::text("Unlock"));
    entry.set("button", std::move(button));
    entry = packed_fill(std::move(entry), "top", "x");
    entry.set("expand", Value::boolean(true));
    Value well = array();
    well.items.push_back(std::move(entry));
    return row("native:cheats:row:password", "Cheat password",
               "Needed only for multiplayer: a game started with a switch here or a game speed on has no multiplayer "
               "without it, only the campaign. " +
                   std::string(last ? "Unlock all chapters never needs it." : "Unlock all chapters and Unlock all rewards never need it."),
               box("native:cheats:well:password", "v", std::move(well)));
}

Value page_cheats(const State &state) {
    const Value &config = state.config;
    Value items = array();
    const bool last = is_tlou(state);
    items.items.push_back(label("native:cheats:intro",
                                last ? "Switches the developers built into the game. They take effect at once, also while it "
                                       "runs, with or without its update."
                                     : "Switches the developers built into the games. They take effect at once, also in a game "
                                       "that runs, and require update 1.02.",
                                MUTED, CARD, 9));
    if (cheats_unlocked(state))
        items.items.push_back(label("native:cheats:password",
                                    "The cheat password was given on this PC: the switches stay on also in a game with "
                                    "multiplayer.",
                                    MUTED, CARD, 9));
    // one card: the switches, then debug mode and the game speed (the debug section's rows come last)
    std::vector<std::vector<std::string>> cheats = cheat_list();
    std::stable_partition(cheats.begin(), cheats.end(), [](const auto &c) { return c[3] != "debug"; });
    for (auto &cheat : cheats) {
        if (last) {   // The Last of Us: the switches it has (runtime_env.cpp build_tlou), in its own words
            if (cheat[0] == "grenades" || cheat[0] == "onehit") continue;
            cheat[2] = cheat[0] == "invincible" ? "You cannot be hurt."
                       : cheat[0] == "ammo"     ? "Unlimited ammunition."
                       : cheat[0] == "noreload" ? "The current magazine stays full."
                                                : "Turns on the game's own debug mode. Hold L3, then press Options for the Dev Menu "
                                                  "(Xbox: left stick click + Start; keyboard: Left Shift + Esc) or the touchpad "
                                                  "for the Quick Menu (Xbox: left stick click + Back; keyboard: Left Shift + Tab); "
                                                  "the same again closes it.";
        }
        if (items.items.size() > 1u) items.items.push_back(separator());
        const std::string key = "cheat_" + cheat[0];
        items.items.push_back(row("native:cheats:row:" + key, cheat[1], cheat[2],
                                  toggle("native:cheats:" + key, config_flag(config, key))));
    }
    items.items.push_back(separator());
    items.items.push_back(row("native:cheats:row:game_speed", "Game speed",
                              std::string("Slows the game down or speeds it up, with the presets of the games' own Clock menus. "
                                          "Works without debug mode") + (last ? "" : ", in all three games") +
                                  "; like the switches, multiplayer with a speed other than Normal needs the cheat password.",
                              choice("native:cheats:game_speed", Value::text(config_str(state, "game_speed", "1")),
                                     GAME_SPEEDS, "")));
    Value page = array();
    if (!cheats_unlocked(state)) {
        items.items.push_back(separator());
        items.items.push_back(cheat_password_row(last));
    }
    page.items.push_back(section("native:cheats", "Developer switches", std::move(items)));
    page.items.push_back(last ? tlou_unlocks_section(state) : unlocks_section(state));   // the right column
    return page;
}

// A toggle "native:cheats:cheat_<name>" sets that key; the choice "native:cheats:game_speed" sets game_speed, with or
// without the cheat password (without it the game has no multiplayer: core.cpp cheats_block_mp). The password box:
// each edit goes to the core (cheat_password), Enter or the Unlock button checks it (cheat_unlock).
bool act_cheats(const State &state, const std::string &id, const std::string &kind, const Value &value, Changes &changes) {
    auto call = [&changes](const char *name, const Value *v = nullptr) {
        changes.call = Value::object();
        changes.call.set("name", Value::text(name));
        if (v) changes.call.set("value", *v);
        return true;
    };
    if (id == "native:cheats:field:password") {
        if (kind == "entry") {
            const Value typed = Value::text(value.kind == Value::String ? value.s : "");
            return call("cheat_password", &typed);
        }
        return kind == "enter" && call("cheat_unlock");
    }
    if (id == "native:cheats:unlock") return kind == "button" && call("cheat_unlock");
    if (kind == "choice" && id == "native:cheats:game_speed") {
        const std::string v = text_of(value);
        for (auto &o : GAME_SPEEDS)
            if (o.first == v) {
                changes.config.set("game_speed", Value::text(v));
                return true;
            }
        return false;
    }
    const std::string prefix = "native:cheats:cheat_";
    if (kind != "toggle" || id.compare(0, prefix.size(), prefix) != 0) return false;
    const std::string key = id.substr(std::strlen("native:cheats:"));
    if (key == "cheat_everything") {   // The Last of Us only
        changes.config.set(key, Value::boolean(value.truthy()));
        return true;
    }
    for (auto &cheat : cheat_list())
        if (key == "cheat_" + cheat[0]) {
            changes.config.set(key, Value::boolean(value.truthy()));
            return true;
        }
    return false;
}

// ------------------------------------------------------------------------------------------------ performance

// rows of a settings table of config.cpp ("ini_defaults": key, value; "fps_limits": value, label)
std::vector<std::pair<std::string, std::string>> settings_table(const char *name) {
    std::vector<std::pair<std::string, std::string>> rows;
    std::string text(1 << 16, '\0');
    if (un_settings_table(name, &text[0], (int)text.size()) != 0) return rows;
    text.resize(std::strlen(text.c_str()));
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(at, end - at);
        const size_t tab = line.find('\t');
        if (tab != std::string::npos) rows.push_back({line.substr(0, tab), line.substr(tab + 1)});
        at = end + 1;
    }
    return rows;
}

// the selected game's settings file value of `key`, else its default (Python: ini.get(key, INI_DEFAULTS.get(key)))
Value ini_value(const State &state, const std::string &key) {
    if (const Value *v = state.ini.get(key)) return *v;
    for (auto &row : settings_table("ini_defaults"))
        if (row.first == key) return Value::text(row.second);
    return Value::null();
}

// the selected game's launcher settings (config["games"][config["game"]])
const Value *game_settings(const State &state) {
    const Value *game = state.config.get("game"), *games = state.config.get("games");
    if (!game || !games || game->kind != Value::String) return nullptr;
    return games->get(game->s);
}

std::string text_of(const Value &v) {
    if (v.kind == Value::String) return v.s;
    if (v.kind == Value::Int) return std::to_string(v.i);
    return "";
}

typedef std::vector<std::pair<std::string, std::string>> Options;

Options fps_options() {
    Options o;
    for (auto &row : settings_table("fps_limits")) o.push_back({row.first, row.second});
    return o;
}
const Options FRAMES_QUEUED = {{"1", "1"}, {"2", "2"}, {"0", "Unlimited"}};
const Options JOB_SLEEP = {{"auto", "Auto"}, {"on", "Sleep"}, {"off", "Spin"}};
const Options LOW_VRAM = {{"auto", "Auto"}, {"on", "On"}, {"off", "Off"}};

bool has_option(const Options &options, const std::string &v) {
    for (auto &o : options) if (o.first == v) return true;
    return false;
}

// a config value limited to its options (Python: value if value in (...) else default)
std::string config_choice(const State &state, const std::string &key, const std::string &fallback, const Options &options) {
    const Value *v = state.config.get(key);
    std::string s = v ? (v->kind == Value::String ? v->s : text_of(*v)) : fallback;
    if (v && v->kind == Value::Bool) s = v->b ? "True" : "False";   // str() of a Python bool
    return has_option(options, s) ? s : fallback;
}

Value page_performance(const State &state) {
    const std::string p = "native:performance:";
    Value page = array();
    page.items.push_back(label(p + "intro", "\xe2\x98\x85 = recommended setting.", DIM, BG, 9));

    Value rate = array();
    const Value *screen_hz = state.specs.get("screen_hz");   // the window's screen (Auto setup's look at the PC), else the OS
    const int hz = screen_hz && screen_hz->kind == Value::Int && screen_hz->i > 1 ? (int)screen_hz->i : un_monitor_refresh_hz();
    rate.items.push_back(row(p + "row:fps_limit", "Frame rate limit",
                             std::string("60 FPS is what the games were designed for. Higher settings run smoother but are "
                                         "experimental; if a game starts running too fast or ") +
                                 (is_tlou(state) ? "something looks wrong" : "Nate falls through the world") + ", set it "
                             "back to 60. Using VSync, the smoothest choice is your monitor's refresh rate (" +
                                 std::to_string(hz) + " Hz).",
                             choice(p + "fps_limit", ini_value(state, "fps_limit"), fps_options(), "60")));
    rate.items.push_back(separator());
    rate.items.push_back(row(p + "row:frames_queued", "Frames queued",
                             std::string("Use 1. With 2, busy scenes can squeeze out a little extra FPS") +
                                 (is_tlou(state) ? "."
                                                 : ", but in Uncharted 2 it makes characters stand slightly off the ground."),
                             choice(p + "frames_queued", ini_value(state, "frames_queued"), FRAMES_QUEUED, "1")));
    page.items.push_back(section(p + "rate", "Frame rate", std::move(rate)));

    Value cpu = array();
    const Value async = ini_value(state, "async_shaders");
    cpu.items.push_back(row(p + "row:async_shaders", "Build shaders in the background",
                            "Keep this on: new areas then stutter less while their shaders are prepared.",
                            toggle(p + "async_shaders", async.kind == Value::String && async.s == "1")));
    cpu.items.push_back(separator());
    const Value *settings = game_settings(state);
    const Value *mt = settings ? settings->get("multithreaded") : nullptr;
    cpu.items.push_back(row(p + "row:multithreaded", "Render on two threads (experimental)",
                            is_tlou(state)
                                ? "Moves frame preparation onto a second CPU core. The Last of Us keeps the processor busy, "
                                  "so this is on by default; pair it with Frames queued at 1. If loading screens hang, "
                                  "disable it."
                                : "Moves frame preparation onto a second CPU core. That pays off when the processor is the "
                                  "bottleneck, which happens mostly in Uncharted 2 and 3; Uncharted 3 enables it by "
                                  "default, and it should be paired with Frames queued at 1. If loading screens hang, "
                                  "disable it. Drake's Fortune ignores this setting.",
                            toggle(p + "multithreaded", mt && mt->truthy())));
    if (!is_tlou(state)) {   // the Collection's own helper threads (patch_tables.cpp)
    cpu.items.push_back(separator());
#ifdef __APPLE__
    const char *waiting = "Decides what the game's helper threads do between tasks. With Sleep they pause, saving "
                          "power and leaving the processor to the rest of the game. With Spin they keep their cores "
                          "busy as the PS4 does, which can cost frames on a Mac. Auto always chooses Sleep on a Mac.";
#else
    const char *waiting = "Decides what the game's helper threads do between tasks. With Sleep they pause, saving "
                          "power and keeping 4 to 6 core processors quick. With Spin they keep their cores busy "
                          "as the PS4 does, which runs smoother on processors with many cores. Auto chooses Spin "
                          "for Uncharted 1 when there are 8 or more threads (for smoother camera motion) and Sleep "
                          "for Uncharted 2 and 3.";
#endif
    cpu.items.push_back(row(p + "row:job_sleep", "Waiting game threads", waiting,
                            choice(p + "job_sleep", Value::text(config_choice(state, "job_sleep", "auto", JOB_SLEEP)),
                                   JOB_SLEEP, "auto")));
    }
    page.items.push_back(section(p + "cpu", "Processor", std::move(cpu)));

    // the section keeps its id ("vram"): pages that move its rows look it up by that. Lower video memory use: read by
    // the game (vk_low_vram.h); Auto, the default, is what the game does with no setting
    Value vram = array();
    vram.items.push_back(row(p + "row:low_vram", "Lower video memory use",
                             "Keeps smaller memory reserves on the graphics card. Resolution, textures and effects stay "
                             "the same. On a 4 GB card, Uncharted 3 multiplayer then stayed at 60 FPS instead of "
                             "dropping to 20-30. Auto turns it on for dedicated graphics cards with 4.5 GB or less; "
                             "integrated graphics keep the full reserves unless this is set to On.",
                             choice(p + "low_vram", Value::text(config_choice(state, "low_vram", "auto", LOW_VRAM)),
                                    LOW_VRAM, "auto")));
    // above 60 FPS, a note in gold (Python's update_fps_note: int(limit) > 60)
    const std::string limit = text_of(ini_value(state, "fps_limit"));
    char *end = nullptr;
    const long fps = limit.empty() ? 60 : std::strtol(limit.c_str(), &end, 10);
    if (fps > 60)
        vram.items.push_back(label(p + "fps_note", "Limit raised to " + limit + " FPS; your monitor runs at " +
                                   std::to_string(hz) + " Hz. A game picks this up when it next starts.", GOLD, CARD, 9));
    page.items.push_back(section(p + "vram", "Video memory", std::move(vram)));
    return page;
}

bool act_performance(const std::string &id, const std::string &kind, const Value &value, Changes &changes) {
    const std::string p = "native:performance:";
    if (id.compare(0, p.size(), p) != 0) return false;
    const std::string key = id.substr(p.size());
    const std::string v = text_of(value);
    if (kind == "choice") {
        if (key == "fps_limit" && has_option(fps_options(), v)) changes.ini.set(key, Value::text(v));
        else if (key == "frames_queued" && has_option(FRAMES_QUEUED, v)) changes.ini.set(key, Value::text(v));
        else if (key == "job_sleep" && has_option(JOB_SLEEP, v)) changes.config.set(key, Value::text(v));
        else if (key == "low_vram" && has_option(LOW_VRAM, v)) changes.config.set(key, Value::text(v));
        else return false;
        return true;
    }
    if (kind == "toggle") {
        if (key == "async_shaders") changes.ini.set(key, Value::text(value.truthy() ? "1" : "0"));
        else if (key == "multithreaded") changes.game.set(key, Value::boolean(value.truthy()));
        else return false;
        return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------ display

// a section's items with a separator between two rows that follow each other (a note between them breaks it)
Value with_separators(std::vector<Value> entries) {
    Value items = array();
    bool after_row = false;
    for (auto &e : entries) {
        const bool is_row = e.get("t") && e.get("t")->s == "row";
        if (is_row && after_row) items.items.push_back(separator());
        after_row = is_row;
        items.items.push_back(std::move(e));
    }
    return items;
}

// a native text call (0 ok) as a string
template <typename Call> std::string native_text(Call call) {
    std::string out(1 << 16, '\0');
    if (call(&out[0], (int)out.size()) != 0) return "";
    out.resize(std::strlen(out.c_str()));
    return out;
}

Options rows_of(const std::string &text) {
    Options rows;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(at, end - at);
        const size_t tab = line.find('\t');
        if (tab != std::string::npos) rows.push_back({line.substr(0, tab), line.substr(tab + 1)});
        else if (!line.empty()) rows.push_back({line, ""});   // a one-column table (temporal_upscalers)
        at = end + 1;
    }
    return rows;
}

Options display_table(const char *name) {
    return rows_of(native_text([&](char *o, int c) { return un_display_table(name, o, c); }));
}

std::wstring widen_utf8(const std::string &s) {
    std::wstring w;
    for (size_t i = 0; i < s.size();) {   // UTF-8 to UTF-16 (the launcher folder's path)
        unsigned c = (unsigned char)s[i], n = c < 0x80 ? 0 : c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        unsigned v = n == 0 ? c : n == 1 ? c & 0x1f : n == 2 ? c & 0x0f : c & 0x07;
        for (unsigned k = 1; k <= n && i + k < s.size(); ++k) v = v << 6 | ((unsigned char)s[i + k] & 0x3f);
        i += n + 1;
        if (v >= 0x10000) { v -= 0x10000; w += (wchar_t)(0xd800 + (v >> 10)); w += (wchar_t)(0xdc00 + (v & 0x3ff)); }
        else w += (wchar_t)v;
    }
    return w;
}

std::string str_or(const Value *v, const std::string &fallback) {
    return v ? text_of(*v) : fallback;
}

// the ini value of `key` as Python's ini.get(key, default) gives it (a missing key: the default)
std::string ini_text(const State &state, const std::string &key, const std::string &fallback) {
    const Value *v = state.ini.get(key);
    return v ? text_of(*v) : fallback;
}

std::string ini_default(const std::string &key) {
    for (auto &row : settings_table("ini_defaults"))
        if (row.first == key) return row.second;
    return "";
}

// upscaling_choice(ini) and anti_aliasing_choice(ini, settings) of the launcher
std::string upscaling_of(const State &state) {
    const std::string upscaler = ini_text(state, "upscaler", ini_default("upscaler")), fsr1 = ini_text(state, "fsr1", "0");
    return native_text([&](char *o, int c) { return un_upscaling_choice(upscaler.c_str(), fsr1.c_str(), o, c); });
}
std::string anti_aliasing_of(const State &state, const Value *settings) {
    const std::string upscaler = ini_text(state, "upscaler", ini_default("upscaler"));
    const std::string aa = settings ? str_or(settings->get("aa"), "") : "";
    return native_text([&](char *o, int c) { return un_anti_aliasing_choice(upscaler.c_str(), aa.c_str(), o, c); });
}
bool temporal_upscaler(const std::string &u) {
    for (auto &row : display_table("temporal_upscalers"))
        if (row.first == u) return true;
    return false;
}

// (render size, output size or "") as game_sizes(settings, upscaling)
std::pair<std::string, std::string> sizes_of(const Value *settings, const std::string &upscaling) {
    const std::string resolution = settings ? str_or(settings->get("resolution"), "") : "";
    const std::string aspect = settings ? str_or(settings->get("aspect"), "16:9") : "16:9";
    const std::string upscale = settings ? str_or(settings->get("upscale"), "off") : "off";
    const std::string t = native_text([&](char *o, int c) {
        return un_game_sizes(resolution.c_str(), aspect.c_str(), upscale.c_str(), upscaling.c_str(), o, c);
    });
    const size_t tab = t.find('\t');
    return tab == std::string::npos ? std::make_pair(t, std::string()) : std::make_pair(t.substr(0, tab), t.substr(tab + 1));
}

std::string times(std::string size) {   // "1920x1080" -> "1920 × 1080"
    const size_t x = size.find('x');
    return x == std::string::npos ? size : size.substr(0, x) + " \xc3\x97 " + size.substr(x + 1);
}

// a box of controls (a Tk frame of the row's control): its items carry how they were packed
Value box(const std::string &id, const char *dir, Value items) {
    Value b = Value::object();
    b.set("t", Value::text("box"));
    b.set("dir", Value::text(dir));
    b.set("id", Value::text(id));
    b.set("items", std::move(items));
    b.set("bg", Value::text(CARD));
    return b;
}
Value packed(Value item, const char *side) {
    item.set("side", Value::text(side));
    item.set("fill", Value::text("none"));
    item.set("expand", Value::boolean(false));
    return item;
}
Value chip(const std::string &id, bool on, const std::string &text) {
    Value c = Value::object();
    c.set("t", Value::text("chip"));
    c.set("id", Value::text(id));
    c.set("v", Value::boolean(on));
    c.set("text", Value::text(text));
    return c;
}

// a choice from the game's settings file (ini_choice): its value, else the default, else null
Value ini_choice_value(const State &state, const std::string &key) {
    if (const Value *v = state.ini.get(key)) return *v;
    for (auto &row : settings_table("ini_defaults"))
        if (row.first == key) return Value::text(row.second);
    return Value::null();
}

const Options DISPLAY_MODES = {{"windowed", "Windowed"}, {"borderless", "Borderless"}, {"fullscreen", "Fullscreen"}};
const Options SHARPENING = {{"off", "Off"}, {"25", "25%"}, {"50", "50%"}, {"75", "75%"}, {"100", "100%"}};
const Options OVERLAY_ITEMS = {{"overlay_fps", "FPS"}, {"overlay_frametime", "Frame time"}, {"overlay_gpu", "GPU"},
                               {"overlay_cpu", "CPU"}, {"overlay_ram", "RAM"}, {"overlay_vram", "VRAM"},
                               {"overlay_upscaler", "Upscaler"}};
const Options OVERLAY_CORNER = {{"0", "Top left"}, {"1", "Top right"}, {"2", "Bottom left"}, {"3", "Bottom right"}};
const Options OVERLAY_LAYOUT = {{"0", "One line"}, {"1", "Stacked"}};
const Options OVERLAY_SCALE = {{"75", "75%"}, {"100", "100%"}, {"125", "125%"}, {"150", "150%"}, {"200", "200%"}};
const Options OVERLAY_OPACITY = {{"0", "None"}, {"25", "25%"}, {"50", "50%"}, {"75", "75%"}, {"100", "100%"}};
const Options ANTI_ALIASING = {{"off", "Off"}, {"taa", "TAA"}};

Options upscaling_options(const State &state) {
    const std::wstring root = widen_utf8(state.root);
    return rows_of(native_text([&](char *o, int c) { return un_upscaling_options(port::arg(root).c_str(), o, c); }));
}

std::vector<Value> auto_setup_rows(const State &state);                 // auto setup, below
bool auto_setup(const State &state, Changes &changes);

Value page_display(const State &state) {
    const std::string p = "native:display:";
    const Value *settings = game_settings(state);
    const std::string aspect = settings ? str_or(settings->get("aspect"), "16:9") : "16:9";
    const std::string upscaling = upscaling_of(state);
    const auto sizes = sizes_of(settings, upscaling);
    Value page = array();

    std::vector<Value> res;
    res.push_back(row(p + "row:aspect", "Aspect ratio",
                      "In Borderless or Fullscreen, 21:9 and 32:9 ultrawide screens show extra picture at the left "
                      "and right while keeping the vertical view of 16:9. 16:10 fills the screen too and reveals "
                      "more at the top and bottom (on the Steam Deck, 800p means 1280x800).",
                      choice(p + "aspect", Value::text(aspect), display_table("aspects"), "")));
    const Options resolutions = rows_of(native_text([&](char *o, int c) { return un_resolution_options(aspect.c_str(), o, c); }));
    res.push_back(row(p + "row:resolution", "Resolution",
                      std::string("Higher means a sharper image and more work for the graphics card; the PS4 itself ran at "
                                  "1080p. When upscaling is on, the game works on a smaller image and scales it up to this "
                                  "size. Crashes above 1080p? Drop back to 1080p. ") +
                          (is_tlou(state) ? "Any size other than 1080p needs update 1.11; without it the game renders at 1080p."
                                          : "Drake's Fortune caps its own image at 1620p and scales up beyond that."),
                      choice(p + "resolution", settings && settings->get("resolution") ? *settings->get("resolution")
                                                                                       : Value::null(),
                             resolutions, "")));
    if (sizes.second.empty())   // with upscaling, the quality row's note shows the sizes instead
        res.push_back(label(p + "render_size", "Render size: " + times(sizes.first), GOLD, CARD, 9));
    res.push_back(row(p + "row:upscaling", "Upscaling",
                      std::string("For higher FPS, each frame is made at a lower resolution and then scaled up") +
                          (is_tlou(state) ? ". " : "; the HUD and menus are still drawn at full resolution. ") +
                      "FSR 1 costs the least and runs on every card. "
                      "FSR 3.1, FSR 4 (newer cards; on Windows AMD Radeon only) and DLSS (NVIDIA RTX cards) also "
                      "reuse information from previous frames, "
                      "which adds detail and handles anti-aliasing for you. You can switch it in the in-game menu "
                      "as well.",
                      choice(p + "upscaling", Value::text(upscaling), upscaling_options(state), "")));
    if (upscaling != "off") {   // the quality row, with an upscaler only
        Options presets;
        for (auto &row : display_table("upscale_presets")) {
            if (upscaling == "fsr1" && row.first == "off") continue;   // FSR 1 has no Native AA
            presets.push_back(row.first == "off" ? std::make_pair(row.first, std::string(upscaling == "dlss" ? "DLAA" : "Native AA"))
                                                 : row);
        }
        Value inner = array();
        inner.items.push_back(packed(choice(p + "upscale", settings && settings->get("upscale") ? *settings->get("upscale")
                                                                                            : Value::text("off"),
                                            presets, ""), "top"));
        if (!sizes.second.empty())
            inner.items.push_back(packed(label(p + "upscale_note", "Rendering at " + times(sizes.first) + ", scaled up to " +
                                               times(sizes.second), GOLD, CARD, 9), "top"));
        res.push_back(row(p + "row:upscale", "Upscaling quality",
                          "The internal image as a fraction of the resolution's width and height: Quality 1/1.5, "
                          "Balanced 1/1.7, Performance 1/2, Ultra Performance 1/3. Native AA (DLAA with DLSS) keeps "
                          "the full resolution and is used purely for anti-aliasing.",
                          box(p + "upscale_box", "v", std::move(inner))));
    }
    Value aa = choice(p + "aa", Value::text(anti_aliasing_of(state, settings)), ANTI_ALIASING, "");
    aa.set("en", Value::boolean(!temporal_upscaler(upscaling)));
    res.push_back(row(p + "row:aa", "Anti-aliasing",
                      "Cleans up stair-stepped, flickering edges. Only used with upscaling Off or FSR 1, since FSR "
                      "3.1, FSR 4 and DLSS include their own.", aa));
    page.items.push_back(section(p + "resolution", "Resolution and upscaling", with_separators(std::move(res))));

    std::vector<Value> picture;
    picture.push_back(row(p + "row:display_mode", "Display mode",
                          "Play in a regular window, in a borderless window (fast to Alt+Tab out of) or in "
                          "fullscreen. The controller keeps playing while the mouse is used in another window.",
                          choice(p + "display_mode", ini_choice_value(state, "display_mode"), DISPLAY_MODES, "")));
    picture.push_back(row(p + "row:vsync", "VSync", "Keep on to avoid tearing, where the image splits along a line "
                                                    "while the camera turns.",
                          toggle(p + "vsync", ini_text(state, "vsync", "0") == "1")));
    const std::string sharp = ini_text(state, "rcas", "1") == "1" ? ini_text(state, "rcas_strength", "75") : "off";
    picture.push_back(row(p + "row:sharpening", "Sharpening", "Sharpens the final frame using AMD FidelityFX RCAS.",
                          choice(p + "sharpening", Value::text(sharp), SHARPENING, "")));
    page.items.push_back(section(p + "picture", "Picture", with_separators(std::move(picture))));

    std::vector<Value> counter;
    counter.push_back(row(p + "row:show_fps", "Show performance counter",
                          "Puts a small overlay with FPS, temperatures and memory use in a screen corner. You can "
                          "also adjust it while playing: press Insert and go to the Overlay tab.",
                          toggle(p + "show_fps", ini_text(state, "show_fps", "0") == "1")));
    Value chips = array();
    for (auto &item : OVERLAY_ITEMS)
        chips.items.push_back(packed(chip(p + item.first, ini_text(state, item.first, ini_default(item.first)) == "1",
                                          item.second), "left"));
    counter.push_back(row(p + "row:overlay_items", "Items shown",
                          "Pick any combination of frame rate, frame time (ms), graphics card and processor with "
                          "their temperatures, and memory use. Turning all of them off leaves just an empty box.",
                          box(p + "overlay_items", "h", std::move(chips))));
    counter.push_back(row(p + "row:overlay_corner", "Counter corner", "Screen corner for the counter.",
                          choice(p + "overlay_corner", ini_choice_value(state, "overlay_corner"), OVERLAY_CORNER, "")));
    counter.push_back(row(p + "row:overlay_layout", "Counter layout", "All items in a single row, or stacked one below "
                                                                      "another.",
                          choice(p + "overlay_layout", ini_choice_value(state, "overlay_layout"), OVERLAY_LAYOUT, "")));
    counter.push_back(row(p + "row:overlay_scale", "Counter size", "Scales the counter's text.",
                          choice(p + "overlay_scale", ini_choice_value(state, "overlay_scale"), OVERLAY_SCALE, "")));
    counter.push_back(row(p + "row:overlay_opacity", "Counter background",
                          "Darkness of the panel behind the counter; None draws the text directly over the game.",
                          choice(p + "overlay_opacity", ini_choice_value(state, "overlay_opacity"), OVERLAY_OPACITY, "")));
    page.items.push_back(section(p + "counter", "Performance counter", with_separators(std::move(counter))));
    return page;
}

// What a click on DISPLAY changes: the launcher's change_aspect / change_resolution / change_upscaling /
// change_anti_aliasing / change_sharpening and the plain settings-file values, as settings changes.
bool act_display(const State &state, const std::string &id, const std::string &kind, const Value &value, Changes &changes) {
    const std::string p = "native:display:";
    if (id.compare(0, p.size(), p) != 0) return false;
    const std::string key = id.substr(p.size()), v = text_of(value);
    const Value *settings = game_settings(state);
    auto in = [](const Options &o, const std::string &x) { return has_option(o, x); };
    if (kind == "choice") {
        if (key == "aspect" && in(display_table("aspects"), v)) changes.game.set("aspect", Value::text(v));
        else if (key == "resolution") {
            const std::string aspect = settings ? str_or(settings->get("aspect"), "16:9") : "16:9";
            if (!in(rows_of(native_text([&](char *o, int c) { return un_resolution_options(aspect.c_str(), o, c); })), v))
                return false;
            changes.game.set("resolution", Value::text(v));
            changes.game.set("preset", Value::text("custom"));
        } else if (key == "upscaling" && in(upscaling_options(state), v)) {
            const std::string aa = anti_aliasing_of(state, settings);   // kept for Off and FSR 1
            changes.game.set("aa", Value::text(aa));
            if (v == "fsr1" && (settings ? str_or(settings->get("upscale"), "off") : "off") == "off")
                changes.game.set("upscale", Value::text("quality"));
            changes.ini.set("fsr1", Value::text(v == "fsr1" ? "1" : "0"));
            changes.ini.set("upscaler", Value::text(temporal_upscaler(v) ? v : aa));
        } else if (key == "upscale" && in(display_table("upscale_presets"), v) && !(v == "off" && upscaling_of(state) == "fsr1"))
            changes.game.set("upscale", Value::text(v));   // FSR 1 shows no Native AA
        else if (key == "aa" && in(ANTI_ALIASING, v) && !temporal_upscaler(upscaling_of(state))) {
            changes.game.set("aa", Value::text(v));
            changes.ini.set("upscaler", Value::text(v));
        } else if (key == "sharpening" && in(SHARPENING, v)) {
            if (v == "off") changes.ini.set("rcas", Value::text("0"));
            else { changes.ini.set("rcas_strength", Value::text(v)); changes.ini.set("rcas", Value::text("1")); }
        } else if (key == "display_mode" && in(DISPLAY_MODES, v)) changes.ini.set(key, Value::text(v));
        else if (key == "overlay_corner" && in(OVERLAY_CORNER, v)) changes.ini.set(key, Value::text(v));
        else if (key == "overlay_layout" && in(OVERLAY_LAYOUT, v)) changes.ini.set(key, Value::text(v));
        else if (key == "overlay_scale" && in(OVERLAY_SCALE, v)) changes.ini.set(key, Value::text(v));
        else if (key == "overlay_opacity" && in(OVERLAY_OPACITY, v)) changes.ini.set(key, Value::text(v));
        else return false;
        return true;
    }
    if (kind == "toggle" && (key == "vsync" || key == "show_fps")) {
        changes.ini.set(key, Value::text(value.truthy() ? "1" : "0"));
        return true;
    }
    if (kind == "chip" && has_option(OVERLAY_ITEMS, key)) {
        changes.ini.set(key, Value::text(value.truthy() ? "1" : "0"));
        return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------ quick setup
// Quality preset cards. Credit: the iGPU card, its settings and the integrated-GPU classification come from
// memeguyoffical's PR #223.

const char *const TEXT = "#f2efe8";
const char *const PRESET_ORDER[] = {"igpu", "low", "medium", "high", "ultra"};

struct Preset {
    std::string name, title, summary, detail, resolution, upscale;
    std::vector<std::pair<std::string, std::string>> values;
};

// config.cpp's presets table: name, title, summary, detail, resolution, upscale, values ("key=value;...")
std::vector<Preset> presets() {
    std::vector<Preset> list;
    std::string text(1 << 16, '\0');
    if (un_settings_table("presets", &text[0], (int)text.size()) != 0) return list;
    text.resize(std::strlen(text.c_str()));
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::vector<std::string> f;
        const std::string line = text.substr(at, end - at);
        size_t a = 0;
        while (true) {
            const size_t t = line.find('\t', a);
            f.push_back(line.substr(a, t == std::string::npos ? std::string::npos : t - a));
            if (t == std::string::npos) break;
            a = t + 1;
        }
        if (f.size() == 7) {
            Preset p{f[0], f[1], f[2], f[3], f[4], f[5], {}};
            size_t b = 0;
            while (b < f[6].size()) {
                size_t e = f[6].find(';', b);
                if (e == std::string::npos) e = f[6].size();
                const std::string pair = f[6].substr(b, e - b);
                const size_t eq = pair.find('=');
                if (eq != std::string::npos) p.values.push_back({pair.substr(0, eq), pair.substr(eq + 1)});
                b = e + 1;
            }
            list.push_back(p);
        }
        at = end + 1;
    }
    return list;
}

const Preset *preset_named(const std::vector<Preset> &list, const std::string &name) {
    for (auto &p : list) if (p.name == name) return &p;
    return nullptr;
}

// Python's str.title() for the preset titles (ASCII words)
std::string title_case(const std::string &s) {
    std::string o = s;
    bool start = true;
    for (auto &c : o) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (letter) c = start ? (char)std::toupper((unsigned char)c) : (char)std::tolower((unsigned char)c);
        start = !letter;
    }
    return o;
}

// the selected game's name (system.cpp's GAMES table)
std::string game_name(const State &state) {
    const Value *game = state.config.get("game");
    std::string text(1 << 16, '\0');
    if (!game || un_system_tables(&text[0], (int)text.size()) != 0) return "";
    Value tables;
    if (!json::parse(text.c_str(), tables)) return "";
    if (const Value *games = tables.get("GAMES"))
        for (auto &g : games->items)
            if (const Value *k = g.get("key"))
                if (k->s == game->s) return g.get("name") ? g.get("name")->s : "";
    return "";
}

Value card_text(const std::string &text, const char *fg, int size, bool bold, bool serif) {
    Value t = Value::object();
    t.set("text", Value::text(text));
    t.set("fg", Value::text(fg));
    t.set("size", Value::integer(size));
    t.set("bold", Value::boolean(bold));
    t.set("serif", Value::boolean(serif));
    return t;
}

Value button(const std::string &id, const std::string &text, const char *kind);   // with TOOLS' buttons
Value bold_label(const std::string &id, const std::string &text, const char *fg);

// the step-by-step setups' marks: a green check (good), a red X (bad), the step's number (now / to do)
const char *const OK_GREEN = "#5fb36a";
const char *const BAD_RED = "#c4553f";
Value status_mark(const std::string &id, const std::string &state, int number) {
    Value s = Value::object();
    s.set("t", Value::text("status"));
    s.set("id", Value::text(id));
    s.set("state", Value::text(state));   // ok | bad | now | todo | none
    s.set("n", Value::integer(number));
    return s;
}
// A rounded inner panel (page.cpp NodeView::buildPanel): "accent" = the gold border of the step under way, "dim" =
// a darker plate for later steps; and an empty gap between parts.
Value panel(const std::string &id, std::vector<Value> items, bool accent = false, bool dim = false) {
    Value v = Value::object();
    v.set("t", Value::text("panel"));
    v.set("id", Value::text(id));
    Value list = array();
    for (auto &i : items) list.items.push_back(std::move(i));
    v.set("items", std::move(list));
    if (accent) v.set("accent", Value::boolean(true));
    if (dim) v.set("dim", Value::boolean(true));
    return v;
}
Value gap(int h) {
    Value v = Value::object();
    v.set("t", Value::text("gap"));
    v.set("h", Value::integer(h));
    return v;
}

// Items side by side (page.cpp NodeView::buildGrid): "weights" = each column's share of the width; more items than
// columns wrap into rows; the cells of a row are equally tall.
Value grid(const std::string &id, std::vector<Value> items, std::vector<double> weights) {
    Value v = Value::object();
    v.set("t", Value::text("grid"));
    v.set("id", Value::text(id));
    Value list = array(), w = array();
    for (auto &i : items) list.items.push_back(std::move(i));
    for (double d : weights) {
        Value f;
        f.kind = Value::Float;
        f.f = d;
        w.items.push_back(f);
    }
    v.set("items", std::move(list));
    v.set("weights", std::move(w));
    return v;
}
// a row's hint cut to its first sentence (the step's check line says the rest)
Value short_hint(Value row) {
    if (str_or(row.get("t"), "") != "row") return row;
    std::string h = str_or(row.get("hint"), "");
    // the first sentence end: ". " not after an abbreviation such as "e.g." or "i.e."
    size_t dot = h.find(". ");
    while (dot != std::string::npos && dot >= 3 && (h.compare(dot - 3, 3, "e.g") == 0 || h.compare(dot - 3, 3, "i.e") == 0))
        dot = h.find(". ", dot + 2);
    const size_t cut = std::min(dot, h.find('\n'));
    if (cut != std::string::npos) h = h.substr(0, cut + (h[cut] == '.' ? 1 : 0));
    row.set("hint", Value::text(h));
    return row;
}
Value heading(const std::string &id, const std::string &text, int size = 12) {
    Value h = label(id, text, "#f2efe8", CARD, size);
    h.set("bold", Value::boolean(true));
    return h;
}

// The layout of the setup steps, the multiplayer steps and OVERVIEW: on the left a narrow list (each entry a mark and a
// title; a clickable mark opens that entry; small headings group the entries), on the right the open entry in a
// gold-edged panel (its heading, its rows, its buttons).
struct RailEntry {
    std::string id, title, mark;   // id after the page's prefix (the mark's click), mark: ok | bad | now | todo
    int n = 0;                     // the number in the mark (0: none)
    bool click = false, current = false;
    std::string group;             // a small heading before this entry ("" = none)
};
void rail_page(std::vector<Value> &items, const std::string &p, const std::vector<RailEntry> &rail, const std::string &title,
               std::vector<Value> body, Value nav, double right = 3.4) {
    std::vector<Value> left;
    for (size_t i = 0; i < rail.size(); ++i) {
        const RailEntry &e = rail[i];
        if (!e.group.empty()) {
            if (i > 0) left.push_back(gap(4));
            left.push_back(label(p + "rail_group:" + e.group, e.group, MUTED, CARD, 8));
        }
        // the step's number, its title, and its mark on the right (a check once done), all centred on one line
        Value line = array();
        const char *ink = e.current ? GOLD : e.click ? "#f2efe8" : DIM;
        Value num = label(p + "rail_n:" + e.id, e.n > 0 ? std::to_string(e.n) : "", e.current ? GOLD : DIM, CARD, 10);
        num.set("w", Value::integer(14));
        num.set("lineh", Value::integer(24));
        line.items.push_back(packed(std::move(num), "left"));
        Value t = label(p + "rail_title:" + e.id, e.title, ink, CARD, 10);
        if (e.current) t.set("bold", Value::boolean(true));
        t.set("lineh", Value::integer(24));
        line.items.push_back(packed(std::move(t), "left"));
        Value mark = status_mark(p + e.id, e.mark, -1);   // no number in it: the number is on the left
        if (e.click) mark.set("click", Value::boolean(true));
        line.items.push_back(packed(std::move(mark), "right"));
        Value whole = box(p + "rail_line:" + e.id, "h", std::move(line));
        if (e.click) whole.set("click", Value::text(p + e.id));   // the whole line opens it, not only the mark
        left.push_back(std::move(whole));
    }
    // the open entry's header: Back as an arrow before its title, its other buttons (Check again, Next, Finish) on the
    // right of the same line
    Value head = array();
    for (auto &b : nav.items)
        if (str_or(b.get("text"), "") == "Back") {
            Value back = b;
            back.set("text", Value::text("\xe2\x86\x90"));   // a left arrow
            head.items.push_back(packed(std::move(back), "left"));
        }
    Value title_label = heading(p + "now_title", title, 13);
    title_label.set("lineh", Value::integer(40));   // centred on the buttons' line
    head.items.push_back(packed(std::move(title_label), "left"));
    for (auto &b : nav.items)
        if (str_or(b.get("text"), "") != "Back") head.items.push_back(packed(b, "right"));
    std::vector<Value> part;
    part.push_back(box(p + "nav", "h", std::move(head)));
    for (auto &b : body) part.push_back(short_hint(std::move(b)));
    std::vector<Value> cols;
    cols.push_back(panel(p + "rail_panel", std::move(left), false, true));
    cols.push_back(panel(p + "now_panel", std::move(part), true));
    items.push_back(grid(p + "rail_grid", std::move(cols), {1.0, right}));
}

// A setup's steps in that layout: every good step up to the first one that is not (the furthest reachable) keeps
// its check and opens with a click, also after going back; later ones are dim. `extra` entries follow the steps (the
// multiplayer account); while one of them is open (`other_title` not empty) no step is the current one.
struct StepLine { std::string title, state, reason; bool optional = false; };   // state: the step's check: ok | bad | none | now
void stepper(std::vector<Value> &items, const std::string &p, const std::vector<StepLine> &steps, int now,
             std::vector<Value> body, Value nav, double right = 3.4, std::vector<RailEntry> extra = {},
             const std::string &other_title = "") {
    const bool other = !other_title.empty();
    int reach = (int)steps.size() + 1;   // all good: none is the next one
    for (int i = 1; i <= (int)steps.size(); ++i)
        if (steps[i - 1].state != "ok" && !steps[i - 1].optional) { reach = i; break; }
    std::vector<RailEntry> rail;
    for (int i = 1; i <= (int)steps.size(); ++i) {
        const StepLine &s = steps[i - 1];
        const bool cur = i == now && !other;
        // every good step shows its check (also the last one, and also while another step is open)
        const bool done = !cur && s.state == "ok", open = !cur && !done && (i == reach || (s.optional && i < reach));
        RailEntry e;
        e.id = (done || open ? "goto:" : "rail_mark:") + std::to_string(i);
        e.title = s.title;
        e.mark = done ? "ok" : cur ? (s.state == "bad" ? "bad" : s.state == "ok" ? "ok" : "now")   // gone back to: still done
                              : open && s.state == "bad" ? "bad" : "todo";
        e.n = i;
        e.click = done || open;
        e.current = cur;
        if (i == 1) e.group = "STEPS";
        rail.push_back(e);
    }
    for (auto &e : extra) rail.push_back(e);
    const std::string title = other ? other_title
                                    : "Step " + std::to_string(now) + " of " + std::to_string(steps.size()) + "  \xc2\xb7  " +
                                          steps[now - 1].title;
    // in a step its rows have no title of their own (the step's heading names it): only the description, in its place
    if (!other)
        for (auto &b : body)
            if (str_or(b.get("t"), "") == "row") b.set("title", Value::text(""));
    rail_page(items, p, rail, title, std::move(body), std::move(nav), right);
}

// a number from launcher.json (the setups' step counters), else the fallback
long long config_num(const State &state, const std::string &key, long long fallback) {
    const Value *v = state.config.get(key);
    if (!v) return fallback;
    if (v->kind == Value::Int) return v->i;
    if (v->kind == Value::Float) return (long long)v->f;
    return fallback;
}

// SETUP's game and update steps: TOOLS actions (their ids stay "native:tools:<action>", so act_tools runs them)
struct SetupButton { const char *action, *label; };
const SetupButton SETUP_GAME[] = {{"choose_game_dir", "Change game folder"}, {"install_game_pkg", "Install from PKG"},
                                  {"check_game_files", "Check game files"}};
const SetupButton SETUP_UPDATE[] = {{"choose_update_folder", "Choose update folder"}, {"install_update_pkg", "Install from PKG"}};
// SETUP's section of The Last of Us Remastered (core.cpp pkg_call)
const SetupButton TLOU_GAME[] = {{"tlou_game_dir", "Change game folder"}, {"tlou_game_pkg", "Install from PKG"},
                                 {"tlou_check", "Check game files"}};
const SetupButton TLOU_UPDATE[] = {{"tlou_update_dir", "Choose update folder"}, {"tlou_update_pkg", "Install from PKG"}};
const SetupButton TLOU_DLC[] = {{"tlou_dlc_dir", "Add DLC folder"}, {"tlou_dlc_pkg", "Install from PKG"}, {"tlou_dlc_clear", "Clear"}};
// the DLC files' description: SETUP's DLC step and step 3 of the Multiplayer tabs
const char *const DLC_HINT = "Optional: the DLC map packs, looked for in your game folder first, then in a folder you "
                             "choose (RPCS3's dev_hdd0/game, any region), or installed from a DLC package (.pkg) with "
                             "its RAP licence.";
bool config_bool(const State &state, const std::string &key, bool fallback);   // with the Audio page
const Value &mp_of(const State &state, const char *game);   // with the Multiplayer pages
// SETUP's DLC step of the Collection: the Multiplayer tabs' own actions (their DLC files step uses the same choice)
const SetupButton U2_DLC[] = {{"u2mp_data_choose", "Choose folder"}, {"u2mp_dlc_choose", "Choose PKG"},
                              {"u2mp_dlc_rap", "Choose RAP"}, {"u2mp_dlc_install", "Install"}};
const SetupButton U3_DLC[] = {{"u3mp_rpcs3_choose", "Choose folder"}, {"u3mp_dlc_choose", "Choose PKG"},
                              {"u3mp_dlc_rap", "Choose RAP"}, {"u3mp_dlc_install", "Install"}};
template <size_t N> Value setup_buttons(const std::string &key, const SetupButton (&list)[N]) {
    Value line = array();
    for (auto &b : list)
        line.items.push_back(packed(button(std::string("native:tools:") + b.action, b.label, "secondary"), "left"));
    return box("native:setup:buttons:" + key, "h", std::move(line));
}

// Update 1.02: the first step of both Multiplayer tabs (the campaigns play without it; the multiplayer import and
// multiplayer starts need it, core.cpp update_ok). Its check is the core's "update" check (core.cpp check_update); its
// button is a TOOLS action, so act_tools runs it on any page. p: the page's prefix ("native:u3mp:").
std::vector<Value> update_rows(const State &state, const std::string &p) {
    std::vector<Value> rows;
    Value line = array();
    for (auto &b : SETUP_UPDATE)
        line.items.push_back(packed(button(std::string("native:tools:") + b.action, b.label, "secondary"), "left"));
    rows.push_back(row(p + "row:update", "Your update 1.02 folder (when needed)",
                       "Choose your own extracted update 1.02 folder, only if your game folder does not hold update 1.02 "
                       "already (the port's fixes need it; installed into the dump, it is found by itself). Its "
                       "version, region and files are checked. If your update dump is a package (.pkg), Install from PKG unpacks it.",
                       box(p + "buttons:update", "h", std::move(line))));
    if (const Value *t = state.tools.get("update"))
        if (!text_of(*t).empty()) rows.push_back(label(p + "line:update", text_of(*t), DIM, CARD, 9));
    return rows;
}

// the open step of a SETUP section: the saved one, never past the first of the two required steps that is not good
int setup_step_now(const State &state, const char *counter, bool game_ok, bool quality_ok) {
    return std::max(1, std::min((int)config_num(state, counter, 1), !game_ok ? 1 : !quality_ok ? 2 : 4));
}

Value page_setup(const State &state) {
    const std::string p = "native:setup:";
    const std::vector<Preset> list = presets();
    const Value *settings = game_settings(state);
    const std::string current = settings ? str_or(settings->get("preset"), "") : "";
    const Value *gpu = state.gpu.get("name"), *rec = state.gpu.get("recommended");
    const std::string gpu_name = gpu ? text_of(*gpu) : "", recommended = rec ? text_of(*rec) : "";

    // The first thing a new player sees: the setup, one step at a time: the game dump, a quality level, then the update
    // and the DLCs, which are optional (the campaigns need neither). The game step is checked (core.cpp setup_check): a
    // green check when it is good, a red X with the reason and what to do when it is not, and Next opens only after a
    // good step. Once set up, the same steps stay here as a list. The Collection and The Last of Us have a section each.
    const Value *steps = state.tools.get("steps");
    const Value none = Value::object();
    const Value &game_check = steps && steps->get("game_check") ? *steps->get("game_check") : none;
    const bool game_done = str_or(game_check.get("state"), "") == "ok";
    const bool complete = steps && steps->get("complete") && steps->get("complete")->truthy();
    const bool quality_done = is_tlou(state) || !current.empty();   // The Last of Us selected: Auto setup's step, no cards

    auto status_line = [&](const std::string &key, const Value &check) {
        std::vector<Value> out;
        const std::string st = check.get("absent") ? "none" : str_or(check.get("state"), "none"), reason = str_or(check.get("reason"), "");   // absent: optional files
        Value line = array();
        line.items.push_back(packed(status_mark(p + "mark:" + key, st, 0), "left"));
        Value why = label(p + "why:" + key, reason, st == "ok" ? OK_GREEN : st == "bad" ? BAD_RED : MUTED, CARD, 10);
        line.items.push_back(packed(std::move(why), "left"));
        out.push_back(box(p + "status:" + key, "h", std::move(line)));
        const std::string detail = str_or(check.get("detail"), "");
        if (!detail.empty()) {
            Value d = label(p + "detail:" + key, detail, DIM, CARD, 9);
            d.set("mono", Value::boolean(true));
            out.push_back(std::move(d));
        }
        return out;
    };
    auto game_step = [&](std::vector<Value> &items) {
        items.push_back(row(p + "row:game", "Your game folder",
                            "Choose your own dump of Uncharted: The Nathan Drake Collection from your PS4 or PS5: the "
                            "folder that holds eboot.bin and sce_sys. The launcher checks its title and every game file "
                            "against the retail listing, so a dump that is short a file is caught now, not in "
                            "chapter 8. Is your dump a package (.pkg)? Install from PKG unpacks it into a folder and uses that.",
                            setup_buttons("game", SETUP_GAME)));
        if (const Value *t = state.tools.get("game_dir"))
            if (!text_of(*t).empty()) items.push_back(label(p + "line:game_dir", text_of(*t), DIM, CARD, 9));
        for (auto &v : status_line("game", game_check)) items.push_back(std::move(v));
    };
    auto quality_step = [&](std::vector<Value> &items) {   // Auto setup, then one row of cards, the chosen one's text
        for (auto &v : auto_setup_rows(state)) items.push_back(std::move(v));
        items.push_back(separator());   // the preset cards below: a choice of their own
        if (!recommended.empty()) {
            const Preset *r = preset_named(list, recommended);
            items.push_back(label(p + "intro", "Best match for your " + gpu_name + ": " +
                                                   (recommended == "igpu" ? std::string("iGPU") : r ? title_case(r->title) : recommended) +
                                                   ". Every setting stays adjustable on the Video tab.", MUTED, CARD, 9));
        }
        Value line = array();
        std::string detail;
        for (const char *name : PRESET_ORDER) {
            const Preset *preset = preset_named(list, name);
            if (!preset) continue;
            const bool selected = current == name;
            if (selected) detail = preset->detail;
            Value texts = array();
            texts.items.push_back(card_text(preset->title, selected ? GOLD : TEXT, 12, true, true));   // MEDIUM fits on one line
            texts.items.push_back(card_text(preset->summary, MUTED, 9, false, false));
            if (recommended == name) texts.items.push_back(card_text("RECOMMENDED", GOLD, 7, true, false));   // gold on the dark card
            Value card = Value::object();
            card.set("t", Value::text("card"));
            card.set("id", Value::text(p + "preset:" + name));
            card.set("texts", std::move(texts));
            card.set("click", Value::boolean(true));
            card.set("dclick", Value::boolean(false));
            card.set("selected", Value::boolean(selected));
            line.items.push_back(std::move(card));
        }
        items.push_back(box(p + "presets", "h", std::move(line)));
        items.push_back(label(p + "custom_note", !detail.empty() ? detail
                                                  : current == "auto"
                                                      ? std::string("Auto setup picked the settings for this PC (its result is above). "
                                                                    "A card sets a preset instead.")
                                                      : game_name(state) + " uses custom settings you changed yourself.",
                              MUTED, CARD, 9));
    };

    Value page = array();
    auto add_section = [&](const std::string &key, const std::string &title, std::vector<Value> &items) {
        Value list_items = array();
        for (auto &i : items) list_items.items.push_back(std::move(i));
        page.items.push_back(section(p + key, title, std::move(list_items)));
    };

    auto step_text = [&](std::vector<Value> &items, const std::string &key, const std::string &text) {
        items.push_back(label(p + key, text, MUTED, CARD, 9));
    };
    auto update_step = [&](std::vector<Value> &items) {
        for (auto &r : update_rows(state, p)) items.push_back(std::move(r));
        const Value &check = steps && steps->get("update_check") ? *steps->get("update_check") : none;
        for (auto &v : status_line("update", check)) items.push_back(std::move(v));
    };
    auto any_dlc = [&] {
        for (auto &[key, check] : {std::pair<const char *, const char *>{"u2", "rdata"}, {"u3", "rpcs3"}}) {
            const Value *checks = mp_of(state, key).get("checks"), *c = checks ? checks->get(check) : nullptr;
            if (c && !c->get("absent")) return true;
        }
        return false;
    };
    auto dlc_step = [&](std::vector<Value> &items) {   // the choices of the Multiplayer tabs' DLC files steps
        step_text(items, "dlc_text", std::string(DLC_HINT) + " They belong to the multiplayer: press Import on the "
                                     "game's Multiplayer tab after adding one.");
        auto game = [&](const char *key, const char *title, const char *check, Value buttons) {
            items.push_back(bold_label(p + "dlc_title:" + key, title, TEXT));
            items.push_back(std::move(buttons));
            const Value *checks = mp_of(state, key).get("checks");
            for (auto &v : status_line(std::string("dlc_") + key, checks && checks->get(check) ? *checks->get(check) : none))
                items.push_back(std::move(v));
        };
        game("u2", "Uncharted 2: Among Thieves", "rdata", setup_buttons("dlc_u2", U2_DLC));
        items.push_back(separator());
        game("u3", "Uncharted 3: Drake's Deception", "rpcs3", setup_buttons("dlc_u3", U3_DLC));
    };

    // The Last of Us Remastered: a game of its own, with the same steps and the same ways to install it
    const Value *tlou_state = state.tools.get("tlou");
    const Value &lines = tlou_state && tlou_state->kind == Value::Object ? *tlou_state : none;
    auto check_of = [&](const char *key) -> const Value & { return lines.get(key) ? *lines.get(key) : none; };
    auto tlou_line = [&](std::vector<Value> &items, const std::string &key) {
        const std::string s = str_or(lines.get(key), "");
        if (!s.empty()) items.push_back(label(p + "line:tlou_" + key, s, DIM, CARD, 9));
    };
    auto tlou_game_step = [&](std::vector<Value> &items) {
        items.push_back(row(p + "row:tlou_game", "Your game folder",
                            "Choose your own dump of The Last of Us Remastered from your PS4 or PS5: the folder that holds "
                            "eboot.bin and sce_sys. The launcher checks every game file. Is your dump a package (.pkg)? "
                            "Install from PKG unpacks it into a folder and uses that.",
                            setup_buttons("tlou_game", TLOU_GAME)));
        tlou_line(items, "game_dir");
        for (auto &v : status_line("tlou_game", check_of("game_check"))) items.push_back(std::move(v));
    };
    auto tlou_quality_step = [&](std::vector<Value> &items) {
        step_text(items, "tlou_quality_text", "Pick the frame rate the game aims for. The resolution, upscaling and every other "
                                                "setting are on the Video tab.");
        Value line = array();
        const std::string fps = str_or(lines.get("fps"), "60");
        for (auto &[value, title, text] : {std::array<const char *, 3>{"60", "60 FPS", "Smooth, for most PCs"},
                                           std::array<const char *, 3>{"30", "30 FPS", "Steady on a slower PC"}}) {
            const bool selected = fps == value;
            Value texts = array();
            texts.items.push_back(card_text(title, selected ? GOLD : TEXT, 12, true, true));
            texts.items.push_back(card_text(text, MUTED, 9, false, false));
            Value card = Value::object();
            card.set("t", Value::text("card"));
            card.set("id", Value::text(p + "tlou_fps:" + value));
            card.set("texts", std::move(texts));
            card.set("click", Value::boolean(true));
            card.set("dclick", Value::boolean(false));
            card.set("selected", Value::boolean(selected));
            line.items.push_back(std::move(card));
        }
        items.push_back(box(p + "tlou_presets", "h", std::move(line)));
    };
    auto tlou_update_step = [&](std::vector<Value> &items) {
        items.push_back(row(p + "row:tlou_update", "Your update 1.11 folder",
                            "Optional: choose your own extracted update 1.11 folder, only if your game folder does not hold it "
                            "already. If your update dump is a package (.pkg), Install from PKG unpacks it.",
                            setup_buttons("tlou_update", TLOU_UPDATE)));
        tlou_line(items, "update");
        for (auto &v : status_line("tlou_update", check_of("update_check"))) items.push_back(std::move(v));
    };
    auto tlou_dlc_step = [&](std::vector<Value> &items) {
        items.push_back(row(p + "row:tlou_dlc", "Your DLCs",
                            "Optional: add the folder of each DLC you dumped from your own PS4 or PS5 (it holds sce_sys), or a "
                            "folder with several of them. If a DLC dump is a package (.pkg), Install from PKG unpacks it. Left "
                            "Behind is part of the game and needs nothing here.",
                            setup_buttons("tlou_dlc", TLOU_DLC)));
        tlou_line(items, "dlc");
        for (auto &v : status_line("tlou_dlc", check_of("dlc_check"))) items.push_back(std::move(v));
    };

    // one section: the steps top to bottom, done ones with their check (a click goes back), one open, the rest dimmed.
    // Back / Next, and Finish on the last step while the game is not set up; Next stays off until the step is good.
    struct SetupStep { const char *title; std::string state, reason; bool optional; std::function<void(std::vector<Value> &)> rows; };
    auto wizard = [&](const std::string &key, const char *title, const std::string &ids, const char *counter,
                      const std::vector<SetupStep> &all, const std::string &recheck, bool finish) {
        const int count = (int)all.size();
        const int now = setup_step_now(state, counter, all[0].state == "ok", all[1].state == "ok");
        std::vector<Value> body;
        all[now - 1].rows(body);
        std::vector<StepLine> rail;
        for (auto &s : all) rail.push_back({s.title, s.state, s.reason, s.optional});
        Value nav = array();
        if (now > 1) nav.items.push_back(packed(button(ids + "back", "Back", "secondary"), "left"));
        if (!recheck.empty() && now != 2)
            nav.items.push_back(packed(button(ids + (now == 1 ? "recheck" : "look"), "Check again", "secondary"), "left"));
        if (now < count || finish) {
            Value next = button(ids + (now < count ? "next" : "finish"), now < count ? "Next" : "Finish setup", "primary");
            if (!all[now - 1].optional && all[now - 1].state != "ok") next.set("disabled", Value::boolean(true));
            nav.items.push_back(packed(std::move(next), "right"));
        }
        std::vector<Value> items;
        stepper(items, ids, rail, now, std::move(body), std::move(nav));
        add_section(key, title, items);
    };
    auto state_of = [&](const Value &check) { return check.get("absent") ? std::string("none") : str_or(check.get("state"), "none"); };
    auto reason_of = [&](const Value &check) { return str_or(check.get("reason"), ""); };
    auto collection = [&] {
        const Value &update = steps && steps->get("update_check") ? *steps->get("update_check") : none;
        auto quality = [&](std::vector<Value> &items) {
            if (!is_tlou(state)) return quality_step(items);
            for (auto &v : auto_setup_rows(state)) items.push_back(std::move(v));
            step_text(items, "tlou_note", "To choose one game's own quality level, pick that Uncharted game at the top.");
        };
        wizard("wizard", "Uncharted: The Nathan Drake Collection", p, "setup_step",
               {{"Game dump", state_of(game_check), reason_of(game_check), false, game_step},
                {"Quality level", quality_done && game_done ? "ok" : "none", "", false, quality},   // done once the step before it is
                {"Update", state_of(update), reason_of(update), true, update_step},
                {"DLCs", any_dlc() ? "ok" : "none", "", true, dlc_step}}, "setup_recheck", !complete);
    };
    auto tlou_section = [&] {
        const Value &game = check_of("game_check"), &update = check_of("update_check"), &dlc = check_of("dlc_check");
        const bool set_up = config_bool(state, "tlou_setup_done", false);
        wizard("tlou", "The Last of Us Remastered", p + "tlou_", "tlou_setup_step",
               {{"Game dump", state_of(game), reason_of(game), false, tlou_game_step},
                {"Quality level", state_of(game) == "ok" ? "ok" : "none", "", false, tlou_quality_step},
                {"Update", state_of(update), reason_of(update), true, tlou_update_step},
                {"DLCs", state_of(dlc), reason_of(dlc), true, tlou_dlc_step}}, "", is_tlou(state) && !set_up);
    };
    if (is_tlou(state)) { tlou_section(); collection(); }   // the selected game's section comes first
    else { collection(); tlou_section(); }
    for (auto &s : page.items) s.set("column", Value::text("wide"));   // one under the other: the steps keep the whole width
    return page;
}

// Clicking a preset card writes its resolution, upscale level and ini values. The iGPU card adapts to the GPU's class
// (weak: Ultra Performance and 30 FPS, strong: Quality), turns anti-aliasing off and multithreading on except for U1.
bool act_setup(const State &state, const std::string &id, const std::string &kind, Changes &changes) {
    // the step-by-step setup's buttons: Back / Next move the step counter (Next only past a good step), Check again
    // and Finish setup are launcher actions (core.cpp: setup_recheck, setup_finish)
    if (kind == "button" && id == "native:setup:auto_setup") {   // the launcher looks at the PC (if not yet), sets all 3 games
        changes.call = Value::object();
        changes.call.set("name", Value::text("auto_setup"));
        return true;
    }
    if (id == "native:setup:auto_apply") return auto_setup(state, changes);   // core.cpp auto_setup_all, one game at a time
    // both sections' steps ("native:setup:next", "native:setup:tlou_next"): a done step's check goes back to that step
    const bool own = id.compare(0, 18, "native:setup:tlou_") == 0;
    const std::string key = id.compare(0, 13, "native:setup:") == 0 ? id.substr(own ? 18 : 13) : "";
    const char *const counter = own ? "tlou_setup_step" : "setup_step";
    auto call = [&](const char *name, Value value = Value::null()) {
        changes.call = Value::object();
        changes.call.set("name", Value::text(name));
        if (value.kind != Value::Null) changes.call.set("value", std::move(value));
        return true;
    };
    if (kind == "button" && key.compare(0, 5, "goto:") == 0) {
        changes.config.set(counter, Value::integer(std::max(1, std::atoi(key.c_str() + 5))));
        return true;
    }
    if (kind == "button" && (key == "next" || key == "back")) {
        const Value *part = state.tools.get(own ? "tlou" : "steps");
        const Value *check = part ? part->get("game_check") : nullptr;
        const bool game_ok = check && str_or(check->get("state"), "") == "ok";
        const Value *settings = game_settings(state);
        const bool quality_ok = own || is_tlou(state) || (settings && !str_or(settings->get("preset"), "").empty());
        const int now = setup_step_now(state, counter, game_ok, quality_ok) + (key == "next" ? 1 : -1);
        changes.config.set(counter, Value::integer(std::max(1, now)));   // never past a step that is not good: setup_step_now
        return true;
    }
    if (kind == "button" && key == "recheck") return call("setup_recheck");
    if (kind == "button" && key == "look") return call("mp_recheck");   // the update's and the DLCs' folders again
    if (kind == "button" && key == "finish") return call(own ? "tlou_finish" : "setup_finish");
    if (kind == "click" && own && key.compare(0, 4, "fps:") == 0) return call("tlou_fps", Value::text(key.substr(4)));
    const std::string prefix = "native:setup:preset:";
    if (kind != "click" || id.compare(0, prefix.size(), prefix) != 0) return false;
    const std::string name = id.substr(prefix.size());
    const std::vector<Preset> list = presets();
    const Preset *preset = preset_named(list, name);
    if (!preset) return false;
    std::string upscale = preset->upscale;
    std::vector<std::pair<std::string, std::string>> values = preset->values;
    if (name == "igpu") {
        const Value *gpu = state.gpu.get("name");
        const std::string gpu_name = gpu ? text_of(*gpu) : "";
        const std::string kind_of = native_text([&](char *o, int c) { return un_gpu_query("igpu_class", gpu_name.c_str(), -1, o, c); });
        if (kind_of == "weak") {
            upscale = "ultra";
            bool set = false;
            for (auto &v : values) if (v.first == "fps_limit") { v.second = "30"; set = true; }
            if (!set) values.push_back({"fps_limit", "30"});
        } else if (kind_of == "strong") upscale = "quality";
    }
    // every settings-file key: the preset's value, else what the file holds (Python: save_ini of all INI_DEFAULTS keys)
    for (auto &row : settings_table("ini_defaults")) {
        std::string v;
        bool found = false;
        for (auto &pv : values) if (pv.first == row.first) { v = pv.second; found = true; }
        if (!found) v = ini_text(state, row.first, row.second);
        changes.ini.set(row.first, Value::text(v));
    }
    changes.game.set("resolution", Value::text(preset->resolution));
    changes.game.set("upscale", Value::text(upscale));
    if (name == "igpu") {
        changes.game.set("multithreaded", Value::boolean(true));
        changes.game.set("aa", Value::text("off"));
    }
    changes.game.set("preset", Value::text(name));   // last: the settings-file changes mark the preset Custom
    return true;
}

// ------------------------------------------------------------------------------------------------ auto setup
// The Setup tab's Auto setup (GitHub #281): what the launcher found on this PC in, the Video settings out.
// state["specs"] (core.cpp detect_specs; display.cpp un_machine_specs): "gpu" (the card the game will use, "" when none
// was found), "integrated", "vram_mib", "ram_mib", "threads", "os" (windows / linux / macos), "arm64", and the screen
// from the window: "screen_w", "screen_h" (pixels), "screen_hz"; 0 where unknown.

// The PS4 rendered at 1080p, and render sizes above it used to crash during play (config.cpp, migration 2): no rule
// renders more. The output may be larger (on a bigger screen): the upscaler fills it.
const int PS4_RENDER_HEIGHT = 1080;
// Dedicated cards with 4.5 GB or less (where Lower video memory use's Auto turns on): on a 4 GB card the frame rate
// follows video memory use, and DLSS / FSR 3.1 add images and history of their own. These cards from the Medium class
// up get the Medium preset (the default before Auto setup) instead: native, without an upscaler, at most 1080p. On an
// RTX 3050 Laptop 4 GB it held a 75 FPS limit in an Uncharted 3 match within 1.2-1.5 GB of video memory, the GPU
// command thread idle about half the time (11 Dec 2026).
const long long SMALL_VRAM_MIB = 4608;

// One row per kind of graphics (auto_kind below, from Quick Setup's GPU classes in display.cpp). Every row also sets
// VSync on, Frames queued 1 and Texture filtering 16x; Lower video memory use is left as it is (its Auto, the default,
// decides by the card's memory; an On or Off the player picked stays). RAM and processor threads are shown and kept in
// the record, but no rule needs them yet (Waiting game threads' Auto already decides by the thread count).
// The frame-rate limit is the row's, but a higher one set before stays (60 or less also puts the game on the PS4's
// 60 Hz vblank; above 60 it runs unlocked, runtime_env.cpp). The game's last run (state["measured"], display.cpp
// un_perf_measure) decides first: when it shows the current settings holding their limit, Auto setup keeps them.
struct AutoRule {
    const char *kind;
    const char *upscalers;   // tried in order: the first this install has (DLSS only with its two files)
    int output_height;       // the largest output (a 16:9 height; the screen's own size limits it as well)
    int render_height;       // the largest render height (at 16:9): the mildest upscaling quality that stays at or under it
    int fps;                 // frame-rate limit
    const char *sharpening;  // RCAS strength
};
const AutoRule AUTO_RULES[] = {
    // NVIDIA RTX: DLSS, the best picture for its cost on these cards; without its files, FSR 3.1. Both do the
    // anti-aliasing and add detail from earlier frames; at 1080p they run at full size (DLAA / Native AA)
    {"rtx", "dlss fsr3", 2160, PS4_RENDER_HEIGHT, 60, "50"},
    // the other dedicated cards from the Medium class up: FSR 3.1
    {"dedicated", "fsr3", 2160, PS4_RENDER_HEIGHT, 60, "50"},
    // older or unknown dedicated cards (the Low class): as the Low preset, half of 1080p with FSR 1
    {"older", "fsr1", 1080, 540, 60, "75"},
    // Macs: FSR 1 Quality at 1080p (720p rendering) gave the steadiest frames in Mac logs
    {"mac", "fsr1", 1080, 720, 60, "75"},
    // integrated GPUs, graded as the iGPU preset grades them: the fastest (Radeon 880M/890M, Intel Arc) render 720p,
    // mainstream ones (Radeon 680M-860M, Iris Xe) 540p for about 60 FPS, the slowest (Intel UHD, Vega, Radeon
    // 610M-740M) 360p at 30 FPS
    {"igpu_strong", "fsr1", 1080, 720, 60, "75"},
    {"igpu", "fsr1", 1080, 540, 60, "75"},
    {"igpu_weak", "fsr1", 1080, 360, 30, "75"},
};

std::string spec_text(const State &state, const char *key) { return str_or(state.specs.get(key), ""); }
long long spec_num(const State &state, const char *key) {
    const Value *v = state.specs.get(key);
    return v && v->kind == Value::Int ? v->i : 0;
}
bool spec_on(const State &state, const char *key) {
    const Value *v = state.specs.get(key);
    return v && v->truthy();
}

// the row of AUTO_RULES for this PC's graphics, "" when no graphics card was found
std::string auto_kind(const State &state) {
    const std::string gpu = spec_text(state, "gpu");
    if (gpu.empty()) return "";
    if (spec_text(state, "os") == "macos") return "mac";
    auto query = [&](const char *what) {
        return native_text([&](char *o, int c) { return un_gpu_query(what, gpu.c_str(), spec_on(state, "integrated") ? 1 : 0, o, c); });
    };
    const std::string preset = query("recommend");   // Quick Setup's choice: igpu, low, medium, high, ultra or ""
    if (preset == "igpu") {
        const std::string grade = query("igpu_class");
        return grade == "strong" ? "igpu_strong" : grade == "weak" ? "igpu_weak" : "igpu";
    }
    if (preset == "medium" || preset == "high" || preset == "ultra") {
        std::string name;
        for (char c : gpu) name += (char)std::tolower((unsigned char)c);
        return name.find("rtx") != std::string::npos ? "rtx" : "dedicated";
    }
    return "older";
}

std::string gigabytes(long long mib) { return std::to_string(std::max(1LL, (mib + 512) / 1024)) + " GB"; }

// "1920x1080 at 144 Hz", "" when the window did not say
std::string screen_text(const State &state) {
    const long long w = spec_num(state, "screen_w"), h = spec_num(state, "screen_h"), hz = spec_num(state, "screen_hz");
    if (w <= 0 || h <= 0) return "";
    return std::to_string(w) + "x" + std::to_string(h) + (hz > 0 ? " at " + std::to_string(hz) + " Hz" : "");
}

// the graphics card and its memory: "NVIDIA ... RTX 3070, 8 GB video memory" / "AMD Radeon 780M (integrated)"
std::string gpu_text(const State &state) {
    const std::string gpu = spec_text(state, "gpu");
    const long long vram = spec_num(state, "vram_mib");
    if (spec_on(state, "integrated") || spec_text(state, "os") == "macos")
        return gpu + (spec_text(state, "os") == "macos" && spec_on(state, "arm64") ? " (Apple silicon, shares the RAM)"
                                                                                  : " (integrated, shares the RAM)");
    return vram > 0 ? gpu + ", " + gigabytes(vram) + " video memory" : gpu;
}

// everything found, in one line
std::string specs_line(const State &state) {
    std::string line = spec_text(state, "gpu").empty() ? "no graphics card" : gpu_text(state);
    if (const long long ram = spec_num(state, "ram_mib")) line += ", " + gigabytes(ram) + " RAM";
    if (const long long threads = spec_num(state, "threads")) line += ", " + std::to_string(threads) + " processor threads";
    if (spec_on(state, "arm64")) {
        const std::string os = spec_text(state, "os");
        line += os == "macos" ? ", the games run through Rosetta 2" : os == "windows" ? ", the games run through x64 emulation"
                                                                                       : ", the games run through FEX-Emu or box64";
    }
    const std::string screen = screen_text(state);
    if (!screen.empty()) line += ", screen " + screen;
    return line;
}

int height_of(const std::string &size) {   // "1920x1080" -> 1080
    const size_t x = size.find('x');
    return x == std::string::npos ? 0 : std::atoi(size.c_str() + x + 1);
}
int width_of(const std::string &size) { return std::atoi(size.c_str()); }

// Auto setup's settings for the selected game (state["config"]["game"]), as a click on the Video tab writes them, plus
// config "auto_setup": {"detected", "result"} for the Setup tab's lines. The output resolution follows the screen: its
// aspect ratio, and the largest resolution that fits on it, up to the rule's output height.
bool auto_setup(const State &state, Changes &changes) {
    const std::string kind = auto_kind(state);
    Value record = Value::object();
    record.set("detected", Value::text(specs_line(state)));
    if (kind.empty()) {   // nothing to go by: the settings stay as they are
        record.set("result", Value::text("No graphics card was found, so nothing was changed."));
        changes.config.set("auto_setup", std::move(record));
        return true;
    }
    const AutoRule *rule = &AUTO_RULES[0];
    for (const AutoRule &r : AUTO_RULES) if (kind == r.kind) rule = &r;
    const Value *settings = game_settings(state);
    std::string found = gpu_text(state);
    if (!screen_text(state).empty()) found += ", " + screen_text(state);

    // The game's last run with the current settings (same card, same drawn size, same upscaler, same limit), counted
    // only in 5 s windows where other programs left the processor alone: did it stay at the limit?
    const std::string current_upscaling = upscaling_of(state);
    const std::string current_render = sizes_of(settings, current_upscaling).first;
    const std::string current_fps = ini_text(state, "fps_limit", ini_default("fps_limit"));
    const int current_limit = has_option(fps_options(), current_fps) ? std::atoi(current_fps.c_str()) : 0;
    const Value &m = state.measured;
    auto m_num = [&](const char *key) { const Value *v = m.get(key); return v && v->kind == Value::Int ? v->i : 0LL; };
    const std::string m_upscaler = str_or(m.get("upscaler"), "");
    const bool same_upscaler = m_upscaler == "DLSS" ? current_upscaling == "dlss"
                               : m_upscaler == "FSR 3.1" ? current_upscaling == "fsr3"
                               : m_upscaler.rfind("FSR 4", 0) == 0 ? current_upscaling == "fsr4"
                               : (m_upscaler == "off" || m_upscaler == "TAA") && (current_upscaling == "off" || current_upscaling == "fsr1");
    const bool same_run = !m.fields.empty() && current_limit > 0 && str_or(m.get("gpu"), "") == spec_text(state, "gpu") &&
                          str_or(m.get("scene"), "") == current_render && m_num("limit") == current_limit && same_upscaler;
    const long long windows = m_num("windows"), at_limit = m_num("at_limit");
    const bool measured = same_run && windows >= 6;   // half a minute of play at least
    if (measured && at_limit * 10 >= windows * 9) {   // 90% of it at the limit: these settings run well here, keep them
        record.set("result", Value::text("Kept for " + found + ": the current settings held their " +
                                         std::to_string(current_limit) + " FPS limit in the game's last run (" +
                                         std::to_string(at_limit) + " of " + std::to_string(windows) +
                                         " 5-second windows), so nothing was changed."));
        changes.game.set("preset", Value::text("auto"));
        changes.config.set("auto_setup", std::move(record));
        return true;
    }
    // 4.5 GB or less on a card from the Medium class up: native, at most 1080p (SMALL_VRAM_MIB above)
    const long long vram = spec_num(state, "vram_mib");
    const bool small_vram = (kind == "rtx" || kind == "dedicated") && !spec_on(state, "integrated") && vram > 0 &&
                            vram <= SMALL_VRAM_MIB;
    const int output_cap = small_vram ? std::min(rule->output_height, PS4_RENDER_HEIGHT) : rule->output_height;

    const long long w = spec_num(state, "screen_w"), h = spec_num(state, "screen_h");
    std::string aspect = "16:9";
    if (w > 0 && h > 0) {   // the screen's shape: the nearest of the aspect ratios the games offer
        double best = 1e9;
        for (auto &a : display_table("aspects")) {
            const double ratio = std::atof(a.first.c_str()) / std::atof(a.first.c_str() + a.first.find(':') + 1);
            if (std::abs(ratio - (double)w / h) < best) { best = std::abs(ratio - (double)w / h); aspect = a.first; }
        }
    }
    std::string resolution;
    for (auto &r : display_table("resolutions")) {   // smallest first
        if (height_of(r.first) > output_cap) break;
        const std::string size = native_text([&](char *o, int c) { return un_aspect_resolution(r.first.c_str(), aspect.c_str(), o, c); });
        // without the screen's size: the PS4's 1080p at most
        const bool fits = w > 0 && h > 0 ? width_of(size) <= w && height_of(size) <= h : height_of(r.first) <= PS4_RENDER_HEIGHT;
        if (fits || resolution.empty()) resolution = r.first;
        if (!fits) break;
    }

    const Options offered = upscaling_options(state);
    std::string upscaling = "fsr1";   // every install has FSR 1
    if (small_vram)
        upscaling = "off";
    else
        for (size_t at = 0; at < std::strlen(rule->upscalers);) {
            const std::string u(rule->upscalers + at, std::strcspn(rule->upscalers + at, " "));
            at += u.size() + 1;
            if (has_option(offered, u)) { upscaling = u; break; }
        }
    // full size first, then ever smaller; the heights are compared at 16:9 (the resolution list's own sizes), so a
    // 16:10 or ultrawide screen gets the same quality step. Without an upscaler the game draws the output size.
    std::string upscale = "off";
    if (upscaling != "off")
        for (auto &q : display_table("upscale_presets")) {
            if (q.first == "off" && upscaling == "fsr1") continue;   // FSR 1 has no Native AA
            const std::string sizes = native_text([&](char *o, int c) {
                return un_game_sizes(resolution.c_str(), "16:9", q.first.c_str(), upscaling.c_str(), o, c);
            });
            upscale = q.first;
            if (height_of(sizes.substr(0, sizes.find('\t'))) <= rule->render_height) break;
        }
    std::string render = native_text([&](char *o, int c) {
        return un_game_sizes(resolution.c_str(), aspect.c_str(), upscale.c_str(), upscaling.c_str(), o, c);
    });
    render = render.substr(0, render.find('\t'));

    // The row's limit, but never below the one set before: a higher limit the player picked stays, also when the last
    // run fell short of it in places (a heavy map); the slowest integrated GPUs keep their 30
    int fps = rule->fps;
    if (rule->fps >= 60 && current_limit > fps) fps = current_limit;

    // the same keys as the Video tab's Upscaling choice (act_display): FSR 1 turns anti-aliasing off as the iGPU preset
    // does; native and the temporal upscalers keep the stored choice
    const bool temporal = temporal_upscaler(upscaling);
    const std::string aa = upscaling == "fsr1" ? "off" : anti_aliasing_of(state, settings);
    changes.ini.set("fsr1", Value::text(upscaling == "fsr1" ? "1" : "0"));
    changes.ini.set("upscaler", Value::text(temporal ? upscaling : aa));
    changes.ini.set("fps_limit", Value::text(std::to_string(fps)));
    changes.ini.set("vsync", Value::text("1"));
    changes.ini.set("frames_queued", Value::text("1"));
    changes.ini.set("rcas", Value::text("1"));
    changes.ini.set("rcas_strength", Value::text(rule->sharpening));
    changes.game.set("aspect", Value::text(aspect));
    changes.game.set("resolution", Value::text(resolution));
    changes.game.set("upscale", Value::text(upscale));
    changes.game.set("aa", Value::text(aa));
    changes.game.set("preset", Value::text("auto"));   // no preset card is picked; the settings-file changes made it Custom
    changes.config.set("anisotropy", Value::text("16"));

    std::string name = upscaling;
    for (auto &o : offered) if (o.first == upscaling) name = o.second;
    std::string quality = upscale == "off" ? (upscaling == "dlss" ? "DLAA" : "Native AA") : upscale;
    for (auto &q : display_table("upscale_presets")) if (q.first == upscale && upscale != "off") quality = q.second;
    const std::string how = upscaling == "off" ? std::string("no upscaler") : name + " " + quality;
    const std::string output = native_text([&](char *o, int c) { return un_aspect_resolution(resolution.c_str(), aspect.c_str(), o, c); });
    std::string result = "Set for " + found + ": " + output + ", " + how + " (renders " + render + "), " +
                         std::to_string(fps) + " FPS, VSync on.";
    if (measured)
        result += " The game's last run stayed below its " + std::to_string(current_limit) + " FPS limit (" +
                  std::to_string(at_limit) + " of " + std::to_string(windows) + " 5-second windows at it).";
    else if (same_run && m_num("busy") > 0)
        result += " The game's last run was not counted: other programs kept the processor busy during it.";
    record.set("result", Value::text(result));
    changes.config.set("auto_setup", std::move(record));
    return true;
}

// the Setup tab's Auto setup row (in the Quality level step, above the preset cards): the button, what was found on
// this PC, and what the last Auto setup set
std::vector<Value> auto_setup_rows(const State &state) {
    const std::string p = "native:setup:";
    std::vector<Value> rows;
    Value line = array();
    line.items.push_back(packed(button(p + "auto_setup", "Auto setup", "primary"), "left"));
    rows.push_back(row(p + "row:auto_setup", "Auto setup",
                       "Looks at your graphics card and its video memory, your RAM, processor and screen, and picks "
                       "resolution, upscaling, frame rate and picture settings that suit them, for all three games. "
                       "Settings that held their frame rate in a game's last run are kept, and a higher frame rate "
                       "limit you picked stays. Nothing changes until you press it (a new install does it once by itself); every setting stays "
                       "yours to change afterwards.",
                       box(p + "auto_setup_box", "h", std::move(line))));
    const Value *record = state.config.get("auto_setup");
    const Value *settings = game_settings(state);
    const bool found_gpu = !spec_text(state, "gpu").empty();
    // the result while the game uses it, or that nothing could be set
    const bool show = record && ((settings && str_or(settings->get("preset"), "") == "auto") || (!state.specs.fields.empty() && !found_gpu));
    const std::string found = state.specs.fields.empty() ? "Looking at this PC..." : "Found: " + specs_line(state);
    rows.push_back(label(p + "auto_found", found, DIM, CARD, 9));
    if (show) rows.push_back(label(p + "auto_result", str_or(record->get("result"), ""), GOLD, CARD, 9));
    return rows;
}

// ------------------------------------------------------------------------------------------------ advanced

// Python's str() of a settings value (a float as its shortest round-trip form, a bool as True / False)
std::string py_str(const Value &v) {
    switch (v.kind) {
    case Value::String: return v.s;
    case Value::Int: return std::to_string(v.i);
    case Value::Bool: return v.b ? "True" : "False";
    case Value::Null: return "None";
    case Value::Float: {
        char b[40];
        for (int digits = 1; digits <= 17; ++digits) {
            std::snprintf(b, sizeof b, "%.*g", digits, v.f);
            if (std::strtod(b, nullptr) == v.f) break;
        }
        std::string s = b;
        if (s.find_first_of(".e") == std::string::npos && s.find("inf") == std::string::npos && s.find("nan") == std::string::npos)
            s += ".0";   // Python writes 1.0, not 1
        return s;
    }
    default: return "";
    }
}

// str(config.get(key, default))
std::string config_str(const State &state, const std::string &key, const std::string &fallback) {
    const Value *v = state.config.get(key);
    return v ? py_str(*v) : fallback;
}
// config.get(key, default) as a toggle shows it
bool config_bool(const State &state, const std::string &key, bool fallback) {
    const Value *v = state.config.get(key);
    return v ? v->truthy() : fallback;
}

Value dropdown(const std::string &id, const Value &v, const Options &options) {
    Value d = Value::object();
    d.set("t", Value::text("dropdown"));
    d.set("id", Value::text(id));
    d.set("v", v);
    std::string label = py_str(v);   // Dropdown.label: the option's label, else the value itself
    for (auto &o : options) if (o.first == py_str(v) && v.kind == Value::String) label = o.second;
    d.set("label", Value::text(label));
    Value opts = array();
    for (auto &o : options) {
        Value pair = array();
        pair.items = {Value::text(o.first), Value::text(o.second)};
        opts.items.push_back(std::move(pair));
    }
    d.set("opts", std::move(opts));
    return d;
}

// The languages (system.cpp's LANGUAGES), "  (+ voices)" where this copy of the game has their speech
Options language_options(const State &state) {
    Options list;
    std::string text(1 << 16, '\0');
    if (un_system_tables(&text[0], (int)text.size()) != 0) return list;
    Value tables;
    if (!json::parse(text.c_str(), tables)) return list;
    const Value *dir = state.game_dir.kind == Value::String ? &state.game_dir : nullptr;
    std::string voices;
    if (dir && !dir->s.empty()) {
        const std::wstring folder = widen_utf8(dir->s);
        voices = "\n" + native_text([&](char *o, int c) { return un_system("voices", port::arg(folder).c_str(), o, c); });
    }
    if (const Value *langs = tables.get("LANGUAGES"))
        for (auto &l : langs->items)
            if (l.items.size() == 2)
                list.push_back({l.items[0].s, l.items[1].s + (voices.find("\n" + l.items[0].s + "\n") != std::string::npos
                                                                   ? "  (+ voices)" : "")});
    return list;
}

const Options SAVE_PROFILES = {{"1", "Profile 1"}, {"2", "Profile 2"}, {"3", "Profile 3"}};
const Options EXPOSURES = {{"0", "Game's"}, {"-0.3", "-0.3"}, {"-0.6", "-0.6"}, {"-1.0", "-1.0"}};
const Options SPEAKERS = {{"auto", "Auto"}, {"2", "Stereo"}, {"6", "5.1"}, {"8", "7.1"}};
const Options MENU_SHORTCUTS = {{"lt_r3", "L2 + R3"}, {"view_menu", "Select + Start"}, {"keyboard", "Keyboard only"}};
const Options ANISOTROPY = {{"0", "Game"}, {"4", "4x"}, {"8", "8x"}, {"16", "16x"}};

// The launcher.json toggles of ADVANCED: key, default, title, hint (in the page's order, by section)
struct ConfigToggle { const char *key; bool fallback; const char *title, *hint; };
const ConfigToggle EXTRA_QUALITY[] = {
    {"hires_shadows", false, "Higher-resolution lamp shadows (Uncharted 2 and 3)",
     "Turns on a high-resolution shadow buffer for lamps and flashlights that is in the game but goes unused on the "
     "PS4. Experimental quality boost. Requires update 1.02."},
    {"full_res_textures", false, "Full-resolution textures (Uncharted 2 and 3)",
     "Always loads textures at their best quality, so they never look blurry while the game is still streaming them "
     "in (the PS4 doesn't do this). Experimental quality boost. Requires update 1.02."},
    {"no_dof", false, "Turn off depth of field (Uncharted 2 and 3)",
     "Keeps the background in focus: no blur when aiming, in cutscenes or during play. Requires update 1.02."},
    {"movie_stretch", false, "Stretch cutscene videos to fit",
     "The prerecorded cutscene videos are 16:9. When off, ultrawide screens show them at their original shape with "
     "black bars; when on, they are stretched to fill the screen."}};
const ConfigToggle UNLOCKS[] = {
    {"unlock", false, "Unlock all chapters",
     "Makes all chapters in Chapter Select and the Brutal difficulty available immediately in all three games, "
     "without touching your saves or progress. Requires update 1.02."},
    {"unlock_rewards", false, "Unlock all rewards",
     "While on, all Bonuses rewards (skins, weapons, render modes, art galleries, gameplay tweaks) and all story "
     "cutscenes are available. None of this is saved, so switching it off brings back your actual progress in the "
     "menus. Requires update 1.02."}};
// EXPERIMENTAL's gameplay switches: like the others in launcher.json, and also in the live settings file, so a game that
// already runs follows them (core.cpp write_voice_settings, gow3_pc pokes.cpp GOW3_LIVE_POKE)
const ConfigToggle EXPERIMENTAL_GAMEPLAY[] = {
    {"no_camera_shake", false, "Turn off camera shake",
     "Keeps the camera steady: no shaking from explosions, gunfire or scripted moments. Switches on and off at once, "
     "also while the game runs. Requires update 1.02."}};
const ConfigToggle LAUNCHER_TOGGLES[] = {
    {"diagnostics", true, "Performance log",
     "Every 5 seconds, frame rate statistics go into the log; handy to include in a bug report."},
    {"torch_forward", true, "Torch aims with Nate (Uncharted 2)",
     "Points the torch wherever Nate aims. With it off, the torch follows the camera as it did on the PS4. Requires "
     "update 1.02."}};

// a text of these tables without what holds for the Collection only (The Last of Us needs no update for its switches)
std::string own_text(const State &state, std::string text) {
    if (is_tlou(state))
        for (const char *part : {" (Uncharted 2 and 3)", " Requires update 1.02.", " in all three games"})
            if (const size_t at = text.find(part); at != std::string::npos) text.erase(at, std::strlen(part));
    if (const size_t at = text.find("Lists the Collection"); is_tlou(state) && at != std::string::npos) text.replace(at, 20, "Lists the launcher");
    return text;
}
template <size_t N> void add_toggles(std::vector<Value> &rows, const State &state, const ConfigToggle (&list)[N]) {
    for (auto &t : list)
        rows.push_back(row(std::string("native:advanced:row:") + t.key, own_text(state, t.title), own_text(state, t.hint),
                           toggle(std::string("native:advanced:") + t.key, config_bool(state, t.key, t.fallback))));
}

// ------------------------------------------------------------------------------------------------ regrouping parts
// GRAPHICS (DISPLAY + PERFORMANCE + the stable extras), GAME, EXPERIMENTAL and LAUNCHER's additions are made of the
// older pages' parts. Every control keeps its id ("native:display:...", "native:advanced:..."), so its clicks still go
// to the same act_* handler.

Value *field_of(Value &v, const char *key) {
    for (auto &f : v.fields) if (f.first == key) return &f.second;
    return nullptr;
}
// the element with this id, taken out of a list (with one separator beside it when asked); null when absent
Value take_item(std::vector<Value> &list, const std::string &id, bool with_separator) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (str_or(list[i].get("id"), "") != id) continue;
        Value out = std::move(list[i]);
        list.erase(list.begin() + (long)i);
        if (with_separator) {
            auto sep = [&](size_t k) { return k < list.size() && str_or(list[k].get("t"), "") == "sep"; };
            if (i > 0 && sep(i - 1)) list.erase(list.begin() + (long)(i - 1));
            else if (sep(i)) list.erase(list.begin() + (long)i);
        }
        return out;
    }
    return Value();
}
Value take_section(Value &page, const std::string &id) { return take_item(page.items, id, false); }
Value take_row(Value &section, const std::string &id) {
    Value *items = field_of(section, "items");
    return items ? take_item(items->items, id, true) : Value();
}
// rows added at a section's end, each after a separator (absent ones skipped)
void add_rows(Value &section, std::vector<Value> rows) {
    Value *items = field_of(section, "items");
    if (!items) return;
    for (auto &r : rows) {
        if (r.kind == Value::Null) continue;
        if (!items->items.empty()) items->items.push_back(separator());
        items->items.push_back(std::move(r));
    }
}
// settings fewer players change, folded away under a title (the window remembers it open once opened)
Value folded_group(const std::string &id, const std::string &title, std::vector<Value> rows) {
    std::vector<Value> kept;
    for (auto &r : rows) if (r.kind != Value::Null) kept.push_back(std::move(r));
    Value g = Value::object();
    g.set("t", Value::text("group"));
    g.set("id", Value::text(id));
    g.set("title", Value::text(title));
    g.set("folded", Value::boolean(true));
    g.set("items", with_separators(std::move(kept)));
    return g;
}
// one of ADVANCED's launcher.json toggles, by key, as its row
Value toggle_row(const State &state, const std::string &key) {
    auto make = [&](const ConfigToggle &t) {
        return row(std::string("native:advanced:row:") + t.key, own_text(state, t.title), own_text(state, t.hint),
                   toggle(std::string("native:advanced:") + t.key, config_bool(state, t.key, t.fallback)));
    };
    for (auto &t : EXTRA_QUALITY) if (key == t.key) return make(t);
    for (auto &t : UNLOCKS) if (key == t.key) return make(t);
    for (auto &t : LAUNCHER_TOGGLES) if (key == t.key) return make(t);
    for (auto &t : EXPERIMENTAL_GAMEPLAY) if (key == t.key) return make(t);
    return Value();
}

// Unlocks: shown on CHEATS (right column); its toggles keep ADVANCED's ids, so their clicks still go to act_advanced
Value unlocks_section(const State &state) {
    std::vector<Value> unlocks;
    add_toggles(unlocks, state, UNLOCKS);
    Value s = section("native:advanced:unlocks", "Unlocks", with_separators(std::move(unlocks)));
    s.set("column", Value::text("right"));
    return s;
}

// The Last of Us: the first switch is ADVANCED's as well. The second one gives the player things, so for multiplayer it
// needs the cheat password like the developer switches (core.cpp locked_cheats_on).
Value tlou_unlocks_section(const State &state) {
    std::vector<Value> unlocks;
    unlocks.push_back(row("native:advanced:row:unlock", "Unlock all chapters",
                          "Makes every chapter available in Chapter Select at once, without touching your saves or "
                          "progress.",
                          toggle("native:advanced:unlock", config_bool(state, "unlock", false))));
    unlocks.push_back(row("native:cheats:row:cheat_everything", "Unlock everything",
                          "All guns, upgrades and collectibles. They stay in your saves, also after you switch this "
                          "off: to keep your own progress as it is, choose another save profile first. Also gives you "
                          "all recipes and opens all bonuses; in Factions, all items. Multiplayer with this on needs "
                          "the cheat password.",
                          toggle("native:cheats:cheat_everything", config_bool(state, "cheat_everything", false))));
    Value s = section("native:advanced:unlocks", "Unlocks", with_separators(std::move(unlocks)));
    s.set("column", Value::text("right"));
    return s;
}

Value page_advanced(const State &state) {
    const std::string p = "native:advanced:";
    const Value *settings = game_settings(state);
    Value page = array();

    std::vector<Value> game;
    game.push_back(row(p + "row:save_profile", "Save profile",
                       "Gives this game separate save slots, each with its own progress and in-game settings, much "
                       "like having several PS4 users. Saves from earlier versions are in Profile 1, and nothing is "
                       "deleted when you switch.",
                       choice(p + "save_profile",
                              Value::text(settings && settings->get("save_profile") ? py_str(*settings->get("save_profile")) : "1"),
                              SAVE_PROFILES, "")));
    const Value *lang = state.config.get("language");
    game.push_back(row(p + "row:language", "Language",
                       "Sets the language for menus and subtitles; to apply it, press Square on a game's main "
                       "menu. A + voices mark means your copy of the game also has spoken dialogue in it.",
                       dropdown(p + "language", lang ? *lang : Value::text("1"), language_options(state))));
    game.push_back(row(p + "row:u3_exposure", "Uncharted 3 exposure",
                       "Turn Uncharted 3's exposure down if it looks washed out or too bright on PC, especially in "
                       "skies and highlights. -0.3 is a small step, -1.0 roughly halves the brightness, and Game's "
                       "keeps the original look.",
                       choice(p + "u3_exposure", Value::text(config_str(state, "u3_exposure", "0")), EXPOSURES, "0")));
    const Value *shortcut = state.ini.get("menu_shortcut");
    game.push_back(row(p + "row:menu_shortcut", "In-game menu shortcut",
                       "Controller combo for the in-game menu. Some weapon scopes also zoom on L2 + R3; if that "
                       "gets in the way, switch to Select + Start (View + Menu on Xbox) or Keyboard only (Insert).",
                       choice(p + "menu_shortcut", shortcut ? *shortcut : Value::text("lt_r3"), MENU_SHORTCUTS, "")));
    page.items.push_back(section(p + "game", "Game", with_separators(std::move(game))));

    std::vector<Value> extra;
    extra.push_back(row(p + "row:anisotropy", "Texture filtering",
                        own_text(state, "Sharpens floor and wall textures viewed at a slant in all three games, at almost no frame "
                        "rate cost even at 16x. Game keeps the PS4's filtering."),
                        choice(p + "anisotropy", Value::text(config_str(state, "anisotropy", "0")), ANISOTROPY, "16")));
    add_toggles(extra, state, EXTRA_QUALITY);
    page.items.push_back(section(p + "extra", "Extra quality", with_separators(std::move(extra))));

    std::vector<Value> launcher;
    add_toggles(launcher, state, LAUNCHER_TOGGLES);
    page.items.push_back(section(p + "launcher", "Launcher", with_separators(std::move(launcher))));
    return page;
}

bool act_advanced(const State &state, const std::string &id, const std::string &kind, const Value &value, Changes &changes) {
    const std::string p = "native:advanced:";
    if (id.compare(0, p.size(), p) != 0) return false;
    const std::string key = id.substr(p.size()), v = text_of(value);
    if (kind == "choice") {
        if (key == "save_profile" && has_option(SAVE_PROFILES, v)) changes.game.set(key, Value::text(v));
        else if (key == "u3_exposure" && has_option(EXPOSURES, v)) changes.config.set(key, Value::text(v));
        else if (key == "speakers" && has_option(SPEAKERS, v)) changes.config.set(key, Value::text(v));
        else if (key == "anisotropy" && has_option(ANISOTROPY, v)) changes.config.set(key, Value::text(v));
        else if (key == "menu_shortcut" && has_option(MENU_SHORTCUTS, v)) changes.ini_all.set(key, Value::text(v));
        else return false;
        return true;
    }
    if (kind == "dropdown" && key == "language" && has_option(language_options(state), v)) {
        changes.config.set(key, Value::text(v));
        return true;
    }
    if (kind == "toggle") {
        auto in = [&](const ConfigToggle *first, size_t n) {
            for (size_t i = 0; i < n; ++i) if (key == first[i].key) return true;
            return false;
        };
        if (in(EXTRA_QUALITY, 4) || in(UNLOCKS, 2) || in(LAUNCHER_TOGGLES, 2) || in(EXPERIMENTAL_GAMEPLAY, 1)) {
            changes.config.set(key, Value::boolean(value.truthy()));
            return true;
        }
    }
    return false;
}

// ------------------------------------------------------------------------------------------------ tools

// Attribution for the upscaling / anti-aliasing tech; the DLSS license requires the NVIDIA notice.
const char *const CREDITS = "An unofficial, non-commercial fan project, not affiliated with or endorsed by Sony Interactive "
                            "Entertainment, Naughty Dog or Bluepoint Games. Uncharted is a trademark of Sony Interactive "
                            "Entertainment LLC; PlayStation, PS3 and PS4 are trademarks of Sony Interactive Entertainment Inc. "
                            "Credits: DLSS and DLAA are powered by NVIDIA DLSS technology; NVIDIA, RTX and DLSS are "
                            "trademarks of NVIDIA Corporation. FSR 3.1 is AMD FidelityFX Super Resolution, made by AMD. The "
                            "camera motion data used for anti-aliasing follows SuperMedo's Uncharted port. The PS3 package "
                            "install, RAP licences, EBOOT reading and DLC licence check follow RPCS3 (GPL v2, "
                            "github.com/RPCS3/rpcs3), whose key files the launcher uses; thanks to the RPCS3 team.";

// TOOLS' buttons: the launcher action each one runs (the Python side's calls(), by name), and its label
struct ToolButton { const char *action, *label; };
struct ToolSection { const char *title, *note; std::vector<ToolButton> buttons; };
const std::vector<ToolSection> &tool_sections() {
    static const std::vector<ToolSection> sections = {
        {"Shortcuts", "With Game shortcuts every game gets its own desktop icon that opens it directly.",
         {{"desktop_shortcut", "Desktop shortcut"}, {"game_shortcuts", "Game shortcuts"}}},
        {"Steam", "Lists the Collection, or each game separately, as a non-Steam game in your Steam library.",
         {{"add_to_steam", "Add to Steam"}, {"add_games_to_steam", "Add games to Steam"}}},
        // GitHub #111: a save from the player's own PS4 or PS5, decrypted there, for the selected game (actions.cpp)
        {"PS4 saves", "Continue on PC where you left off on your PS4 or PS5: pick a save of the selected game that you "
                      "exported with your own console. A save it replaces is kept as a backup.",
         {{"import_ps4_save", "Import PS4 save"}}},
        // the game folder and the game update moved to SETUP's steps (their buttons still run these actions)
        {"Troubleshooting", "Logs for a bug report, your saves, a fresh shader cache or a clean start.",
         {{"open_logs", "Open log folder"}, {"open_saves", "Open save folder"}, {"check_updates", "Check for updates"},
          {"clear_cache", "Clear shader cache"}, {"reset", "Reset all settings"}}}};
    return sections;
}

Value button(const std::string &id, const std::string &text, const char *kind) {
    Value b = Value::object();
    b.set("t", Value::text("button"));
    b.set("id", Value::text(id));
    b.set("text", Value::text(text));
    b.set("kind", Value::text(kind));
    return b;
}

Value section_with_note(const std::string &id, const std::string &title, const std::string &note, Value items) {
    Value s = section(id, title, std::move(items));
    s.set("note", Value::text(note));
    return s;
}

Value page_tools(const State &state) {
    const std::string p = "native:tools:";
    Value page = array();
    for (auto &sec : tool_sections()) {
        Value line = array();
        for (auto &b : sec.buttons) line.items.push_back(packed(button(p + b.action, b.label, "secondary"), "left"));
        std::vector<Value> items;
        items.push_back(box(p + "box:" + sec.title, "h", std::move(line)));
        Value list = array();
        for (auto &i : items) list.items.push_back(std::move(i));
        page.items.push_back(section_with_note(p + sec.title, sec.title, own_text(state, sec.note), std::move(list)));
    }
    return page;   // the credits are on LAUNCHER
}

// A button runs its launcher action (the Python side's calls() list)
bool act_tools(const std::string &id, const std::string &kind, Changes &changes) {
    const std::string p = "native:tools:";
    if (kind != "button" || id.compare(0, p.size(), p) != 0) return false;
    const std::string action = id.substr(p.size());
    bool known = false;
    for (auto &sec : tool_sections())
        for (auto &b : sec.buttons) known = known || action == b.action;
    for (auto &b : SETUP_GAME) known = known || action == b.action;   // SETUP's steps
    for (auto &b : SETUP_UPDATE) known = known || action == b.action;
    for (auto &b : TLOU_GAME) known = known || action == b.action;
    for (auto &b : TLOU_UPDATE) known = known || action == b.action;
    for (auto &b : TLOU_DLC) known = known || action == b.action;
    for (auto &b : U2_DLC) known = known || action == b.action;
    for (auto &b : U3_DLC) known = known || action == b.action;
    if (!known) return false;
    changes.call = Value::object();
    changes.call.set("name", Value::text(action));
    return true;
}

// ------------------------------------------------------------------------------------------------ launcher

extern "C" UN_API int un_update_installed(const un_path_char *root, char *out, int cap);   // updater.cpp
extern "C" UN_API int un_update_test_build(const un_path_char *root);   // updater.cpp

const Options UPDATE_MODES = {{"auto", "Automatic"}, {"manual", "Manual"}};

// The installed version as the launcher shows it (updater.version_text: its numbers joined by dots), "" for none
std::string installed_version(const State &state) {
    const std::wstring root = widen_utf8(state.root);
    std::string text = native_text([&](char *o, int c) { return un_update_installed(port::arg(root).c_str(), o, c); });
    if (text.empty()) return "";
    std::string out;
    size_t at = 0;
    while (at <= text.size()) {
        size_t dot = text.find('.', at);
        if (dot == std::string::npos) dot = text.size();
        const std::string part = text.substr(at, dot - at);
        char *end = nullptr;
        const long n = std::strtol(part.c_str(), &end, 10);
        if (part.empty() || *end) return "";   // not a version: as Python's int() would fail
        out += (out.empty() ? "" : ".") + std::to_string(n);
        at = dot + 1;
    }
    return out;
}

Value page_launcher(const State &state) {
    const std::string p = "native:launcher:";
    std::vector<Value> rows;
    const Value *mode = state.config.get("update_mode");
    rows.push_back(row(p + "row:update_mode", "Launcher updates",
                       "Automatic: a new version installs by itself when no game or import is running. Manual: the "
                       "UPDATE button installs it.",
                       choice(p + "update_mode", mode ? *mode : Value::text("manual"), UPDATE_MODES, "")));
    const std::string version = installed_version(state);
    const bool test_build = un_update_test_build(port::arg(widen_utf8(state.root)).c_str()) != 0;
    // the launcher always checks at start: multiplayer stays off while a newer version is out and not installed
    rows.push_back(row(p + "row:check_now", "Check for a new version",
                       "Installed: " + (version.empty() ? std::string("source checkout (update it with git)") : version) +
                           (test_build ? " (unofficial test build, not an official release: it does not update itself)" : "") +
                           ". The launcher checks at every start; multiplayer stays off until a new version is installed.",
                       button(p + "check_now", "Check now", "secondary")));
    Value page = array();
    page.items.push_back(section(p + "updates", "Updates", with_separators(std::move(rows))));
    // every setting in one file: export it, or import one (core.cpp settings_export / settings_import)
    std::vector<Value> backup;
    Value buttons = array();
    buttons.items.push_back(packed(button(p + "settings_export", "Export", "secondary"), "left"));
    buttons.items.push_back(packed(button(p + "settings_import", "Import", "secondary"), "left"));
    backup.push_back(row(p + "row:settings", "Save or load your settings",
                         "Export saves all your launcher settings (folders, game, graphics, controls and audio settings, "
                         "account names) to a file; passwords stay on this PC. Import loads such a file "
                         "and replaces your current settings when the launcher starts again.",
                         box(p + "buttons:settings", "h", std::move(buttons))));
    page.items.push_back(section(p + "settings", "Settings", with_separators(std::move(backup))));
    std::vector<Value> logs;   // ADVANCED's Performance log (its id still goes to act_advanced)
    logs.push_back(toggle_row(state, "diagnostics"));
    page.items.push_back(section(p + "logs", "Logs", with_separators(std::move(logs))));
    Value credits = array();
    credits.items.push_back(label("native:tools:credits", CREDITS, DIM, CARD, 9));
    page.items.push_back(section(p + "credits", "Credits", std::move(credits)));
    return page;
}

// ------------------------------------------------------------------------------------------------ release notes

// A release's notes (GitHub Markdown, lines wrapped by hand) as plain blocks: {heading?, text}. A heading line ("## Fixes")
// is a heading; "* " or "- " starts a point; any other line carries on the block before it. Emphasis marks and
// backticks go, a link keeps its text.
std::vector<std::pair<bool, std::string>> notes_blocks(const std::string &markdown) {
    auto plain = [](std::string s) {
        std::string out;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '*' || s[i] == '`' || (s[i] == '_' && i + 1 < s.size() && s[i + 1] == '_')) {
                if (s[i] == '_') ++i;
                continue;
            }
            if (s[i] == '[') {   // [text](address) -> text
                const size_t close = s.find("](", i), end = close == std::string::npos ? close : s.find(')', close);
                if (end != std::string::npos) {
                    out += s.substr(i + 1, close - i - 1);
                    i = end;
                    continue;
                }
            }
            out += s[i];
        }
        return out;
    };
    std::vector<std::pair<bool, std::string>> blocks;
    bool open = false;   // the last block takes more lines
    size_t at = 0;
    while (at <= markdown.size()) {
        size_t end = markdown.find('\n', at);
        if (end == std::string::npos) end = markdown.size();
        std::string line = markdown.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t lead = line.find_first_not_of(" \t");
        if (lead == std::string::npos) {
            open = false;
            continue;
        }
        line = line.substr(lead);
        if (line[0] == '#') {
            blocks.push_back({true, plain(line.substr(std::min(line.find_first_not_of('#'), line.size())))});
            blocks.back().second.erase(0, blocks.back().second.find_first_not_of(' '));
            open = false;
        } else if (line.size() > 1 && (line[0] == '*' || line[0] == '-') && line[1] == ' ') {
            blocks.push_back({false, "\xe2\x80\xa2  " + plain(line.substr(2))});
            open = true;
        } else if (open) {
            blocks.back().second += " " + plain(line);
        } else {
            blocks.push_back({false, plain(line)});
            open = true;
        }
    }
    return blocks;
}

// RELEASE NOTES: what changed in the newest 10 versions, newest first (core.cpp fetches them from GitHub).
Value page_release_notes(const State &state) {
    const std::string p = "native:release_notes:";
    const Value &notes = state.release_notes;
    const std::string status = str_or(notes.get("state"), "");
    Value page = array();
    if (status != "ready") {
        Value items = array();
        if (status == "failed") {
            items.items.push_back(label(p + "error", "The release notes could not be loaded: " +
                                                         str_or(notes.get("error"), "") , MUTED, CARD, 9));
            items.items.push_back(row(p + "row:again", "Try again", "", button(p + "again", "Try again", "secondary")));
        } else {
            items.items.push_back(label(p + "loading", "Loading the release notes from GitHub...", MUTED, CARD, 9));
        }
        page.items.push_back(section(p + "notes", "Release notes", std::move(items)));
        return page;
    }
    const Value *releases = notes.get("releases");
    if (!releases || releases->items.empty()) {
        Value items = array();
        items.items.push_back(label(p + "none", "No releases were found.", MUTED, CARD, 9));
        page.items.push_back(section(p + "notes", "Release notes", std::move(items)));
        return page;
    }
    int n = 0;
    for (const Value &release : releases->items) {
        const std::string tag = str_or(release.get("tag"), ""), date = str_or(release.get("date"), "");
        const std::string id = p + std::to_string(n++);
        Value items = array();
        int k = 0;
        for (const auto &[heading, text] : notes_blocks(str_or(release.get("notes"), ""))) {
            Value l = label(id + ":" + std::to_string(k++), text, heading ? GOLD : "#f2efe8", CARD, heading ? 10 : 9);
            if (heading) l.set("bold", Value::boolean(true));
            items.items.push_back(std::move(l));
        }
        if (items.items.empty()) items.items.push_back(label(id + ":empty", "No notes for this version.", DIM, CARD, 9));
        Value s = section(id, tag + (date.empty() ? "" : "  \xc2\xb7  " + date), std::move(items));
        s.set("column", Value::text("wide"));   // one column, the newest at the top and the older ones under it
        page.items.push_back(std::move(s));
    }
    return page;
}

bool act_release_notes(const std::string &id, const std::string &kind, Changes &changes) {
    if (kind != "button" || id != "native:release_notes:again") return false;
    changes.call = Value::object();
    changes.call.set("name", Value::text("release_notes_again"));
    return true;
}

// The update mode runs the launcher's change_update_mode (it also shows or starts the update); Check now its check.
bool act_launcher(const std::string &id, const std::string &kind, const Value &value, Changes &changes) {
    const std::string p = "native:launcher:";
    if (id.compare(0, p.size(), p) != 0) return false;
    const std::string key = id.substr(p.size());
    if (kind == "choice" && key == "update_mode" && has_option(UPDATE_MODES, text_of(value))) {
        changes.call = Value::object();
        changes.call.set("name", Value::text("update_mode"));
        changes.call.set("value", Value::text(text_of(value)));
        return true;
    }
    if (kind == "button" && key == "check_now") {
        changes.call = Value::object();
        changes.call.set("name", Value::text("check_updates"));
        return true;
    }
    if (kind == "button" && (key == "settings_export" || key == "settings_import")) {
        changes.call = Value::object();
        changes.call.set("name", Value::text(key));
        return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------ controls


const char *const FIELD = "#222228";
const char *const FIELD_HI = "#2c2c34";
const char *const STOP_RED = "#c4553f";
const char *const BINDINGS_HINT = "To bind, click a slot and press the key or mouse button you want; right-click a "
                                  "slot to clear it. While you play, the game holds the mouse until you Alt+Tab or "
                                  "open the menu with Insert. A controller can be used at any time.";

const Value &control_tables() {
    static Value tables;
    static bool ready = false;
    if (!ready) {
        std::string text(1 << 18, '\0');
        if (un_controls_tables(&text[0], (int)text.size()) == 0) json::parse(text.c_str(), tables);
        ready = true;
    }
    return tables;
}
const Value *control_table(const char *name) { return control_tables().get(name); }

Value controls_call(const char *what, const Value &in) {
    const std::string arg = json::dump(in, false);
    Value out;
    json::parse(native_text([&](char *o, int c) { return un_controls(what, arg.c_str(), o, c); }).c_str(), out);
    return out;
}

Options pairs_of(const char *table) {
    Options o;
    if (const Value *t = control_table(table))
        for (auto &p : t->items) if (p.items.size() == 2) o.push_back({text_of(p.items[0]), text_of(p.items[1])});
    return o;
}

bool in_list(const char *table, const std::string &v) {
    if (const Value *t = control_table(table))
        for (auto &x : t->items) if (x.kind == Value::String && x.s == v) return true;
    return false;
}

// the controllers: (count, first one's style, held buttons) through SDL (gamepads.cpp); count -1: no SDL
struct Pads { int count = -1; std::string style; std::vector<std::string> held; };
Pads pad_state(const State &state) {
    static int sdl = -1;
    Pads p;
    if (sdl < 0) {
        const std::wstring root = widen_utf8(state.root);
        sdl = un_pad_init(port::arg(root).c_str()) ? 1 : 0;
    }
    if (!sdl) return p;
    const std::string text = native_text([&](char *o, int c) { return un_pad_state(o, c); });
    std::vector<std::string> lines;
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        lines.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    while (lines.size() < 3) lines.push_back("");
    p.count = std::atoi(lines[0].c_str());
    p.style = lines[1];
    size_t a = 0;
    const std::string &h = lines[2];
    while (a < h.size()) {
        size_t e = h.find(' ', a);
        if (e == std::string::npos) e = h.size();
        if (e > a) p.held.push_back(h.substr(a, e - a));
        a = e + 1;
    }
    return p;
}

// icon style for buttons: an explicit xbox / playstation setting wins; Auto asks SDL what is plugged in and falls
// back to Xbox
std::string pad_style(const State &state, const Value *settings) {
    const std::string style = settings ? str_or(settings->get("prompts"), "auto") : "auto";
    if (style == "xbox" || style == "playstation") return style;
    const Pads p = pad_state(state);
    return p.style.empty() ? "xbox" : p.style;
}

std::string pad_name(const std::string &button, bool ps) {
    if (const Value *names = control_table("PAD_NAMES"))
        if (const Value *n = names->get(button))
            if (n->items.size() == 2) return text_of(n->items[ps ? 1 : 0]);
    return button;
}

Value slot_label(const std::string &id, const std::string &text, bool waiting, bool click) {
    Value l = label(id, text, waiting ? GOLD : TEXT, waiting ? FIELD_HI : FIELD, 9);
    l.set("click", Value::boolean(click));
    l.set("rclick", Value::boolean(click));
    l.set("slot", Value::boolean(click));
    return l;
}

Value packed_fill(Value item, const char *side, const char *fill) {
    item.set("side", Value::text(side));
    item.set("fill", Value::text(fill));
    item.set("expand", Value::boolean(false));
    return item;
}

// the capture state launcher-qt keeps for this page: {"capturing": [action, slot] | null, "pad_capture": action | null,
// "pad_started": ms, "pad_held": [buttons], "hint": text, "hint_error": bool}
struct Capture {
    std::string action;   // a key slot waiting
    long long slot = -1;
    std::string pad;      // a controller slot waiting
};
Capture capture_of(const State &state) {
    Capture c;
    if (const Value *k = state.ui.get("capturing"))
        if (k->items.size() == 2) { c.action = text_of(k->items[0]); c.slot = k->items[1].i; }
    if (const Value *p = state.ui.get("pad_capture")) c.pad = text_of(*p);
    return c;
}

// The Last of Us does other things with the buttons than the Collection: there they carry their own names
std::string button_name(const State &state, const std::string &action, const std::string &shown) {
    static const std::pair<const char *, const char *> names[] = {
        {"cross", "Cross"}, {"circle", "Circle"}, {"square", "Square"}, {"triangle", "Triangle"},
        {"l1", "L1"}, {"r1", "R1"}, {"l2", "L2"}, {"r2", "R2"}, {"WEAPONS (D-PAD)", "D-PAD"}};
    if (is_tlou(state))
        for (auto &n : names) if (action == n.first) return n.second;
    return shown;
}

Value page_controls(const State &state) {
    const std::string p = "native:controls:";
    const Value *settings = game_settings(state);
    auto setting = [&](const char *key, Value fallback) {
        const Value *v = settings ? settings->get(key) : nullptr;
        return v ? *v : fallback;
    };
    Value page = array();

    std::vector<Value> mouse;
    mouse.push_back(row(p + "row:mouse", "Mouse", "", toggle(p + "mouse", setting("mouse", Value::boolean(true)).truthy())));
    mouse.push_back(row(p + "row:mouse_sens", "Sensitivity", "",
                        choice(p + "mouse_sens", setting("mouse_sens", Value::text("1.0")), pairs_of("MOUSE_SENSITIVITIES"), "")));
    mouse.push_back(row(p + "row:mouse_aim_sens", "Aiming", "",
                        choice(p + "mouse_aim_sens", setting("mouse_aim_sens", Value::text("1.0")), pairs_of("MOUSE_AIM_FACTORS"), "")));
    mouse.push_back(row(p + "row:mouse_vertical", "Up/down", "",
                        choice(p + "mouse_vertical", setting("mouse_vertical", Value::text("1.0")), pairs_of("MOUSE_FACTORS"), "")));
    mouse.push_back(row(p + "row:mouse_invert", "Invert Y", "",
                        toggle(p + "mouse_invert", setting("mouse_invert", Value::boolean(false)).truthy())));
    mouse.push_back(row(p + "row:mouse_invert_x", "Invert X", "",
                        toggle(p + "mouse_invert_x", setting("mouse_invert_x", Value::boolean(false)).truthy())));
    page.items.push_back(section(p + "mouse_section", "Mouse", with_separators(std::move(mouse))));

    std::vector<Value> pad;
    pad.push_back(row(p + "row:vibration", "Controller vibration", "",
                      toggle(p + "vibration", setting("vibration", Value::boolean(true)).truthy())));
    if (!is_tlou(state))   // the icons are the Collection's
        pad.push_back(row(p + "row:prompts", "Button icons", "Auto follows the device you play with (a controller's own buttons).",
                          choice(p + "prompts", setting("prompts", Value::text("auto")), pairs_of("PROMPT_MODES"), "")));
    // the sticks' dead zones (GitHub #195), in whole percent of the travel
    const char *const zones[][3] = {
        {"dead_zone_left", "Left stick dead zone", "Movement up to this much of the stick's travel counts as none (against drift). 0%: every movement counts."},
        {"dead_zone_right", "Right stick dead zone", "Movement up to this much of the stick's travel counts as none (against drift). 0%: every movement counts."},
        {"anti_dead_zone_left", "Left stick anti-dead zone", "Small movements past the dead zone start at this much, skipping the game's own dead zone (about 15%)."},
        {"anti_dead_zone_right", "Right stick anti-dead zone", "Small movements past the dead zone start at this much, skipping the game's own dead zone (about 15%)."}};
    for (auto &z : zones) {
        const Value v = setting(z[0], Value::text("0"));
        pad.push_back(row(p + "row:" + z[0], z[1], z[2], slider(p + z[0], zone_percent(&v), 0, 90, "%")));
    }
    page.items.push_back(section(p + "controller", "Controller", with_separators(std::move(pad))));

    // Bindings: the hint, Reset controls, then the two columns of groups (keys / mouse, and the controller button)
    std::vector<Value> bindings;
    const Value *hint = state.ui.get("hint");
    const Value *error = state.ui.get("hint_error");
    bindings.push_back(label(p + "hint", hint && !text_of(*hint).empty() ? text_of(*hint) : BINDINGS_HINT,
                             error && error->truthy() ? STOP_RED : MUTED, CARD, 9));
    Value reset = array();
    reset.items.push_back(packed(button(p + "reset", "Reset controls", "secondary"), "left"));
    bindings.push_back(box(p + "reset_box", "h", std::move(reset)));

    const Capture cap = capture_of(state);
    const Value merged = controls_call("merged", setting("controls", Value::null()));
    const Value merged_pad = controls_call("merged_pad", setting("pad_controls", Value::null()));
    const Value *pad_defaults = control_table("PAD_DEFAULTS"), *pad_fixed = control_table("PAD_FIXED");
    const std::string style = pad_style(state, settings);
    const bool ps = style == "playstation";
    Value columns[2] = {array(), array()};
    int index = 0;
    if (const Value *groups = control_table("CONTROL_GROUPS"))
        for (auto &g : groups->items) {
            if (g.items.size() != 2) continue;
            Value &column = columns[index < 2 ? 0 : 1];
            column.items.push_back(packed_fill(label(p + "group:" + text_of(g.items[0]), button_name(state, text_of(g.items[0]), text_of(g.items[0])), GOLD, CARD, 9),
                                               "top", "x"));
            for (auto &entry : g.items[1].items) {
                if (entry.items.size() != 2) continue;
                const std::string action = text_of(entry.items[0]);
                Value line = array();
                Value name = label(p + "action:" + action, button_name(state, action, text_of(entry.items[1])), TEXT, CARD, 9);
                name.set("w", Value::integer(196));   // a fixed name column, so the slots line up as a grid
                line.items.push_back(packed(std::move(name), "left"));
                const Value *list = merged.get(action);
                for (int slot = 0; slot < 2; ++slot) {
                    const bool waiting = cap.action == action && cap.slot == slot;
                    Value b = list && (size_t)slot < list->items.size() ? list->items[slot] : Value::null();
                    const std::string text = waiting ? "Press a key\xe2\x80\xa6" : text_of(controls_call("label", b));
                    line.items.push_back(packed(slot_label(p + "slot:" + action + ":" + std::to_string(slot), text, waiting, true),
                                                "left"));
                }
                // third cell: the controller binding drawn as an icon; only rebindable actions accept clicks
                const bool changeable = pad_defaults && pad_defaults->get(action);
                Value cell;
                if (cap.pad == action) {
                    cell = slot_label(p + "pad:" + action, "Press a button\xe2\x80\xa6", true, changeable);
                } else {
                    const Value *bv = changeable ? merged_pad.get(action) : (pad_fixed ? pad_fixed->get(action) : nullptr);
                    const std::string b = bv && bv->kind == Value::String ? bv->s : "";
                    const Value *def = pad_defaults ? pad_defaults->get(action) : nullptr;
                    if (!def && pad_fixed) def = pad_fixed->get(action);
                    if (b.empty()) {
                        cell = slot_label(p + "pad:" + action, "\xe2\x80\x94", false, changeable);
                    } else if (ps && def && text_of(*def) == b && (action == "touchpad_left" || action == "touchpad_right")) {
                        cell = slot_label(p + "pad:" + action, action == "touchpad_left" ? "Touchpad left" : "Touchpad right",
                                          false, changeable);
                    } else {
                        cell = slot_label(p + "pad:" + action, "", false, changeable);
                        Value icon = Value::object(), buttons = array(), labels = array();
                        size_t a = 0;
                        while (a <= b.size()) {   // a combination: its buttons
                            size_t e = b.find('+', a);
                            if (e == std::string::npos) e = b.size();
                            const std::string part = b.substr(a, e - a);
                            buttons.items.push_back(Value::text(part));
                            labels.items.push_back(Value::text(pad_name(part, ps)));
                            a = e + 1;
                        }
                        icon.set("buttons", std::move(buttons));
                        icon.set("labels", std::move(labels));
                        icon.set("style", Value::text(style));
                        cell.set("pad", std::move(icon));
                    }
                }
                line.items.push_back(packed(std::move(cell), "left"));
                Value row_box = box(p + "line:" + action, "h", std::move(line));
                column.items.push_back(packed_fill(std::move(row_box), "top", "x"));
            }
            ++index;
        }
    Value grid_row = Value::object();
    grid_row.set("t", Value::text("box"));
    grid_row.set("dir", Value::text("h"));
    Value cols = array();
    for (int c = 0; c < 2; ++c) {   // Movement and Weapons on the left, Actions on the right, sharing the line
        Value column = box(p + "column:" + std::to_string(c), "v", std::move(columns[c]));
        column.set("share", Value::boolean(true));
        cols.items.push_back(std::move(column));
    }
    grid_row.set("items", std::move(cols));
    grid_row.set("center", Value::boolean(true));   // the grid keeps a readable width, centred in the card
    grid_row.set("maxw", Value::integer(1360));
    Value inner_items = array();
    inner_items.items.push_back(std::move(grid_row));
    Value scroller = Value::object();   // the scrolling list (a canvas holding the grid)
    scroller.set("t", Value::text("box"));
    scroller.set("dir", Value::text("v"));
    scroller.set("id", Value::text(p + "scroll"));
    Value scroller_items = array();
    scroller_items.items.push_back(box(p + "grid", "v", std::move(inner_items)));
    scroller.set("items", std::move(scroller_items));
    scroller.set("side", Value::text("left"));
    scroller.set("fill", Value::text("both"));
    scroller.set("expand", Value::boolean(true));
    Value holder_items = array();
    holder_items.items.push_back(std::move(scroller));
    bindings.push_back(box(p + "holder", "h", std::move(holder_items)));
    Value bindings_section = section(p + "bindings", "Bindings", with_separators(std::move(bindings)));
    bindings_section.set("column", Value::text("wide"));   // the whole width, under Mouse and Controller
    page.items.push_back(std::move(bindings_section));
    return page;
}

// the ui state after a change: what it was, with these fields replaced
Value ui_with(const State &state, std::initializer_list<std::pair<const char *, Value>> fields) {
    Value ui = state.ui.is_object() ? state.ui : Value::object();
    for (auto &f : fields) ui.set(f.first, f.second);
    return ui;
}

long long now_ms() {
    return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool act_controls(const State &state, const std::string &id, const std::string &kind, const Value &value, Changes &changes) {
    const std::string p = "native:controls:";
    if (id.compare(0, p.size(), p) != 0) return false;
    const std::string key = id.substr(p.size()), v = text_of(value);
    const Value *settings = game_settings(state);
    const std::string name = game_name(state);
    const Capture cap = capture_of(state);
    auto saved_keys = [&]() {
        return ui_with(state, {{"capturing", Value::null()}, {"pad_capture", Value::null()},
                               {"hint", Value::text("Saved for " + name + ". To bind, click a slot and press the key "
                                                                          "or mouse button you want; right-click a "
                                                                          "slot to clear it.")},
                               {"hint_error", Value::boolean(false)}});
    };
    auto saved_pad = [&]() {
        return ui_with(state, {{"pad_capture", Value::null()},
                               {"hint", Value::text("Saved for " + name + ". To clear a controller slot, right-click "
                                                                          "it; Reset controls goes back to the "
                                                                          "original layout.")},
                               {"hint_error", Value::boolean(false)}});
    };
    auto error = [&](const std::string &text) {
        return ui_with(state, {{"capturing", Value::null()}, {"hint", Value::text(text)}, {"hint_error", Value::boolean(true)}});
    };
    auto set_binding = [&](const std::string &action, long long slot, const Value &binding) {
        Value in = Value::object();
        in.set("controls", settings && settings->get("controls") ? *settings->get("controls") : Value::null());
        in.set("action", Value::text(action));
        in.set("slot", Value::integer(slot));
        in.set("binding", binding);
        changes.game.set("controls", controls_call("set_binding", in));
        changes.ui = saved_keys();
    };
    auto set_pad_binding = [&](const std::string &action, const Value &button) {
        Value in = Value::object();
        in.set("pad_controls", settings && settings->get("pad_controls") ? *settings->get("pad_controls") : Value::null());
        in.set("action", Value::text(action));
        in.set("button", button);
        changes.game.set("pad_controls", controls_call("set_pad_binding", in));
        changes.ui = saved_pad();
    };
    const Value *pad_defaults = control_table("PAD_DEFAULTS");

    // the mouse and controller settings (change_game_setting saves controls to the game's settings file too)
    if (kind == "toggle" && (key == "mouse" || key == "mouse_invert" || key == "mouse_invert_x" || key == "vibration")) {
        changes.game.set(key, Value::boolean(value.truthy()));
        return true;
    }
    if (kind == "slider" && (key == "dead_zone_left" || key == "dead_zone_right" || key == "anti_dead_zone_left" ||
                             key == "anti_dead_zone_right")) {
        changes.game.set(key, Value::text(std::to_string(zone_percent(&value))));
        return true;
    }
    if (kind == "choice") {
        const char *table = key == "mouse_sens" ? "MOUSE_SENSITIVITIES" : key == "mouse_aim_sens" ? "MOUSE_AIM_FACTORS"
                          : key == "mouse_vertical" ? "MOUSE_FACTORS" : key == "prompts" ? "PROMPT_MODES" : nullptr;
        if (!table || !has_option(pairs_of(table), v)) return false;
        changes.game.set(key, Value::text(v));
        return true;
    }
    if (kind == "button" && key == "reset") {   // asks first: the launcher's reset_controls
        changes.call = Value::object();
        changes.call.set("name", Value::text("reset_controls"));
        changes.ui = ui_with(state, {{"capturing", Value::null()}, {"pad_capture", Value::null()}});
        return true;
    }
    // a key / mouse slot: click waits for an input, right-click clears it
    if (key.compare(0, 5, "slot:") == 0) {
        const size_t colon = key.rfind(':');
        const std::string action = key.substr(5, colon - 5);
        const long long slot = std::atoll(key.c_str() + colon + 1);
        const Value *merged = control_table("DEFAULT_CONTROLS");
        if (!merged || !merged->get(action) || slot < 0 || slot > 1) return false;
        if (kind == "click") {
            changes.ui = ui_with(state, {{"capturing", [&] { Value a = array(); a.items = {Value::text(action), Value::integer(slot)}; return a; }()},
                                         {"pad_capture", Value::null()}});
            return true;
        }
        if (kind == "rclick") { set_binding(action, slot, Value::null()); return true; }
        return false;
    }
    // a controller slot: click waits for a button (or a stick), right-click clears it
    if (key.compare(0, 4, "pad:") == 0) {
        const std::string action = key.substr(4);
        if (!pad_defaults || !pad_defaults->get(action)) return false;
        if (kind == "rclick") { set_pad_binding(action, Value::null()); return true; }
        if (kind != "click") return false;
        const Pads pads = pad_state(state);
        if (pads.count < 0) {
            changes.ui = error("Controller support is unavailable (SDL3.dll is missing).");
            return true;
        }
        if (pads.count == 0) {
            changes.ui = ui_with(state, {{"capturing", Value::null()}, {"pad_capture", Value::null()},
                                         {"hint", Value::text("Plug in a controller and select the slot again.")},
                                         {"hint_error", Value::boolean(true)}});
            return true;
        }
        Value held = array();
        for (auto &h : pads.held) held.items.push_back(Value::text(h));
        const bool stick = action.compare(0, 3, "ls_") == 0 || action.compare(0, 3, "rs_") == 0;
        changes.ui = ui_with(state, {{"capturing", Value::null()}, {"pad_capture", Value::text(action)},
                                     {"pad_started", Value::integer(now_ms())}, {"pad_held", held},
                                     {"hint", Value::text(stick ? "Move a stick, or press Escape to cancel."
                                                                : "Press a controller button or trigger, or Escape to cancel.")},
                                     {"hint_error", Value::boolean(false)}});
        return true;
    }
    // what the window captured while a slot waits: {"key": Tk keysym} or {"mouse": button name}
    if (kind == "capture" && key == "capture") {
        const std::string keysym = value.get("key") ? text_of(*value.get("key")) : "";
        const std::string mouse = value.get("mouse") ? text_of(*value.get("mouse")) : "";
        if (!cap.pad.empty()) {   // a controller slot waits: Escape cancels
            if (keysym == "Escape") changes.ui = ui_with(state, {{"pad_capture", Value::null()}});
            return true;
        }
        if (cap.action.empty()) return true;
        if (!keysym.empty()) {
            if (in_list("RESERVED_KEYS", keysym)) {
                changes.ui = error(keysym + " can't be bound: the game window uses it (Insert for the menu, F9 for "
                                            "input recording, comma between bindings). Try another key.");
                return true;
            }
            std::string sdl;
            if (const Value *t = control_table("TK_TO_SDL"))
                if (const Value *n = t->get(keysym)) sdl = text_of(*n);
            if (sdl.empty() && keysym.size() == 1 && std::isalnum((unsigned char)keysym[0]))
                sdl = std::string(1, (char)std::toupper((unsigned char)keysym[0]));
            if (sdl.empty()) {
                changes.ui = error("The key " + keysym + " isn't supported for bindings. Try another key.");
                return true;
            }
            set_binding(cap.action, cap.slot, Value::text("key:" + sdl));
            return true;
        }
        if (!mouse.empty()) {
            if (in_list("STICK_ACTIONS", cap.action)) {
                changes.ui = error("Only keys can drive stick directions, since the mouse moves the camera on its own.");
                return true;
            }
            set_binding(cap.action, cap.slot, Value::text("mouse:" + mouse));
        }
        return true;
    }
    // the controller slot waiting: a new button (or stick) binds it; 8 seconds without one cancel
    if (kind == "poll" && key == "pad_poll") {
        if (cap.pad.empty()) return true;
        const Pads pads = pad_state(state);
        std::vector<std::string> before;
        if (const Value *h = state.ui.get("pad_held")) for (auto &x : h->items) before.push_back(text_of(x));
        auto has = [](const std::vector<std::string> &l, const std::string &x) { return std::find(l.begin(), l.end(), x) != l.end(); };
        std::vector<std::string> order;
        if (const Value *sdl = control_table("SDL_BUTTONS")) for (auto &x : sdl->items) order.push_back(text_of(x));
        for (const char *x : {"lefttrigger", "righttrigger", "lstick", "rstick"}) order.push_back(x);
        const bool stick_action = cap.pad.compare(0, 3, "ls_") == 0 || cap.pad.compare(0, 3, "rs_") == 0;
        std::vector<std::string> pressed, fresh;
        for (auto &b : order)
            if (has(pads.held, b) && !has(before, b)) {
                pressed.push_back(b);
                if ((b == "lstick" || b == "rstick") == stick_action) fresh.push_back(b);
            }
        Value still = array();   // held &= now held
        for (auto &b : before) if (has(pads.held, b)) still.items.push_back(Value::text(b));
        Value ui = ui_with(state, {{"pad_held", still}});
        if (stick_action && !pressed.empty() && fresh.empty()) {
            ui.set("hint", Value::text("Move and Look take a stick. Move a stick."));
            ui.set("hint_error", Value::boolean(true));
        }
        if (!fresh.empty()) {
            set_pad_binding(cap.pad, Value::text(fresh[0]));
            return true;
        }
        const Value *started = state.ui.get("pad_started");
        if (started && now_ms() - started->i > 8000) ui.set("pad_capture", Value::null());
        changes.ui = ui;
        return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------ multiplayer

// The two Multiplayer tabs: Uncharted 3's (u3mp) and Uncharted 2's (multiplayer). The launcher runs the imports; it
// sends what the page shows in state["mp"]: {"u3": {state (state.json's fields), running, auto, step, progress [n,
// total], ready, why, on, data}, "u2": {state, running, auto, step, progress, found (the game data folder found),
// dir (the import folder)}}. The online section after them is the private module's (the launcher adds it).

const char *const STOP_RED_MP = "#c4553f";

// The voice chat of both Multiplayer tabs (config u3mp_voice / u2mp_voice and *_voice_volume; the values are those of
// UNCHARTED_VOICE* and UNCHARTED_U2MP_VOICE*)
const std::vector<std::pair<std::string, std::string>> VOICE_MODES = {
    {"off", "Off"}, {"open", "Open mic"}, {"ptt", "Push to talk"}};
const std::vector<std::pair<std::string, std::string>> VOICE_VOLUMES = {
    {"0.5", "50%"}, {"1", "100%"}, {"1.5", "150%"}, {"2", "200%"}};

// a setting's text when it is set (Python: config.get(key) or ...)
std::string config_set(const State &state, const std::string &key) {
    const Value *v = state.config.get(key);
    return v && v->truthy() ? py_str(*v) : "";
}

const Value &mp_of(const State &state, const char *game) {
    static const Value none = Value::object();
    const Value *mp = state.mp.get(game);
    return mp && mp->is_object() ? *mp : none;
}

Value bold_label(const std::string &id, const std::string &text, const char *fg) {
    Value l = label(id, text, fg, CARD, 10);
    l.set("bold", Value::boolean(true));
    return l;
}

Value progress_bar(const std::string &id, const Value &mp) {
    double v = 0.0;
    if (const Value *p = mp.get("progress"))
        if (p->items.size() >= 2) {
            auto num = [](const Value &x) { return x.kind == Value::Float ? x.f : (double)x.i; };
            const double n = num(p->items[0]), total = num(p->items[1]);
            if (total) v = std::max(0.0, std::min(1.0, n / total));
        }
    Value b = Value::object(), number;
    number.kind = Value::Float;
    number.f = v;
    b.set("t", Value::text("progress"));
    b.set("id", Value::text(id));
    b.set("v", number);
    return b;
}

// a row of buttons (Choose / Clear ...) and the line under it
Value buttons_box(const std::string &p, const std::string &key, std::initializer_list<std::pair<const char *, const char *>> list) {
    Value line = array();
    for (auto &b : list) line.items.push_back(packed(button(p + key + ":" + b.first, b.second, "secondary"), "left"));
    return box(p + "buttons:" + key, "h", std::move(line));
}

// a framed text box as a row's control (the online section's field look); typing sends "entry" actions with its text.
// secret: shown as dots (a password)
Value entry_well(const std::string &p, const std::string &key, const std::string &v, bool secret = false) {
    Value e = Value::object();
    e.set("t", Value::text("entry"));
    e.set("id", Value::text(p + "field:" + key));
    e.set("v", Value::text(v));
    e.set("secret", Value::boolean(secret));
    e = packed_fill(std::move(e), "top", "x");
    e.set("expand", Value::boolean(true));
    Value items = array();
    items.items.push_back(std::move(e));
    return box(p + "well:" + key, "v", std::move(items));
}

// The Voice chat rows of a Multiplayer tab (prefix "u3mp_" or "u2mp_": config <prefix>voice, <prefix>voice_key,
// <prefix>voice_volume). The core also writes them to the voice settings file the running game reads (core.cpp).
std::vector<Value> voice_rows(const State &state, const std::string &p, const std::string &prefix, const std::string &about) {
    std::vector<Value> voice;
    voice.push_back(row(p + "row:voice", "Voice chat", about,
                        choice(p + "voice", Value::text(config_str(state, prefix + "voice", "open")), VOICE_MODES, "open")));
    voice.push_back(row(p + "row:voice_key", "Push-to-talk key",
                        "The key you hold to talk when Voice chat is Push to talk (a key name such as T, V, Left Alt "
                        "or CapsLock).",
                        entry_well(p, "voice_key", config_str(state, prefix + "voice_key", "T"))));
    voice.push_back(row(p + "row:voice_volume", "Voice volume", "How loud the other players are.",
                        choice(p + "voice_volume", Value::text(config_str(state, prefix + "voice_volume", "1")),
                               VOICE_VOLUMES, "1")));
    return voice;
}

std::string strip_spaces(const std::string &s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
// the Import step's row: where the files go and the import in one, its buttons side by side: IMPORT (RE-IMPORT /
// UPDATE once there was one), Cancel while it runs, the files folder's Change and Open (folder: its button key) and the
// log. The import's current step follows as a line of its own (import_step).
Value import_row(const std::string &p, const Value &mp, bool again, const std::string &folder, const std::string &hint) {
    Value line = array();
    line.items.push_back(packed(button(p + "import", again ? "RE-IMPORT / UPDATE" : "IMPORT", "primary"), "left"));
    if (const Value *r = mp.get("running"); r && r->truthy())
        line.items.push_back(packed(button(p + "cancel", "Cancel", "secondary"), "left"));
    line.items.push_back(packed(button(p + folder + ":change", "Change folder", "secondary"), "left"));
    line.items.push_back(packed(button(p + folder + ":open", "Open folder", "secondary"), "left"));
    line.items.push_back(packed(button(p + "log", "Open import log", "secondary"), "left"));
    return row(p + "row:import", "Import", hint, box(p + "actions", "h", std::move(line)));
}
void import_step(const std::string &p, const Value &mp, std::vector<Value> &setup) {
    const std::string step = mp.get("step") ? text_of(*mp.get("step")) : "";
    if (!step.empty()) setup.push_back(label(p + "step", step, MUTED, CARD, 9));
}
// the files folder and, beside it, U3 Data / U2 Data (the update from Sony and the decrypted EBOOT)
std::string import_folders(const Value &mp, const char *key) {
    return (mp.get(key) ? text_of(*mp.get(key)) : "") +
           (mp.get("ps3_data") ? "\nThe update from Sony and the prepared EBOOT: " + text_of(*mp.get("ps3_data")) : "");
}

std::string joined(const Value *list, size_t first, const char *sep) {
    std::string out;
    if (!list) return out;
    for (size_t i = 0; i < list->items.size() && i < first; ++i) out += (i ? sep : "") + py_str(list->items[i]);
    return out;
}

std::string fixed1(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.1f", v);
    return b;
}

// What the PS4 update is made from (core.cpp ps4pkg_*: each a launcher.json key; empty = the launcher's own choice)
struct PkgInput { const char *key, *title, *hint, *unset; };
const PkgInput PS4PKG_INPUTS[] = {
    {"ps4_game", "PS4 game", "The dumped PS4 game folder (CUSA02320 or another region's).", "Not chosen: the launcher's game folder."},
    {"ps4_update", "PS4 update 1.02", "The dumped update 1.02 folder (not needed when the game folder already holds it).",
     "Not chosen: the launcher's update folder."},
    {"ps3_game", "PS3 game", "The dumped PS3 Uncharted 3 folder (disc or RPCS3's dev_hdd0/game).",
     "Not chosen: the multiplayer import's PS3 folders."},
    {"ps3_update", "PS3 update 1.19", "The PS3 update 1.19 folder (e.g. BCES01670 in RPCS3's dev_hdd0/game).",
     "Not chosen: the multiplayer import's PS3 folders."},
    {"ps3_elf", "PS3 EBOOT.elf (1.19)", "The EBOOT.elf of update 1.19.", "Not chosen: the multiplayer import's EBOOT."},
    {"out", "Where the update goes", "The folder the update's files and project.gp4 are written to.",
     "Not chosen: the multiplayer data folder."},
};

// the makers' state from the core (core.cpp pkg_model): "ps4", "ps3_u2", "ps3_u3"
const Value &pkg_of(const State &state, const std::string &maker) {
    static const Value none = Value::object();
    const Value *pkg = state.mp.get("pkg");
    const Value *m = pkg && pkg->is_object() ? pkg->get(maker) : nullptr;
    return m && m->is_object() ? *m : none;
}

// a maker's progress line, when it has one
void pkg_status(const std::string &p, const std::string &key, const Value &m, std::vector<Value> &rows) {
    const std::string status = str_or(m.get("status"), "");
    if (!status.empty()) rows.push_back(label(p + "line:" + key + "_status", status, DIM, CARD, 9));
}

// what a release is, where it is not the plain disc release (for its line in the list below)
const std::pair<const char *, const char *> PS3_EDITIONS[] = {
    {"BCUS99086", "Game of the Year"}, {"BCES01670", "Game of the Year"}, {"BCES01692", "Game of the Year"},
    {"BCAS25014", "Game of the Year"}, {"NPUA80858", "Free to Play"}, {"NPEA00422", "Free to Play"},
    {"BCUS98257", "Game of the Year"}, {"BCAS20142", "Game of the Year"}, {"NPUA80698", "Game of the Year"},
    {"BCUS90641", "Game of the Year"},
    {"BCJS70021", "the Best"}, {"BCJS75003", "the Best"},
    {"NPUA80960", "digital"}, {"NPEA00435", "digital"}, {"NPJA00096", "digital"}, {"NPHA80243", "digital"},
};
// The releases of a game in the PS3 package maker's list, named by the game ID on the disc, its region and edition:
// first "not chosen" (the player's own copy), then those with an update on Sony's server (ps3updates.h: their package
// is made without a copy of the game), then the others, which are made from the player's own copy like "not chosen".
Options ps3pkg_releases(const std::string &game) {
    Options o = {{"", game == "tlou" ? "Not chosen" : "Not chosen: my own copy"}};
    const std::vector<std::string> ids = ps3titles::package_ids(game), sony = ps3updates::releases(ids);
    for (int own = 0; own < 2; ++own)
        for (const std::string &id : ids) {
            if (id.size() != 9 || id == "NPUA70051") continue;   // a folder name of the import's list, the beta: no release
            if ((std::find(sony.begin(), sony.end(), id) == sony.end()) != (own == 1)) continue;
            const char region = id[2];
            std::string name = id.substr(0, 4) + "-" + id.substr(4) + "  " +
                               (region == 'U' ? "America" : region == 'E' ? "Europe" : region == 'J' ? "Japan"
                                : region == 'K' ? "Korea" : "Asia");
            for (const auto &e : PS3_EDITIONS)
                if (id == e.first) name += std::string(", ") + e.second;
            o.push_back({id, name + (own ? " (own copy)" : "")});
        }
    return o;
}

// The PS3 package maker of one game: MAKE, the player's release ("Your PS3 release"), then a fold-out with the folder
// the package goes to. With a release chosen the package is made from that release's update, which the launcher
// downloads from Sony. Not chosen, it is made from the player's own PS3 copy, the one the multiplayer import uses; with
// none known MAKE asks for the copy. The launcher gets the rest by itself, as the import does (core.cpp ps3pkg_make).
// The PS3 player's RPCN account, RPCN server and community DNS are set in the game itself (its R2 RPCN menu), not here.
void ps3pkg_rows(const State &state, const std::string &p, const std::string &game, std::vector<Value> &rows) {
    const bool last = game == "tlou";   // The Last of Us: always from the chosen release's update
    const std::string title = last ? "The Last of Us" : game == "u2" ? "Uncharted 2" : "Uncharted 3";
    rows.push_back(row(p + "row:crossplay_ps3", "PS3 package maker",
                       last ? "Makes a package of the PS3 game's update 1.11 that plays online through RPCN, so PS3 players can "
                              "play with you: still untested on a PS3, and you need update 1.11 too. Choose your release below and "
                              "press MAKE: the launcher downloads that release's update from Sony and makes the package from it."
                            :
                       "Makes an update package of " + title + " for a PS3 (or RPCS3) that plays online through RPCN, so "
                       "PS3 players can play with you. Choose your release below and press MAKE: the launcher downloads "
                       "that release's update from Sony and makes the package from it, with no copy of the game. Without "
                       "a release chosen it is made from your own PS3 copy: the one your multiplayer import uses, or the "
                       "one MAKE asks for.",
                       button(p + "crossplay:ps3_" + game, "MAKE", "primary")));
    const Options releases = ps3pkg_releases(game);
    std::string release = config_set(state, "ps3pkg_" + game + "_title");
    if (!has_option(releases, release)) release.clear();
    rows.push_back(row(p + "row:ps3pkg:" + game + ":title", "Your PS3 release",
                       // one sentence: the page shows a hint's first sentence only (short_hint)
                       "The game ID on your " + title + " disc and its case, or the game's folder name in RPCS3 (for example " +
                           releases[1].second.substr(0, 10) + "): the launcher downloads that release's update from Sony and makes the package from it" +
                           (last ? "." : ", and a release marked \"own copy\" has no update there, so its package "
                           "is made from your own PS3 copy."),
                       dropdown(p + "ps3pkg:" + game + ":title", Value::text(release), releases)));
    const Value &m = pkg_of(state, "ps3_" + game);
    const std::string key = "ps3pkg:" + game + ":out", chosen = config_set(state, "ps3pkg_" + game + "_out");
    std::vector<Value> inputs;
    inputs.push_back(row(p + "row:" + key, "Where the package goes", "The folder the .pkg file is written to.",
                         buttons_box(p, key, {{"choose", "Choose"}, {"clear", "Clear"}})));
    inputs.push_back(label(p + "line:" + key,
                           !chosen.empty() ? chosen : str_or(m.get("out"), "") + "  (not chosen: the " + (last ? "launcher's" : "multiplayer") + " data folder)", DIM, CARD,
                           9));
    rows.push_back(folded_group(p + "ps3pkg_" + game, "PS3 package: where it goes", std::move(inputs)));
    pkg_status(p, "ps3pkg_" + game, m, rows);
}

// The PS4 update maker (Uncharted 3's multiplayer): MAKE, then a fold-out with the folders it is made from
void ps4pkg_rows(const State &state, const std::string &p, std::vector<Value> &rows) {
    rows.push_back(row(p + "row:crossplay_ps4", "PS4 package maker",
                       "Makes the collection's update for a PS4 or PS5 with Uncharted 3's multiplayer, so PS4 and PS5 "
                       "players can play with you. It writes the update's files and a project.gp4 from your own dumps; "
                       "your PKG tool builds the update package from them.",
                       button(p + "crossplay:ps4", "MAKE", "primary")));
    std::vector<Value> inputs;
    for (const PkgInput &in : PS4PKG_INPUTS) {
        const std::string key = std::string("ps4pkg:") + in.key;
        inputs.push_back(row(p + "row:" + key, in.title, in.hint, buttons_box(p, key, {{"choose", "Choose"}, {"clear", "Clear"}})));
        const std::string chosen = config_set(state, std::string("ps4pkg_") + in.key);
        inputs.push_back(label(p + "line:" + key, chosen.empty() ? in.unset : chosen, DIM, CARD, 9));
    }
    rows.push_back(folded_group(p + "ps4pkg", "PS4 update: what it is made from", std::move(inputs)));
    pkg_status(p, "ps4pkg", pkg_of(state, "ps4"), rows);
}

// Crossplay: the console packages that let PS3 and PS4 players play with the PC players (game "u2", "u3" or "tlou"). The PS4
// update has Uncharted 3's multiplayer only.
Value crossplay_section(const State &state, const std::string &p, const std::string &game) {
    std::vector<Value> rows;
    ps3pkg_rows(state, p, game, rows);
    if (game == "u3") ps4pkg_rows(state, p, rows);
    return section(p + "crossplay", "Crossplay", with_separators(std::move(rows)));
}

// The makers' buttons and text boxes on a Multiplayer tab (crossplay_section) -> core.cpp pkg_call: "crossplay:ps4" ->
// "ps4pkg", "ps4pkg:<input>:choose" -> "ps4pkg_<input>_choose", "crossplay:ps3_<game>" -> "ps3pkg_<game>",
// "ps3pkg:<game>:out:choose" -> "ps3pkg_<game>_out_choose".
bool act_pkg(const std::string &key, const std::string &kind, const Value &value, Changes &changes) {
    // "Your PS3 release" ("ps3pkg:<game>:title"): launcher.json "ps3pkg_<game>_title", one of the list's title ids
    if (kind == "dropdown" && key.size() > 13 && key.compare(0, 7, "ps3pkg:") == 0 && key.compare(key.size() - 6, 6, ":title") == 0) {
        const std::string game = key.substr(7, key.size() - 13), v = text_of(value);
        if ((game != "u2" && game != "u3" && game != "tlou") || !has_option(ps3pkg_releases(game), v)) return false;
        changes.config.set("ps3pkg_" + game + "_title", Value::text(v));
        return true;
    }
    auto call = [&changes](std::string name) {
        for (auto &c : name) if (c == ':') c = '_';
        changes.call = Value::object();
        changes.call.set("name", Value::text(name));
        return true;
    };
    if (kind == "button") {
        if (key == "crossplay:ps4" || key.compare(0, 7, "ps4pkg:") == 0) return call(key == "crossplay:ps4" ? "ps4pkg" : key);
        if (key == "crossplay:ps3_u2" || key == "crossplay:ps3_u3" || key == "crossplay:ps3_tlou") return call("ps3pkg_" + key.substr(14));
        if (key.compare(0, 7, "ps3pkg:") == 0) return call(key);
    }
    return false;
}

// The Multiplayer tabs' setup, one step at a time, until the player finishes it (launcher.json mp_setup "done"): the
// same rows as the full page, shown per step, each step checked by the core (core.cpp u3_checks / u2_checks) with a
// green check or a red X and its reason, and Next only after a good step. The last steps are the import (good once
// imported) and the RPCN account, whose sign-in, friends and recent players the online library adds under the page.
struct MpStep {
    const char *title;
    const char *check;                    // the core's check ("" = none; "import" = the import's state)
    std::vector<std::string> ids;         // the rows of this step (their id after the page's prefix); empty = the rest
};
long long mp_step_now(const State &state, const char *page, const std::vector<std::string> &states) {
    int first_open = (int)states.size();
    for (size_t i = 0; i < states.size(); ++i)
        if (states[i] != "ok") { first_open = (int)i + 1; break; }
    const long long saved = config_num(state, std::string(page) + "_setup_step", 1);
    return std::max(1LL, std::min(saved, (long long)first_open));
}
std::vector<std::string> mp_step_states(const Value &mp, const std::vector<MpStep> &steps, bool imported, bool running,
                                        bool failed) {
    std::vector<std::string> out;
    const Value *checks = mp.get("checks");
    for (auto &s : steps) {
        const std::string c = s.check;
        if (c == "import") out.push_back(imported ? "ok" : running ? "now" : failed ? "bad" : "none");
        else if (c.empty()) out.push_back("ok");
        else {
            const Value *v = checks ? checks->get(c) : nullptr;
            out.push_back(v ? str_or(v->get("state"), "none") : "none");
        }
    }
    return out;
}
Value mp_wizard(const State &state, const char *page, const std::string &game, const Value &mp,
                std::vector<Value> &rows, const std::vector<MpStep> &steps, bool imported, bool running, bool failed) {
    const std::string p = std::string("native:") + page + ":";
    const std::vector<std::string> states = mp_step_states(mp, steps, imported, running, failed);
    const int now = (int)mp_step_now(state, page, states);
    const MpStep &step = steps[now - 1];
    const Value *checks = mp.get("checks");

    // this step's rows: those named by it, or for the import step every row no other step names
    auto claimed = [&](const std::string &id) {
        for (auto &s : steps)
            for (auto &k : s.ids)
                if (id == p + k) return true;
        return false;
    };
    std::vector<Value> body;
    std::vector<const Value *> mine;   // in the step's own order (the import step: the page's)
    if (step.ids.empty()) {
        for (auto &r : rows) {
            const std::string id = str_or(r.get("id"), "");
            if (std::string(step.check) == "import" && !claimed(id) && !id.empty()) mine.push_back(&r);
        }
    } else
        for (auto &k : step.ids)
            for (auto &r : rows)
                if (str_or(r.get("id"), "") == p + k) mine.push_back(&r);
    for (const Value *rp : mine) {
        const Value &r = *rp;
        Value row_copy = r;   // the full page numbers its rows ("1b. ..."); the steps number themselves
        for (const char *field : {"title", "text"}) {
            const std::string t = str_or(r.get(field), "");
            size_t k = 0;
            while (k < t.size() && ((t[k] >= 0x30 && t[k] <= 0x39) || (t[k] >= 0x61 && t[k] <= 0x63))) ++k;
            if (k > 0 && t.compare(k, 2, ". ") == 0) row_copy.set(field, Value::text(t.substr(k + 2)));
        }
        body.push_back(std::move(row_copy));
    }
    // the step's check: the reason, green or red (the import step: its files folder's, "data")
    const Value *check = !checks ? nullptr : std::string(step.check) == "import" ? checks->get("data")
                         : step.check[0] ? checks->get(step.check) : nullptr;
    if (check) {
        const std::string st = str_or(check->get("state"), "none");
        Value line = array();
        line.items.push_back(packed(status_mark(p + "check:mark", st, 0), "left"));
        line.items.push_back(packed(label(p + "check:why", str_or(check->get("reason"), ""),
                                          st == "ok" ? OK_GREEN : st == "bad" ? BAD_RED : MUTED, CARD, 10), "left"));
        body.push_back(box(p + "check", "h", std::move(line)));
        const std::string detail = str_or(check->get("detail"), "");   // e.g. the files a bad update dump lacks
        if (!detail.empty()) {
            Value d = label(p + "check:detail", detail, DIM, CARD, 9);
            d.set("mono", Value::boolean(true));
            body.push_back(std::move(d));
        }
    }

    Value nav = array();
    if (now > 1) nav.items.push_back(packed(button(p + "wizard_back", "Back", "secondary"), "left"));
    if (now < (int)steps.size() && step.check[0] && std::string(step.check) != "import")
        nav.items.push_back(packed(button(p + "wizard_recheck", "Check again", "secondary"), "left"));
    const bool last = now == (int)steps.size();
    Value next = button(p + (last ? "wizard_finish" : "wizard_next"), last ? "Finish" : "Next", "primary");
    if (states[now - 1] != "ok") next.set("disabled", Value::boolean(true));
    nav.items.push_back(packed(std::move(next), "right"));

    std::vector<StepLine> lines;
    for (size_t i = 0; i < steps.size(); ++i) {
        const Value *c = checks && steps[i].check[0] ? checks->get(steps[i].check) : nullptr;
        const std::string why = std::string(steps[i].check) == "import" ? (imported ? "Imported." : "")
                                : c ? str_or(c->get("reason"), "") : "";
        lines.push_back({steps[i].title, states[i], why});
    }
    std::vector<Value> items;
    // beside the tab's sections: a wider list of steps, so their names stay on one line
    stepper(items, p, lines, now, std::move(body), std::move(nav), 2.3);

    Value list = array();
    for (auto &i : items) list.items.push_back(std::move(i));
    Value out = array();
    out.items.push_back(section(p + "wizard", "Set up " + game + " multiplayer", std::move(list)));
    return out;
}
// Back / Next / Check again / Finish of a Multiplayer tab's steps; Next only past a good step (checked again here)
bool act_mp_wizard(const State &state, const char *page, const std::vector<MpStep> &steps, const std::string &key,
                   Changes &changes) {
    if (key.compare(0, 5, "goto:") == 0) {   // a done step's check: back to that step
        changes.config.set(std::string(page) + "_setup_step", Value::integer(std::max(1, std::atoi(key.c_str() + 5))));
        changes.config.set(std::string(page) + "_view", Value::text(""));
        return true;
    }
    if (key == "account_view" || key == "steps_view") {   // the account entry under the steps, and back
        changes.config.set(std::string(page) + "_view", Value::text(key == "account_view" ? "account" : ""));
        return true;
    }
    if (key != "wizard_back" && key != "wizard_next" && key != "wizard_finish" && key != "wizard_recheck") return false;
    const Value &mp = mp_of(state, page == std::string("u3mp") ? "u3" : "u2");
    const Value *st = mp.get("state");
    const std::string status = st ? str_or(st->get("status"), "") : "";
    const bool running = mp.get("running") && mp.get("running")->truthy();
    const bool imported = page == std::string("u3mp") ? mp.get("ready") && mp.get("ready")->truthy()
                                                       : status == "imported" || status == "partial";
    const std::vector<std::string> states = mp_step_states(mp, steps, imported, running, status == "failed");
    const int now = (int)mp_step_now(state, page, states);
    if (key == "wizard_recheck") {   // look at the folders again now (the core keeps its checks for a few seconds)
        changes.call = Value::object();
        changes.call.set("name", Value::text("mp_recheck"));
        return true;
    }
    if (key == "wizard_finish") {
        if (states[now - 1] != "ok") return true;
        changes.call = Value::object();
        changes.call.set("name", Value::text("mp_finish"));
        return true;
    }
    int next = key == "wizard_back" ? now - 1 : states[now - 1] == "ok" ? now + 1 : now;
    next = std::max(1, std::min(next, (int)steps.size()));
    changes.config.set(std::string(page) + "_setup_step", Value::integer(next));
    return true;
}
const std::vector<MpStep> &u3_steps() {
    static const std::vector<MpStep> s = {
        {"PS4 update 1.02", "update", {"row:update", "line:update"}},   // update_rows; the campaigns play without it
        // the game folder, or a package with its RAP (its update from Sony and the EBOOT come at Import: core.cpp
        // ps3_prepare)
        {"PS3 Game", "disc", {"row:disc"}},
        {"DLC files", "rpcs3", {"row:rpcs3"}},   // the DLC map packs: optional
        {"Import", "import", {}},   // where the files go and the import, one row (import_row)
    };
    return s;
}
const std::vector<MpStep> &u2_steps() {
    static const std::vector<MpStep> s = {
        {"PS4 update 1.02", "update", {"row:update", "line:update"}},   // update_rows; the campaigns play without it
        {"PS3 Game", "ps3", {"row:ps3"}},
        {"DLC files", "rdata", {"row:data"}},
        {"Import", "import", {}},   // where the files go and the import, one row (import_row)
    };
    return s;
}

// The Storage option of a Multiplayer tab: keep only the PS3 files updates need (the import does it: --keep-ps3), and
// a line with what is kept now. prefix: u3mp_ / u2mp_ (launcher.json <prefix>keep_ps3, the toggle's call).
std::vector<Value> keep_rows(const State &state, const std::string &p, const Value &s, const std::string &prefix,
                             const std::string &game, const std::string &sizes) {
    std::vector<Value> rows;
    rows.push_back(row(p + "row:keep_ps3", "Keep only the PS3 files updates need (saves space)",
                       "Saves disk space only. Keeps the PS3 files updates need (" + sizes + "), so you can delete your "
                       "PS3 " + game + " folders.",
                       toggle(p + "keep_ps3", config_bool(state, prefix + "keep_ps3", false))));
    const Value *kept = s.get("ps3_kept");
    const Value no_kept = Value::object();
    const Value &k = kept && kept->is_object() ? *kept : no_kept;
    const std::string kept_error = str_or(k.get("error"), "");
    std::string keep_text;
    if (!config_bool(state, prefix + "keep_ps3", false)) {
        keep_text = "Off: the import reads your PS3 folders.";
    } else if (k.get("complete") && k.get("complete")->truthy()) {
        const Value *size = k.get("size");
        const double bytes = !size ? 0.0 : size->kind == Value::Float ? size->f : (double)size->i;
        keep_text = "On: " + fixed1(bytes / 1e9) + " GB kept in " + str_or(k.get("folder"), "") + ". Your PS3 " + game +
                    " folders are no longer needed by the import; you can delete them.";
        if (!kept_error.empty()) keep_text += " Last refresh: " + kept_error + ".";
    } else if (!kept_error.empty()) {
        keep_text = "On, not done: " + kept_error + ".";
    } else {
        keep_text = "On: the PS3 files are kept when the next import or update finishes.";
    }
    rows.push_back(label(p + "line:keep_ps3", keep_text, DIM, CARD, 9));
    return rows;
}

// The online library's part (one framed list: status lines, sign-in, create account, friends, recent players) laid out
// as a dashboard: a strip of three status tiles (DNS, server, account; the account's with its picker), then cards with a
// heading each: RPCN account | Friends, Recently played. Items go to a card by their id; the library's own small capital titles are replaced by the card headings. narrow: the cards one under the other (OVERVIEW's column).
std::vector<Value> rpcn_dashboard(const std::string &p, const Value &sec, bool narrow) {
    // the library's items, unwrapped from its frame
    std::vector<Value> list;
    if (const Value *its = sec.get("items"))
        for (auto &i : its->items) {
            if (str_or(i.get("id"), "") == "online:frame") {
                if (const Value *in = i.get("items"))
                    for (auto &j : in->items) list.push_back(j);
            } else {
                list.push_back(i);
            }
        }
    auto find = [](const Value &n, const std::string &id, auto &&self) -> const Value * {
        if (str_or(n.get("id"), "") == id) return &n;
        if (const Value *its = n.get("items"))
            for (auto &i : its->items)
                if (const Value *f = self(i, id, self)) return f;
        return nullptr;
    };
    auto text_in = [&](const std::string &id) {
        for (auto &n : list)
            if (const Value *f = find(n, id, find)) return str_or(f->get("text"), "");
        return std::string();
    };
    auto first_sentence = [](std::string t) {
        const size_t dot = t.find(". ");
        return dot == std::string::npos ? t : t.substr(0, dot + 1);
    };
    // the server's name: from "ACCOUNT ON <server>"
    std::string server = text_in("online:account_title");
    if (server.compare(0, 11, "ACCOUNT ON ") == 0) server = server.substr(11);
    else server.clear();

    // a row of the library's (by its id) and the control in it: the pickers move up into the status tiles
    auto row_of = [&](const std::string &id) -> const Value * {
        for (auto &n : list)
            if (const Value *f = find(n, id, find)) return f;
        return nullptr;
    };
    auto control_of = [&](const std::string &row_id) -> const Value * {
        const Value *r = row_of(row_id);
        return r ? r->get("control") : nullptr;
    };
    auto dot_color = [&](const std::string &key) {
        const Value *d = row_of("online:dot:" + key);
        return d ? str_or(d->get("color"), "") : std::string();
    };

    // the status strip: DNS, the RPCN server, the account with its picker, so switching needs no scrolling (wide layout
    // only; the cards keep the picker in OVERVIEW's column)
    std::set<std::string> moved;   // the rows whose picker is in a tile now
    auto tile = [&](const std::string &key, const std::string &name, const std::string &value, std::string color,
                    const std::string &row_id) {
        Value top = array();
        if (!color.empty()) {
            Value dot = Value::object();
            dot.set("t", Value::text("dot"));
            dot.set("id", Value::text(p + "rpcn_dot:" + key));
            dot.set("color", Value::text(color));
            top.items.push_back(packed(std::move(dot), "left"));
        }
        top.items.push_back(packed(label(p + "rpcn_tile_name:" + key, name, DIM, CARD, 8), "left"));
        std::vector<Value> part;
        part.push_back(box(p + "rpcn_tile_top:" + key, "h", std::move(top)));
        const bool grey = color.empty() || color == DIM || color == "#6c6a70";
        Value v = label(p + "rpcn_tile_value:" + key, value.empty() ? "-" : value, grey ? "#f2efe8" : color.c_str(), CARD,
                        12);
        v.set("bold", Value::boolean(true));
        part.push_back(std::move(v));
        if (const Value *c = row_id.empty() ? nullptr : control_of(row_id)) {
            part.push_back(gap(2));
            Value pick = packed(*c, "top");
            pick.set("fill", Value::text("x"));   // the picker across the tile
            part.push_back(std::move(pick));
            moved.insert(row_id);
        }
        return panel(p + "rpcn_tile:" + key, std::move(part));
    };
    std::string account = text_in("online:status:account");   // "Signed in as NAME - 23 friends": "NAME - 23 friends"
    if (account.compare(0, 13, "Signed in as ") == 0) account = account.substr(13);
    std::vector<Value> strip;
    if (!narrow) {
        const std::string dns = text_in("online:status:dns");   // The Last of Us needs none
        if (!dns.empty()) strip.push_back(tile("dns", "COMMUNITY DNS", dns, dot_color("dns"), ""));
        strip.push_back(tile("server", "RPCN SERVER", server.empty() ? "RPCN" : server, "", ""));
        strip.push_back(tile("account", "RPCN ACCOUNT", account, dot_color("account"), "online:row:account"));
    }

    // the cards: which one an item belongs to, by its id
    enum Card { ACCOUNT, FRIENDS, RECENT, NONE };
    auto card_of = [](std::string id) -> Card {
        if (id.compare(0, 7, "online:") == 0) id = id.substr(7);
        if (id.compare(0, 4, "row:") == 0) id = id.substr(4);
        if (id.compare(0, 6, "field:") == 0) id = id.substr(6);
        auto starts = [&](const char *s) { return id.compare(0, std::strlen(s), s) == 0; };
        if (starts("recent") || id == "sep_recent") return RECENT;
        if (starts("friend") || starts("add") || id == "sep_friends") return FRIENDS;
        if (starts("account") || starts("login") || starts("create") || starts("new_") || id == "user" ||
            id == "pass" || id == "token" || id == "save" || id == "connect" || id == "resend" || id == "form_cancel" ||
            id == "message")
            return ACCOUNT;
        return NONE;
    };
    // the library's titles the headings replace, and its status block (now the strip)
    auto dropped = [&](const std::string &id) {
        static const char *const ids[] = {"online:banner", "online:account_title",
                                           "online:friends_title", "online:recent_title", "online:login_title",
                                           "online:add_title", "online:sep_friends",
                                           "online:sep_recent"};
        for (auto *d : ids)
            if (id == d) return true;
        return moved.count(id) > 0;
    };
    // a box that only groups items under a title (the sign-in box, the add-friend box): its items without the title
    auto unwrap = [&](const Value &n, std::vector<Value> &out) {
        const std::string id = str_or(n.get("id"), "");
        if ((id == "online:login_box" || id == "online:add_box") && n.get("items")) {
            for (auto &i : n.get("items")->items)
                if (!dropped(str_or(i.get("id"), ""))) out.push_back(short_hint(i));
            return;
        }
        out.push_back(short_hint(n));
    };
    std::vector<Value> body[3];
    Card at = ACCOUNT;
    for (auto &n : list) {
        const std::string id = str_or(n.get("id"), "");
        const Card c = card_of(id);
        if (c != NONE) at = c;
        if (dropped(id) || str_or(n.get("t"), "") == "sep") continue;
        unwrap(n, body[at]);
    }
    std::string sign_in = text_in("online:login_title");   // "SIGN IN WITH YOUR RPCN ACCOUNT" -> a sentence
    for (size_t k = 0; k < sign_in.size(); ++k)
        sign_in[k] = k == 0 ? sign_in[k] : (char)std::tolower((unsigned char)sign_in[k]);
    if (size_t r = sign_in.find("rpcn"); r != std::string::npos) sign_in.replace(r, 4, "RPCN");
    struct Head { const char *key, *title; std::string sub; };
    const Head heads[3] = {
        {"account", "RPCN account", sign_in.empty() ? (server.empty() ? "" : "On " + server + ".") : sign_in + "."},
        {"friends", "Friends", "Add friends by their RPCN name; they show here when you are signed in."},
        {"recent", "Recently played", "The players you met in your last matches."},
    };
    auto card = [&](int k) {
        std::vector<Value> part;
        part.push_back(heading(p + "rpcn_head:" + heads[k].key, heads[k].title, 13));
        if (!heads[k].sub.empty())
            part.push_back(label(p + "rpcn_sub:" + heads[k].key, heads[k].sub, MUTED, CARD, 9));
        part.push_back(gap(4));
        for (auto &i : body[k]) part.push_back(std::move(i));
        return panel(p + "rpcn_card:" + heads[k].key, std::move(part));
    };

    std::vector<Value> out;
    if (narrow) {   // OVERVIEW's column: the friends first, then a quick way to change the account
        for (int k : {FRIENDS, RECENT, ACCOUNT})
            if (!body[k].empty()) out.push_back(card(k));
        return out;
    }
    const std::vector<double> columns(strip.size(), 1.0);
    out.push_back(grid(p + "rpcn_strip", std::move(strip), columns));
    if (const std::string intro = first_sentence(text_in("online:intro")); !intro.empty())
        out.push_back(label(p + "rpcn_intro", intro, DIM, CARD, 9));
    // two columns of cards, each as tall as its own content: the account on the left, the friends and the recent
    // players on the right
    auto column = [&](const std::string &key, std::initializer_list<int> ks) {
        Value col = array();
        for (int k : ks) {
            if (body[k].empty()) continue;
            if (!col.items.empty()) col.items.push_back(gap(10));
            Value c = card(k);
            c = packed(std::move(c), "top");
            c.set("fill", Value::text("x"));
            col.items.push_back(std::move(c));
        }
        return box(p + "rpcn_col:" + key, "v", std::move(col));
    };
    std::vector<Value> cols;
    cols.push_back(column("left", {ACCOUNT}));
    cols.push_back(column("right", {FRIENDS, RECENT}));
    out.push_back(grid(p + "rpcn_cols", std::move(cols), {1.0, 1.0}));
    return out;
}

// OVERVIEW's part of the online library, for the game picked at the top (its Multiplayer tab: `mp_tab`), made to fit
// the window without scrolling: the status lines (`pickers`: the DNS, the RPCN server and the RPCN account's list,
// one under the other), then the friends as a compact grid (dot, name, state; friend requests keep Accept / Decline,
// removing is on the Multiplayer tab) with "+N more" past FRIENDS_SHOWN. The recently played players go to `recent`
// (a box of their own under SINGLEPLAYER).
std::vector<Value> rpcn_overview(const std::string &p, const Value &sec, const std::string &mp_tab, std::vector<Value> &recent,
                                 Value &pickers) {
    constexpr size_t FRIENDS_SHOWN = 6;   // three lines of two: the box still fits a 700 px window
    std::vector<Value> list;
    if (const Value *its = sec.get("items"))
        for (auto &i : its->items) {
            if (str_or(i.get("id"), "") == "online:frame") {
                if (const Value *in = i.get("items"))
                    for (auto &j : in->items) list.push_back(j);
            } else {
                list.push_back(i);
            }
        }
    auto find = [](const Value &n, const std::string &id, auto &&self) -> const Value * {
        if (str_or(n.get("id"), "") == id) return &n;
        if (const Value *its = n.get("items"))
            for (auto &i : its->items)
                if (const Value *f = self(i, id, self)) return f;
        return nullptr;
    };
    auto node = [&](const std::string &id) -> const Value * {
        for (auto &n : list)
            if (const Value *f = find(n, id, find)) return f;
        return nullptr;
    };
    auto wide = [](Value v) {   // across its cell
        v = packed(std::move(v), "top");
        v.set("fill", Value::text("x"));
        return v;
    };
    std::vector<Value> out;

    // one under the other: the DNS server's state, the RPCN server, the picker of the RPCN account (or how to sign
    // in); each its name on the left and its list on the right
    Value picks = array();
    auto pick = [&](const std::string &key, const std::string &name, const std::string &row_id, Value fallback) {
        std::vector<Value> line;   // a grid: the name, then the list across the rest of the line
        Value n = label(p + "pick_name:" + key, name, DIM, CARD, 8);
        n.set("lineh", Value::integer(32));
        line.push_back(std::move(n));
        const Value *r = row_id.empty() ? nullptr : node(row_id);   // "": no list, the fallback
        const Value *c = r ? r->get("control") : nullptr;
        line.push_back(wide(c ? *c : std::move(fallback)));
        Value g = grid(p + "pick:" + key, std::move(line), {0.36, 1.0});
        g.set("gap", Value::integer(8));
        picks.items.push_back(std::move(g));
    };
    {
        if (const Value *s = node("online:status:dns"))
            pick("dns", "DNS", "",
                 label(p + "pick_none:dns", str_or(s->get("text"), ""), MUTED, CARD, 9));
    }
    std::string server = "RPCN";   // from "ACCOUNT ON <server>"
    if (const Value *t = node("online:account_title"))
        if (const std::string s = str_or(t->get("text"), ""); s.compare(0, 11, "ACCOUNT ON ") == 0) server = s.substr(11);
    pick("server", "SERVER", "", label(p + "pick_none:server", server, TEXT, CARD, 10));
    {   // no saved account yet: a way to the sign-in on the game's Multiplayer tab
        Value sign_in = array();
        sign_in.items.push_back(packed(button(p + "open:" + mp_tab, "Sign in", "secondary"), "left"));
        pick("account", "ACCOUNT", "online:row:account", box(p + "pick_signin", "h", std::move(sign_in)));
    }
    pickers = box(p + "picks", "v", std::move(picks));

    // the friends
    std::vector<Value> part;
    std::vector<Value> notes, requests, chips;
    size_t friends = 0;
    if (const Value *box_ = node("online:friends"))
        if (const Value *its = box_->get("items"))
            for (auto &f : its->items) {
                const std::string id = str_or(f.get("id"), "");
                if (id.compare(0, 14, "online:friend:") != 0) {   // "Sign in to see your friends." and such
                    notes.push_back(f);
                    continue;
                }
                // a friend: the dot, the name and the state; a request also Accept / Decline (removing a friend is on
                // the Multiplayer tab)
                Value line = array();
                bool asks = false;
                if (const Value *parts = f.get("items"))
                    for (auto &x : parts->items) {
                        const std::string xid = str_or(x.get("id"), "");
                        if (str_or(x.get("t"), "") == "button") {
                            if (xid.find("friend_accept:") == std::string::npos &&
                                xid.find("friend_decline:") == std::string::npos)
                                continue;
                            asks = true;
                        }
                        line.items.push_back(x);
                    }
                Value chip = box(id, "h", std::move(line));
                if (asks) requests.push_back(wide(std::move(chip)));
                else if (friends++ < FRIENDS_SHOWN) chips.push_back(std::move(chip));
            }
    {
        std::string count;   // "FRIENDS (23)" -> "23"
        if (const Value *t = node("online:friends_title")) {
            const std::string s = str_or(t->get("text"), "");
            const size_t a = s.find('('), b = s.find(')');
            if (a != std::string::npos && b != std::string::npos && b > a) count = s.substr(a + 1, b - a - 1);
        }
        if (count.empty() && friends > 0) count = std::to_string(friends);
        Value head = array();
        head.items.push_back(packed(heading(p + "friends_head", "Friends", 13), "left"));
        if (!count.empty()) {
            Value c = label(p + "friends_count", count, MUTED, CARD, 10);
            c.set("lineh", Value::integer(24));
            head.items.push_back(packed(std::move(c), "left"));
        }
        if (friends > FRIENDS_SHOWN)   // the rest on the Multiplayer tab
            head.items.push_back(packed(button(p + "open:" + mp_tab, "+" + std::to_string(friends - FRIENDS_SHOWN) + " more",
                                               "secondary"), "right"));
        part.push_back(box(p + "friends_head_line", "h", std::move(head)));
    }
    if (const Value *add = node("online:field:add")) part.push_back(wide(*add));
    if (const Value *said = node("online:friend_message")) part.push_back(*said);
    for (auto &n : notes) part.push_back(std::move(n));
    for (auto &r : requests) part.push_back(std::move(r));
    if (!chips.empty()) {
        Value g = grid(p + "friend_grid", std::move(chips), {1.0, 1.0});
        g.set("gap", Value::integer(6));   // close lines: more friends in view
        part.push_back(std::move(g));
    }
    out.push_back(panel(p + "friends_card", std::move(part)));

    // recently played, for the left column: the library's rows, at most four
    if (const Value *box_ = node("online:recent"))
        if (const Value *its = box_->get("items")) {
            size_t n = 0;
            for (auto &r : its->items)
                if (n++ < 4) recent.push_back(r);
        }
    return out;
}

// A Multiplayer tab's sections, the window's second side bar (window.cpp buildSections): the setup steps, the online
// library's part (community DNS, RPCN server and account, friends), the console package makers and the disk space option.
struct MpSection { const char *key, *title; };
const MpSection MP_SECTIONS[] = {{"import", "Import"}, {"account", "Account"}, {"crossplay", "Crossplay"}, {"storage", "Storage"}};

// the open one (launcher.json mp_section, for both games): until the player picks one, the import while multiplayer is
// not set up, else the account (The Last of Us: no import and no storage section, there is nothing to import)
bool mp_has(const State &state, const std::string &key) { return !is_tlou(state) || key == "account" || key == "crossplay"; }
std::string mp_section(const State &state) {
    const std::string chosen = config_set(state, "mp_section");
    for (auto &s : MP_SECTIONS)
        if (chosen == s.key && mp_has(state, chosen)) return chosen;
    return is_tlou(state) || config_set(state, "mp_setup") == "done" ? "account" : "import";
}

// The page: the list of sections, then the open one, full width
Value mp_layout(const State &state, const std::string &p, const std::string &game, Value wizard, std::vector<Value> storage,
                Value crossplay) {
    const std::string open = mp_section(state);
    Value list = array();
    for (auto &s : MP_SECTIONS) {
        if (!mp_has(state, s.key)) continue;
        Value e = Value::object();
        e.set("id", Value::text(p + "section:" + s.key));
        e.set("icon", Value::text(s.key));
        e.set("title", Value::text(s.title));
        e.set("selected", Value::boolean(open == s.key));
        list.items.push_back(std::move(e));
    }
    Value nav = Value::object();
    nav.set("t", Value::text("sections"));
    nav.set("open", Value::text(open));
    nav.set("items", std::move(list));
    Value page = array();
    page.items.push_back(std::move(nav));

    auto add = [&](const std::string &title, std::vector<Value> items) {
        Value rows = array();
        for (auto &i : items) rows.items.push_back(std::move(i));
        Value sec = section(p + "box:" + open, title, std::move(rows));
        sec.set("column", Value::text("wide"));
        page.items.push_back(std::move(sec));
    };
    auto rows_of = [](const Value &sec) {   // a section's rows with one-line descriptions, without its separators
        std::vector<Value> rows;
        if (const Value *its = sec.get("items"))
            for (auto &i : its->items)
                if (str_or(i.get("t"), "") != "sep") rows.push_back(short_hint(i));
        return rows;
    };
    if (open == "import") {
        std::vector<Value> steps;
        if (wizard.kind == Value::Array && !wizard.items.empty())
            if (const Value *its = wizard.items[0].get("items")) steps = its->items;
        add(game + " setup steps", std::move(steps));
    } else if (open == "account") {
        if (state.online_page.kind == Value::Array)
            for (auto &sec : state.online_page.items)
                add(str_or(sec.get("title"), "RPCN online play"), rpcn_dashboard(p, sec, false));
        if (page.items.size() == 1)   // no online library yet
            add("Account", {label(p + "no_online", "Account and friends come with Uncharted 3's multiplayer import.", DIM, CARD, 9)});
    } else if (open == "crossplay") {
        add("Crossplay", rows_of(crossplay));
    } else {
        for (auto &r : storage) r = short_hint(std::move(r));
        add("Storage", std::move(storage));
    }
    return page;
}

// Steps 2 and 3's other way: a PS3 package (.pkg) with its RAP licence, the game (step 2) or a DLC map pack (step 3),
// installed by the launcher (core.cpp ps3_install) with the keys from RPCS3's key files. A package is installed only
// with its RAP, except the game's own update (no licence). Its buttons sit beside the folder's (game_buttons); what is
// chosen, found or missing is the step's check line (core.cpp u3_checks / u2_checks).
// steps 2 and 3's buttons side by side: the folder's (each "<key>:<action>"), then the package's (key "pkg" for the
// game, "dlc" for a DLC)
Value game_buttons(const std::string &p, std::initializer_list<std::pair<const char *, const char *>> folder,
                   const std::string &key = "pkg") {
    Value line = array();
    for (auto &b : folder) line.items.push_back(packed(button(p + b.first, b.second, "secondary"), "left"));
    for (auto &b : std::initializer_list<std::pair<const char *, const char *>>{
             {":choose", "Choose PKG"}, {":rap", "Choose RAP"}, {":install", "Install"}})
        line.items.push_back(packed(button(p + key + b.first, b.second, "secondary"), "left"));
    return box(p + "buttons:" + key, "h", std::move(line));
}

Value page_u3mp(const State &state) {
    const std::string p = "native:u3mp:";
    const Value &mp = mp_of(state, "u3");
    const Value *st = mp.get("state");
    const Value none = Value::object();
    const Value &s = st && st->is_object() ? *st : none;
    const std::string status = str_or(s.get("status"), "");
    const bool running = mp.get("running") && mp.get("running")->truthy();
    const bool ready = mp.get("ready") && mp.get("ready")->truthy();
    const std::string why = mp.get("why") ? text_of(*mp.get("why")) : "";
    const Value *image = s.get("image");
    const std::string version = image && image->get("version") ? py_str(*image->get("version")) : "?";

    std::vector<Value> setup;
    setup.push_back(row(p + "row:ps3_u3", "1. Add your PS3 Uncharted 3 folders",
                        "Add two folders.\n"
                        "\xe2\x80\xa2 The game: your disc dump's PS3_GAME/USRDIR (it holds build/main/pak23.psarc; a Game of the Year "
                        "disc also holds the four DLC map packs).\n"
                        "\xe2\x80\xa2 RPCS3's dev_hdd0/game: it holds update 1.19 (e.g. BCES01670) and the DLC map packs you have, "
                        "from any region's release. Map packs that are not there are left out: their maps stay off. "
                        "That is all it needs: the game downloads its online game data (BCES01670DATA2) from the community "
                        "server when it goes online.",
                        buttons_box(p, "ps3_u3", {{"add", "Add folder"}, {"clear", "Clear"}})));
    const Value *folders = state.config.get("u3mp_ps3_u3");
    const std::string folder_text = folders && !folders->items.empty() ? joined(folders, (size_t)-1, "\n") : "None chosen yet.";
    setup.push_back(label(p + "line:ps3_u3", folder_text, DIM, CARD, 9));
    setup.push_back(import_row(p, mp,
                               status == "imported" || status == "partial" || status == "failed" || status == "running" ||
                                   status == "image-only",
                               "data", "Import converts your copy: the files (about 9 GB) go into the first folder below, the update from Sony and "
                                       "the prepared EBOOT into the second."));
    setup.push_back(label(p + "line:data", import_folders(mp, "data"), DIM, CARD, 9));
    import_step(p, mp, setup);
    setup.push_back(progress_bar(p + "bar", mp));

    // the import's state in one line (u3mp_refresh)
    std::string text;
    const char *colour;
    if (running) {
        text = mp.get("auto") && !text_of(*mp.get("auto")).empty()
                   ? "Updating the multiplayer files (launcher update; only what changed is redone)..." : "Importing...";
        colour = GOLD;
    } else if (ready && status == "imported") {
        text = "Imported v" + version + " (recipe " + (s.get("recipe_version") ? py_str(*s.get("recipe_version")) : "?") + ").";
        colour = TEXT;
    } else if (ready) {
        const Value *failed = s.get("failed");
        const size_t n = failed ? failed->items.size() : 0;
        text = "Imported v" + version + " with problems: " + std::to_string(n) + " step(s) failed (" + joined(failed, 4, ", ") +
               (n > 4 ? "..." : "") + "). Multiplayer can start, but the files those steps make are missing.";
        colour = GOLD;
    } else if (status == "failed") {
        text = "Failed at " + str_or(s.get("failed_at"), "?") + ": " + str_or(s.get("error"), "");
        colour = STOP_RED_MP;
    } else if (status == "running") {
        text = "The last import was interrupted. Press Import to continue it.";
        colour = GOLD;
    } else if (status == "image-only") {
        text = "Multiplayer image made; the files are not imported yet.";
        colour = MUTED;
    } else if (s.truthy() && !ready && !why.empty()) {
        text = "Not ready: " + why + ".";
        colour = GOLD;
    } else {
        text = "Not imported.";
        colour = MUTED;
    }
    const bool on = status == "imported" || status == "partial";
    if (on && !ready && !running) text += " Uncharted 3 starts without multiplayer until then.";
    setup.push_back(bold_label(p + "status", text, colour));
    setup.push_back(label(p + "note", "Takes a few hours and keeps running when the launcher is closed. After a launcher "
                                      "update only what changed is redone.", DIM, CARD, 9));

    std::vector<Value> storage = keep_rows(state, p, s, "u3mp_", "Uncharted 3", "about 14 GB of 51 GB");

    // voice chat with the other PC players (play.cpp passes it as UNCHARTED_VOICE*, read by u3voice)
    std::vector<Value> voice = voice_rows(state, p, "u3mp_",
                                          "Talk with the other PC players in the party and the match (PS3 and PS4 "
                                          "players can't hear you). Open mic sends whenever you speak; Ctrl+M mutes your "
                                          "microphone. Mute a player from the party or player list. Changes apply at "
                                          "once, also in a running game.");

    // the setup steps: the two folders each in a step of its own
    setup.erase(std::remove_if(setup.begin(), setup.end(), [&](const Value &v) {
                    const std::string id = str_or(v.get("id"), "");
                    return id == p + "row:ps3_u3" || id == p + "line:ps3_u3";
                }), setup.end());
    setup.push_back(row(p + "row:disc", "Your PS3 game",
                        "Choose your own Uncharted 3 disc dump's PS3_GAME/USRDIR folder (it holds build/main/pak23.psarc), "
                        "or install a package (.pkg) of your own copy with its RAP licence.",
                        game_buttons(p, {{"disc:choose", "Choose folder"}})));
    setup.push_back(row(p + "row:rpcs3", "Your DLC", DLC_HINT, game_buttons(p, {{"rpcs3:choose", "Choose folder"}}, "dlc")));
    for (auto &r : update_rows(state, p)) setup.push_back(std::move(r));
    Value wizard = mp_wizard(state, "u3mp", "Uncharted 3", mp, setup, u3_steps(), ready, running, status == "failed");
    (void)voice;   // on AUDIO now
    return mp_layout(state, p, "Uncharted 3", std::move(wizard), std::move(storage),
                     crossplay_section(state, p, "u3"));
}

Value page_u2mp(const State &state) {
    const std::string p = "native:multiplayer:";
    const Value &mp = mp_of(state, "u2");
    const Value *st = mp.get("state");
    const Value none = Value::object();
    const Value &s = st && st->is_object() ? *st : none;
    const std::string status = str_or(s.get("status"), "");
    const bool running = mp.get("running") && mp.get("running")->truthy();
    const bool imported = status == "imported" || status == "partial";

    // the same steps as Uncharted 3's page (page_u3mp), for Uncharted 2's import
    std::vector<Value> setup;
    setup.push_back(row(p + "row:ps3", "Your PS3 Uncharted 2",
                        "Choose your own Uncharted 2 game folder (the one with USRDIR, e.g. NPUA80698, or a disc dump's "
                        "PS3_GAME), or install a package (.pkg) of your own copy with its RAP licence.",
                        game_buttons(p, {{"ps3:choose", "Choose folder"}})));
    setup.push_back(row(p + "row:data", "Your DLC", DLC_HINT, game_buttons(p, {{"data:choose", "Choose folder"}}, "dlc")));
    setup.push_back(import_row(p, mp, imported || status == "failed" || status == "running", "dir",
                               "Import converts your copy: the files (about 1.1 GB, 2.2 GB with the DLC map packs) go into the "
                               "first folder below, the update from Sony and the prepared EBOOT into the second."));
    setup.push_back(label(p + "line:dir", import_folders(mp, "dir"), DIM, CARD, 9));
    import_step(p, mp, setup);
    setup.push_back(progress_bar(p + "bar", mp));
    std::string text;
    const char *colour;
    const Value *failed = s.get("failed");
    if (running) {
        const bool updating = (mp.get("auto") && !text_of(*mp.get("auto")).empty()) || (s.get("updating") && s.get("updating")->truthy());
        text = updating ? "Updating the multiplayer files (launcher update; only what changed is redone)..." : "Importing...";
        colour = GOLD;
    } else if (status == "imported") {
        text = "Imported (" + str_or(s.get("finished"), "?") + ").";
        colour = TEXT;
    } else if (status == "partial") {
        text = "Imported with problems: " + (failed && !failed->items.empty() ? "step(s) " + joined(failed, (size_t)-1, ", ") + " failed; " : std::string()) +
               "some files could not be made (see the import log).";
        colour = GOLD;
    } else if (status == "failed") {
        const std::string error = str_or(s.get("error"), "");
        text = "Import failed: " + (error.empty() ? std::string("see the import log") : error);
        colour = STOP_RED_MP;
    } else if (status == "running") {
        text = "The last import was interrupted. Press Import to continue it.";
        colour = GOLD;
    } else {
        text = "Not imported.";
        colour = MUTED;
    }
    if (!imported && !running) text += " Uncharted 2 starts without multiplayer until then.";
    // Imported without the online game data (NPUA80698DATA2: net-patch9 and the maps' spawn packages): the import says so
    // in "game_data" (core.cpp mp_state passes it on; for imports before it, made from the net-patch9 row). The import
    // never downloads it: the game does when the player picks Multiplayer online.
    if (imported && !running) {
        const Value *gd = s.get("game_data");
        const bool missing = gd && gd->is_object() && str_or(gd->get("status"), "") == "missing";
        if (missing)
            text += " Uncharted 2's online game data (skins, boosters, co-op upgrades, the maps' spawn data) comes from the "
                    "community server: the game downloads and converts it when you play online.";
    }
    setup.push_back(bold_label(p + "status", text, colour));
    setup.push_back(label(p + "note", "Takes a few minutes and keeps running when the launcher is closed. After a launcher "
                                      "update only what changed is redone.", DIM, CARD, 9));

    // voice chat with the other PC players (play.cpp passes it as UNCHARTED_U2MP_VOICE*, read by u2mp/voice.cpp)
    std::vector<Value> voice = voice_rows(state, p, "u2mp_",
                                          "Talk with the other PC players in the party and the match (PS3 players can't "
                                          "hear you). Open mic sends whenever you speak; Ctrl+M mutes your microphone. "
                                          "Mute a player from their player menu or the pause menu's Mute Players. "
                                          "Changes apply at once, also in a running game.");

    for (auto &r : update_rows(state, p)) setup.push_back(std::move(r));
    Value wizard = mp_wizard(state, "multiplayer", "Uncharted 2", mp, setup, u2_steps(), imported, running, status == "failed");
    (void)voice;   // on AUDIO now
    std::vector<Value> storage = keep_rows(state, p, s, "u2mp_", "Uncharted 2", "the files the import reads");
    return mp_layout(state, p, "Uncharted 2", std::move(wizard), std::move(storage),
                     crossplay_section(state, p, "u2"));
}

// Every button runs the launcher's own action (its dialogs, the import process); the switch too (it asks first).
// The Last of Us: Factions is part of the game, so there is nothing to import; its players come together through RPCN
Value page_tlou_mp(const State &state) {
    const std::string p = "native:tlou_mp:";
    Value page = mp_layout(state, p, "The Last of Us", array(), {}, crossplay_section(state, p, "tlou"));
    if (mp_section(state) == "account") {
        Value rows = array();
        rows.items.push_back(label(p + "about", "In the game: MULTIPLAYER. A public match starts with six players or more, as on the console. "
                                                "With update 1.11, Factions also asks for the free map DLC (SETUP, step 4).",
                                   MUTED, CARD, 10));
        Value about = section(p + "box:about", "Factions", std::move(rows));
        about.set("column", Value::text("wide"));
        page.items.push_back(std::move(about));
    }
    return page;
}

bool act_mp(const State &state, const char *page, const std::vector<std::string> &buttons, const std::string &id, const std::string &kind,
            const Value &value, Changes &changes) {
    const std::string p = std::string("native:") + page + ":";
    if (id.compare(0, p.size(), p) != 0) return false;
    const std::string key = id.substr(p.size());
    const std::string prefix = page == std::string("tlou_mp") ? "tlou_" : page == std::string("u3mp") ? "u3mp_" : "u2mp_";
    if (kind == "button" && key.compare(0, 8, "section:") == 0) {   // the tab's own side bar (mp_layout)
        for (auto &s : MP_SECTIONS)
            if (key.compare(8, std::string::npos, s.key) == 0) {
                changes.config.set("mp_section", Value::text(s.key));
                return true;
            }
        return false;
    }
    if (act_pkg(key, kind, value, changes)) return true;   // the console package makers (crossplay_section)
    if (kind == "button" && page != std::string("tlou_mp") && act_mp_wizard(state, page, page == std::string("u3mp") ? u3_steps() : u2_steps(), key, changes))
        return true;
    if (kind == "button" && std::find(buttons.begin(), buttons.end(), key) != buttons.end()) {
        std::string name = prefix + key;
        for (auto &c : name) if (c == ':') c = '_';
        changes.call = Value::object();
        changes.call.set("name", Value::text(name));
        return true;
    }
    if (kind == "choice" && (key == "voice" || key == "voice_volume")) {   // Voice chat (both games)
        const std::string v = text_of(value);
        for (auto &o : key == "voice" ? VOICE_MODES : VOICE_VOLUMES)
            if (o.first == v) {
                changes.config.set(prefix + key, Value::text(v));
                return true;
            }
        return false;
    }
    if (key == "field:voice_key") {
        if (kind == "entry") changes.config.set(prefix + "voice_key", Value::text(value.kind == Value::String ? strip_spaces(value.s) : ""));
        return kind == "entry" || kind == "enter";
    }
    if (kind == "toggle" && key == "keep_ps3") {   // u3mp_keep_ps3 / u2mp_keep_ps3 (core.cpp)
        changes.call = Value::object();
        changes.call.set("name", Value::text(prefix + "keep_ps3"));
        changes.call.set("value", Value::boolean(value.truthy()));
        return true;
    }
    return false;
}

const std::vector<std::string> U3MP_BUTTONS = {"ps3_u3:add", "ps3_u3:clear", "disc:choose", "rpcs3:choose",
                                               "pkg:choose", "pkg:rap", "pkg:install", "dlc:choose", "dlc:rap", "dlc:install",
                                               "data:change", "data:open", "import", "cancel", "log"};
const std::vector<std::string> U2MP_BUTTONS = {"ps3:choose", "ps3:clear", "data:choose", "data:clear",
                                               "pkg:choose", "pkg:rap", "pkg:install", "dlc:choose", "dlc:rap", "dlc:install",
                                               "dir:change", "dir:open",
                                               "import", "cancel", "log"};

// ------------------------------------------------------------------------------------------------ the regrouped tabs

// GRAPHICS: DISPLAY's resolution and picture (with the stable extras), PERFORMANCE's frame rate and the counter; the
// settings fewer players touch are folded away. The experimental ones are on EXPERIMENTAL.
Value page_graphics(const State &state) {
    Value display = page_display(state), perf = page_performance(state), advanced = page_advanced(state);
    Value page = array();
    for (auto &item : perf.items)   // the "★ = recommended" note
        if (str_or(item.get("t"), "") != "section") page.items.push_back(item);
    page.items.push_back(take_section(display, "native:display:resolution"));

    Value picture = take_section(display, "native:display:picture");
    Value extra = take_section(advanced, "native:advanced:extra");
    add_rows(picture, {take_row(extra, "native:advanced:row:anisotropy"), toggle_row(state, "no_dof"),
                       toggle_row(state, "movie_stretch")});
    page.items.push_back(std::move(picture));

    Value rate = take_section(perf, "native:performance:rate");
    Value cpu = take_section(perf, "native:performance:cpu");
    Value vram = take_section(perf, "native:performance:vram");
    Value queued = take_row(rate, "native:performance:row:frames_queued");
    Value note = take_row(vram, "native:performance:fps_note");
    if (Value *items = field_of(rate, "items")) {
        if (note.kind != Value::Null) items->items.push_back(std::move(note));
        items->items.push_back(separator());
        items->items.push_back(folded_group("native:graphics:more_rate", "More frame rate settings",
                                            {std::move(queued), take_row(cpu, "native:performance:row:async_shaders"),
                                             take_row(cpu, "native:performance:row:job_sleep")}));
    }
    page.items.push_back(std::move(rate));
    page.items.push_back(std::move(vram));   // Lower video memory use (the fps note is moved to Frame rate above)

    Value counter = take_section(display, "native:display:counter");
    std::vector<Value> style;
    for (const char *key : {"overlay_items", "overlay_corner", "overlay_layout", "overlay_scale", "overlay_opacity"})
        style.push_back(take_row(counter, std::string("native:display:row:") + key));
    if (Value *items = field_of(counter, "items")) {
        items->items.push_back(separator());
        items->items.push_back(folded_group("native:graphics:counter_style", "Counter style", std::move(style)));
    }
    page.items.push_back(std::move(counter));
    return page;
}

// GAME: language, save profile, exposure, speakers, the in-game menu shortcut, Uncharted 2's torch
Value page_game(const State &state) {
    Value advanced = page_advanced(state);
    Value game = take_section(advanced, "native:advanced:game");
    if (is_tlou(state)) {
        Value own = array();
        for (const char *key : {"save_profile", "language", "menu_shortcut"}) own.items.push_back(take_row(game, std::string("native:advanced:row:") + key));
        for (auto &r : own.items)
            if (str_or(r.get("id"), "") == "native:advanced:row:language")
                r.set("hint", Value::text("The system language the game starts with: menus and subtitles, and speech where your copy has it."));
        Value page = array();
        page.items.push_back(section("native:advanced:game", "Game", with_separators(std::move(own.items))));
        return page;
    }
    add_rows(game, {toggle_row(state, "torch_forward")});
    Value page = array();
    page.items.push_back(std::move(game));
    return page;
}

// EXPERIMENTAL: features still being tested, in one place; one that proves reliable moves to its usual tab
// OVERVIEW: where the launcher opens once the setup is done. Each game's campaign progress (its newest campaign save
// as the save list shows it) with PLAY; then multiplayer: both imports, the community server DNS (does it answer
// from this PC) and, from the online library, the RPCN account (switch account, sign in), friends (add, accept) and
// recent players, which the window appends after these sections. Without the multiplayer setup only the
// campaigns, and a button to set multiplayer up.
std::string saved_on(long long t) {
    if (t <= 0) return "";
    const std::time_t tt = (std::time_t)t;
    char b[32] = {0};
    if (const std::tm *tm = std::localtime(&tt)) std::strftime(b, sizeof b, "%d %b %Y", tm);
    return b;
}
Value page_overview(const State &state) {
    const std::string p = "native:overview:";
    const Value none = Value::object();
    const Value &o = state.overview.is_object() ? state.overview : none;
    auto trimmed = [](std::string s) {   // without spaces, tabs and line breaks at either end
        const char *space = " \t\r\n";
        const size_t a = s.find_first_not_of(space), b = s.find_last_not_of(space);
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    Value page = array();

    // SINGLEPLAYER (left): one line per game: its mark, its name, its newest campaign save in one line, Play
    const Value *names = o.get("games");
    const Value *saves = o.get("saves");
    std::vector<Value> sp;
    for (int n = 1; n <= 3; ++n) {
        const std::string key = "u" + std::to_string(n);
        std::string title = "Uncharted " + std::to_string(n);
        if (names)
            for (auto &g : names->items)
                if (str_or(g.get("key"), "") == key) title += ": " + str_or(g.get("title"), "");
        const Value *list = nullptr;
        if (saves)
            for (auto &s : saves->items)
                if (str_or(s.get("game"), "") == key) list = s.get("saves");
        const bool any = list && !list->items.empty();
        std::string hint = "No campaign save yet.";
        if (any) {
            const Value &newest = list->items[0];
            hint = trimmed(str_or(newest.get("subtitle"), "Campaign save"));
            const std::string detail = trimmed(str_or(newest.get("detail"), ""));
            const std::string on = saved_on(newest.get("time") ? newest.get("time")->i : 0);
            if (!detail.empty()) hint += "  \xc2\xb7  " + detail;
            if (!on.empty()) hint += "  \xc2\xb7  " + on;
        }
        Value line = array();
        line.items.push_back(packed(status_mark(p + "mark:" + key, any ? "ok" : "todo", n), "left"));
        line.items.push_back(packed(button(p + "play:" + key, any ? "Continue" : "Play", any ? "primary" : "secondary"), "left"));
        sp.push_back(row(p + "row:" + key, title, hint, box(p + "game:" + key, "h", std::move(line))));
    }
    if (o.get("tlou") && o.get("tlou")->truthy()) {   // The Last of Us, once its folder is good
        Value line = array();
        line.items.push_back(packed(button(p + "play:tlou", "Play", "secondary"), "left"));
        sp.push_back(row(p + "row:tlou", "The Last of Us Remastered", "Its saves are listed in the game.", box(p + "game:tlou", "h", std::move(line))));
    }
    Value sp_items = array();
    for (auto &v : with_separators(std::move(sp)).items) sp_items.items.push_back(v);
    page.items.push_back(section(p + "singleplayer", "Singleplayer", std::move(sp_items)));

    // MULTIPLAYER (right): both imports as marks on one line, then the RPCN part (account, server, friends)
    const std::string mp_setup = str_or(o.get("mp_setup"), "");
    std::vector<Value> mp, recent;   // recent: the recently played players (their own box on the left)
    if (!is_tlou(state) && mp_setup != "done" && mp_setup != "wanted") {
        mp.push_back(label(p + "mp_off", "Not set up. Set it up to play Uncharted 2 and 3 online with friends.", MUTED, CARD, 10));
        Value b = array();
        b.items.push_back(packed(button(p + "mp_start", "Set up multiplayer", "primary"), "left"));
        mp.push_back(box(p + "mp_buttons", "h", std::move(b)));
    } else {
        auto ready = [&](const char *game) {
            const Value &m = mp_of(state, game);
            const Value *st = m.get("state");
            const std::string status = st ? str_or(st->get("status"), "") : "";
            const bool running = m.get("running") && m.get("running")->truthy();
            const bool ok = std::string(game) == "u3" ? m.get("ready") && m.get("ready")->truthy()
                                                      : status == "imported" || status == "partial";
            return std::string(ok ? "ok" : status == "failed" ? "bad" : running ? "now" : "todo");
        };
        const Value *dns = o.get("dns");   // the DNS of the game picked at the top (online_game), as the pickers' box
        const std::string ds = dns ? str_or(dns->get("state"), "") : "";
        const std::string online_game = str_or(o.get("online_game"), "u3");
        // the imports and the DNS, one under the other (Uncharted 2 first), left of the three pickers
        Value marks = array();
        auto mark = [&](const std::string &key, const std::string &state_, const std::string &text) {
            Value line = array();
            line.items.push_back(packed(status_mark(p + "imp:" + key, state_, 0), "left"));
            Value t = label(p + "imp_text:" + key, text, "#f2efe8", CARD, 10);
            t.set("lineh", Value::integer(24));
            line.items.push_back(packed(std::move(t), "left"));
            marks.items.push_back(box(p + "imp_line:" + key, "h", std::move(line)));
        };
        if (is_tlou(state)) {   // nothing to import, no DNS
            mark("tlou", o.get("tlou") && o.get("tlou")->truthy() ? "ok" : "todo", "Installed");
        } else {
            mark("u2", ready("u2"), "Uncharted 2");
            mark("u3", ready("u3"), "Uncharted 3");
            mark("dns", ds == "ok" ? "ok" : ds == "checking" || ds.empty() ? "now" : "bad", "DNS");
        }
        Value imports = box(p + "imports", "v", std::move(marks));
        // the online library's part: the DNS / server / account pickers, friends, recent players
        if (state.online_page.kind == Value::Array && !state.online_page.items.empty()) {
            for (auto &sec : state.online_page.items) {
                Value pickers;
                std::vector<Value> rest = rpcn_overview(p, sec, online_game == "tlou" ? "tlou_mp" : online_game == "u2" ? "multiplayer" : "u3mp", recent, pickers);
                std::vector<Value> top;
                top.push_back(std::move(imports));
                top.push_back(std::move(pickers));
                mp.push_back(grid(p + "mp_top", std::move(top), {0.8, 1.75}));
                mp.push_back(separator());
                for (auto &v : rest) mp.push_back(std::move(v));
                imports = Value();
            }
        } else {
            mp.push_back(std::move(imports));
            mp.push_back(label(p + "no_online", "Account and friends come with Uncharted 3's multiplayer import.", DIM, CARD, 9));
        }
    }
    // RECENTLY PLAYED (left, under SINGLEPLAYER): so the friends fit on the right without scrolling
    if (!recent.empty()) {
        Value items = array();
        for (auto &v : recent) items.items.push_back(std::move(v));
        page.items.push_back(section(p + "recent", "Recently played", std::move(items)));
    }
    Value mp_items = array();
    for (auto &v : mp) mp_items.items.push_back(std::move(v));
    Value right = section(p + "multiplayer", "Multiplayer", std::move(mp_items));
    right.set("column", Value::text("right"));
    page.items.push_back(std::move(right));
    return page;
}

bool act_overview(const std::string &id, const std::string &kind, Changes &changes) {
    const std::string p = "native:overview:";
    if (kind != "button" || id.compare(0, p.size(), p) != 0) return false;
    const std::string key = id.substr(p.size());
    if (key.compare(0, 5, "view:") == 0) {   // an entry of the list on the left: open it on the right
        changes.config.set("overview_view", Value::text(key.substr(5)));
        return true;
    }
    changes.call = Value::object();
    if (key.compare(0, 5, "play:") == 0) {
        changes.call.set("name", Value::text("play_game"));
        changes.call.set("value", Value::text(key.substr(5)));
    } else if (key.compare(0, 5, "open:") == 0) {   // "Sign in", "+N more" friends: the Multiplayer tab's Account
        changes.config.set("mp_section", Value::text("account"));
        changes.call.set("name", Value::text("show_tab"));
        changes.call.set("value", Value::text(key.substr(5)));
    } else if (key == "mp_start") {
        changes.call.set("name", Value::text("mp_start"));
    } else {
        changes.call = Value();
        return false;
    }
    return true;
}

// CHEATS and EXPERIMENTAL as tiles: each setting row a small panel (its name and its switch or choice on one line,
// its description cut to one sentence under it), two tiles side by side in a box with four or more settings.
Value setting_tile(const Value &r) {
    const std::string id = str_or(r.get("id"), "");
    const Value *c = r.get("control");
    const std::string kind = c ? str_or(c->get("t"), "") : "";
    std::vector<Value> part;
    if (kind == "toggle" || kind == "button" || kind == "chip") {
        Value top = array();
        Value name = label(id + ":tile_title", str_or(r.get("title"), ""), "#f2efe8", CARD, 11);
        name.set("bold", Value::boolean(true));
        top.items.push_back(packed(std::move(name), "left"));
        top.items.push_back(packed(*c, "right"));
        part.push_back(box(id + ":tile_top", "h", std::move(top)));
        std::string hint = str_or(short_hint(r).get("hint"), "");
        if (hint.size() > 72) {   // a card keeps its description to about two short lines (cut at a word)
            size_t cut = hint.rfind(' ', 68);
            hint = hint.substr(0, cut == std::string::npos ? 68 : cut) + "…";
        }
        if (!hint.empty()) part.push_back(label(id + ":tile_hint", hint, MUTED, CARD, 9));
    } else {
        part.push_back(short_hint(r));
    }
    Value card = panel(id + ":tile", std::move(part));
    if (kind == "toggle" && c->get("v") && c->get("v")->truthy()) card.set("lit", Value::boolean(true));
    return card;
}
Value compact_page(Value page) {
    for (auto &sec : page.items) {
        if (str_or(sec.get("t"), "") != "section") continue;
        const Value *its = sec.get("items");
        if (!its) continue;
        // the settings in their order: runs of small tiles side by side (two columns in a box with four or more of
        // them), a tile with a wide control (a choice of several, a list, a text box) across the whole width
        std::vector<Value> head;
        std::vector<std::pair<bool, Value>> tiles;   // (wide, tile)
        size_t small = 0;
        for (auto &i : its->items) {
            const std::string t = str_or(i.get("t"), "");
            if (t == "sep") continue;
            if (t != "row") { tiles.push_back({true, i}); continue; }   // a note or heading keeps its place
            const Value *c = i.get("control");
            const std::string ck = c ? str_or(c->get("t"), "") : "";
            const bool wide = !(ck == "toggle" || ck == "button" || ck == "chip");
            if (!wide) small++;
            tiles.push_back({wide, setting_tile(i)});
        }
        if (tiles.empty()) continue;
        const std::vector<double> cols = small >= 6 ? std::vector<double>{1.0, 1.0, 1.0, 1.0}   // a big box: four across
                                         : small >= 4 ? std::vector<double>{1.0, 1.0} : std::vector<double>{1.0};
        Value items = array();
        for (auto &h : head) items.items.push_back(std::move(h));
        std::vector<Value> run;
        int runs = 0;
        auto flush = [&] {
            if (run.empty()) return;
            items.items.push_back(grid(str_or(sec.get("id"), "") + ":tiles" + std::to_string(runs++), std::move(run), cols));
            run.clear();
        };
        std::vector<Value> after;   // wide tiles after the run of switch cards, notes where they are
        for (auto &t : tiles) {
            const bool note = str_or(t.second.get("t"), "") != "panel";
            if (t.first && note && run.empty()) items.items.push_back(std::move(t.second));
            else if (t.first) after.push_back(std::move(t.second));
            else run.push_back(std::move(t.second));
        }
        flush();
        for (auto &w : after) items.items.push_back(std::move(w));
        sec.set("items", std::move(items));
    }
    return page;
}

// AUDIO: the speaker setup and both games' voice chat (and later audio settings). The rows keep the ids of the pages
// they came from (GAME's speakers, the Multiplayer tabs' voice chat), so a click still goes to that page's code.
Value page_audio(const State &state) {
    // one box of plain setting rows (one-line descriptions): the speakers, then the selected game's voice chat
    // (Uncharted 2, 3 or The Last of Us: each keeps its own settings; Uncharted 1 has no multiplayer, so no voice chat)
    const std::string game = config_str(state, "game", "u1");
    std::vector<Value> rows;
    rows.push_back(row("native:advanced:row:speakers", "Speakers",
                       "Stereo, 5.1 or 7.1; Auto follows the system's speaker setup.",
                       choice("native:advanced:speakers", Value::text(config_str(state, "speakers", "auto")), SPEAKERS, "auto")));
    if (game != "u1") {
        const bool u3 = game == "u3", tlou = game == "tlou";
        rows.push_back(label("native:audio:voice_head", tlou ? "VOICE CHAT · THE LAST OF US" : u3 ? "VOICE CHAT · UNCHARTED 3" : "VOICE CHAT · UNCHARTED 2",
                             MUTED, CARD, 8));
        for (auto &r : voice_rows(state, tlou ? "native:tlou_mp:" : u3 ? "native:u3mp:" : "native:multiplayer:",
                                  tlou ? "tlou_" : u3 ? "u3mp_" : "u2mp_",
                                  "With the other PC players; Ctrl+M mutes your microphone."))
            rows.push_back(short_hint(r));
    }
    Value page = array();
    page.items.push_back(section("native:audio:audio", "Audio", with_separators(std::move(rows))));
    return page;
}

Value page_experimental(const State &state) {
    Value perf = page_performance(state);
    Value cpu = take_section(perf, "native:performance:cpu");
    Value page = array();
    page.items.push_back(label("native:experimental:intro",
                               "Features still being tested. They can cause glitches, slowdowns or crashes, so turn one "
                               "off again if a game misbehaves. Once a feature has proven reliable it moves to its usual "
                               "tab.",
                               MUTED, CARD, 10));
    std::vector<Value> speed;
    speed.push_back(take_row(cpu, "native:performance:row:multithreaded"));
    page.items.push_back(section("native:experimental:performance", "Performance", with_separators(std::move(speed))));
    std::vector<Value> quality;
    quality.push_back(toggle_row(state, "hires_shadows"));
    quality.push_back(toggle_row(state, "full_res_textures"));
    page.items.push_back(section("native:experimental:quality", "Picture quality", with_separators(std::move(quality))));
    std::vector<Value> gameplay;
    gameplay.push_back(toggle_row(state, "no_camera_shake"));
    page.items.push_back(section("native:experimental:gameplay", "Gameplay", with_separators(std::move(gameplay))));
    return page;
}

// ------------------------------------------------------------------------------------------------ trophies

// TROPHIES: the games' trophies with what this player earned (core.cpp trophies_state: [{"list", "game",
// "trophies": [{"id", "name", "text", "grade", "earned", "date", "picture"}]}]). The filters (game, grade, earned or
// not) are kept in the window's ui state while the tab is open; Reset forgets the earned trophies of the game shown, or
// of all of them, after a question (core.cpp reset_trophies).
const std::vector<std::pair<std::string, std::string>> TROPHY_GAMES = {
    {"all", "All"}, {"1", "Uncharted 1"}, {"2", "Uncharted 2"}, {"3", "Uncharted 3"}, {"4", "The Last of Us"}};
const std::vector<std::pair<std::string, std::string>> TROPHY_GRADES = {
    {"all", "All"}, {"platinum", "Platinum"}, {"gold", "Gold"}, {"silver", "Silver"}, {"bronze", "Bronze"}};
const std::vector<std::pair<std::string, std::string>> TROPHY_STATES = {
    {"all", "All"}, {"earned", "Earned"}, {"locked", "Not earned"}};

// a field of a trophy list's entry as text ("1" for a true flag, "" when it is missing)
std::string field(const Value &entry, const char *key) {
    const Value *v = entry.get(key);
    if (!v) return "";
    if (v->kind == Value::Bool) return v->b ? "1" : "";
    return text_of(*v);
}

std::string trophy_filter(const State &state, const char *key) {
    const Value *v = state.ui.get(key);
    return v && v->kind == Value::String && !v->s.empty() ? v->s : "all";
}

// a grade's name and colour: platinum, gold, silver, bronze
std::pair<const char *, const char *> trophy_grade(const std::string &grade) {
    if (grade == "platinum") return {"Platinum", "#b9d3e6"};
    if (grade == "gold") return {"Gold", GOLD};
    if (grade == "silver") return {"Silver", "#c4c8cc"};
    return {"Bronze", "#c98a55"};
}

Value page_trophies(const State &state) {
    const std::string p = "native:trophies:";
    const std::string game = trophy_filter(state, "game"), grade = trophy_filter(state, "grade"),
                      shown = trophy_filter(state, "status");
    Value page = array();
    if (state.trophies.kind != Value::Array) {
        Value items = array();
        items.items.push_back(label(p + "loading", "Reading the trophies...", MUTED, CARD, 10));
        page.items.push_back(section(p + "trophies", "Trophies", std::move(items)));
        return page;
    }
    const bool four = state.trophies.items.size() > 3;   // with The Last of Us, once its folder is set
    // each game's count of earned trophies
    std::vector<Value> totals;
    for (const Value &g : state.trophies.items) {
        const Value *list = g.get("trophies");
        if (!list || list->kind != Value::Array) continue;
        int earned = 0, all = 0;
        for (const Value &t : list->items) {
            ++all;
            earned += field(t, "earned") == "1";
        }
        Value count = label(p + "count:" + field(g, "list"), std::to_string(earned) + " / " + std::to_string(all),
                            earned == all ? GOLD : MUTED, CARD, 10);
        totals.push_back(row(p + "row:game" + field(g, "list"), field(g, "game"),
                             std::to_string(all ? earned * 100 / all : 0) + "% earned", std::move(count)));
    }
    Value summary = with_separators(std::move(totals));
    summary.items.insert(summary.items.begin(),
                         label(p + "intro",
                               std::string("The trophies you earned in ") + (four ? "your" : "the three") +
                                   " games on this PC. The pictures come from your "
                               "game's own trophy files.",
                               MUTED, CARD, 9));
    page.items.push_back(section(p + "trophies", "Trophies", std::move(summary)));
    // the filters and the reset
    std::vector<Value> filters;
    auto games = TROPHY_GAMES;
    if (!four) games.pop_back();
    filters.push_back(row(p + "row:game", "Game", "", choice(p + "game", Value::text(game), games, "")));
    filters.push_back(row(p + "row:grade", "Type", "", choice(p + "grade", Value::text(grade), TROPHY_GRADES, "")));
    filters.push_back(row(p + "row:status", "Status", "", choice(p + "status", Value::text(shown), TROPHY_STATES, "")));
    filters.push_back(row(p + "row:reset", game == "all" ? "Reset all trophies" : "Reset this game's trophies",
                          "Marks the earned trophies as not earned again (asks first). Your saves stay as they are.",
                          button(p + "reset", "Reset", "secondary")));
    Value show = section(p + "filters", "Show", with_separators(std::move(filters)));
    show.set("column", Value::text("right"));
    page.items.push_back(std::move(show));
    // the trophies that pass the filters: picture, name, what earns it, grade and when it was earned
    std::vector<Value> rows;
    for (const Value &g : state.trophies.items) {
        const std::string list = field(g, "list");
        const Value *trophies = g.get("trophies");
        if ((game != "all" && game != list) || !trophies || trophies->kind != Value::Array) continue;
        for (const Value &t : trophies->items) {
            const bool earned = field(t, "earned") == "1";
            const std::string g_name = field(t, "grade");
            if ((grade != "all" && grade != g_name) || (shown == "earned" && !earned) || (shown == "locked" && earned)) continue;
            const auto look = trophy_grade(g_name);
            const std::string date = field(t, "date");
            const std::string id = list + ":" + field(t, "id");
            Value status = label(p + "status:" + id,
                                 std::string(look.first) + "  \xc2\xb7  " + (earned ? (date.empty() ? "Earned" : "Earned " + date) : "Not earned"),
                                 earned ? look.second : DIM, CARD, 9);
            Value r = row(p + "row:" + id, field(t, "name"),
                          field(t, "text"), std::move(status));
            r.set("icon", Value::text(field(t, "picture")));
            r.set("dim", Value::boolean(!earned));
            rows.push_back(std::move(r));
        }
    }
    const size_t count = rows.size();
    Value items = rows.empty() ? array() : with_separators(std::move(rows));
    if (count == 0) items.items.push_back(label(p + "none", "No trophy matches these filters.", MUTED, CARD, 10));
    Value list = section(p + "list", std::to_string(count) + (count == 1 ? " trophy" : " trophies"), std::move(items));
    list.set("column", Value::text("wide"));
    page.items.push_back(std::move(list));
    return page;
}

bool act_trophies(const State &state, const std::string &id, const std::string &kind, const Value &value, Changes &changes) {
    const std::string key = id.rfind("native:trophies:", 0) == 0 ? id.substr(16) : "";
    if (kind == "choice" && (key == "game" || key == "grade" || key == "status")) {
        changes.ui = ui_with(state, {{key.c_str(), Value::text(text_of(value))}});
        return true;
    }
    if (kind == "button" && key == "reset") {
        const std::string game = trophy_filter(state, "game");
        changes.call = Value::object();
        changes.call.set("name", Value::text("trophies_reset"));
        changes.call.set("value", Value::integer(game == "all" ? 0 : std::atoi(game.c_str())));
        return true;
    }
    return false;
}

}  // namespace

extern "C" {

// The page `name` for the launcher's state `state_json`: {"config": launcher.json's object, "ini": the selected game's
// settings file}. Its tree as a JSON array. 0 ok, 2 the page is not a native one, 3 the state is not readable.
UN_API int un_page(const char *name, const char *state_json, char *out, int cap) {
    State state;
    if (!read_state(state_json, state)) return 3;
    const std::string n = name ? name : "";
    if (n == "cheats") {   // the developer switches and the unlocks in one big box, so all of it fits in the window
        Value parts = page_cheats(state), one = array();
        Value merged = Value();
        for (auto &sec : parts.items) {
            if (str_or(sec.get("t"), "") != "section") { one.items.push_back(sec); continue; }
            if (merged.kind == Value::Null) {
                merged = sec;
                merged.set("title", Value::text("Cheats"));
                merged.set("column", Value::text(""));
                Value items = array();
                if (const Value *its = sec.get("items"))
                    for (auto &i : its->items) items.items.push_back(i);
                merged.set("items", std::move(items));
                continue;
            }
            Value *its = const_cast<Value *>(merged.get("items"));
            if (const Value *more = sec.get("items"))
                for (auto &i : more->items) its->items.push_back(i);
        }
        if (merged.kind != Value::Null) one.items.push_back(merged);
        return give(json::dump(compact_page(one), false), out, cap);
    }
    if (n == "performance") return give(json::dump(page_performance(state), false), out, cap);
    if (n == "display") return give(json::dump(page_display(state), false), out, cap);
    if (n == "overview") return give(json::dump(page_overview(state), false), out, cap);
    if (n == "setup") return give(json::dump(page_setup(state), false), out, cap);
    if (n == "advanced") return give(json::dump(page_advanced(state), false), out, cap);
    if (n == "tools") return give(json::dump(page_tools(state), false), out, cap);
    if (n == "launcher") return give(json::dump(page_launcher(state), false), out, cap);
    if (n == "release_notes") return give(json::dump(page_release_notes(state), false), out, cap);
    if (n == "trophies") return give(json::dump(page_trophies(state), false), out, cap);
    if (n == "controls") return give(json::dump(page_controls(state), false), out, cap);
    if (n == "u3mp") return give(json::dump(page_u3mp(state), false), out, cap);
    if (n == "multiplayer") return give(json::dump(page_u2mp(state), false), out, cap);
    if (n == "tlou_mp") return give(json::dump(page_tlou_mp(state), false), out, cap);
    if (n == "graphics") return give(json::dump(page_graphics(state), false), out, cap);
    if (n == "game") return give(json::dump(page_game(state), false), out, cap);
    if (n == "experimental") return give(json::dump(compact_page(page_experimental(state)), false), out, cap);
    if (n == "audio") return give(json::dump(page_audio(state), false), out, cap);
    return 2;
}

// What a click on a native page's control changes: {"config": {...}, "ini": {...}, "game": {...}} (launcher.json keys,
// the selected game's settings file keys, the selected game's launcher settings). kind: toggle / choice / dropdown /
// chip / button / entry, as the Qt window sends them; value_json: the new value.
UN_API int un_page_act(const char *name, const char *id, const char *kind, const char *value_json, const char *state_json,
                       char *out, int cap) {
    State state;
    Value value;
    if (!read_state(state_json, state)) return 3;
    if (!json::parse(value_json && *value_json ? value_json : "null", value)) value = Value::null();
    const std::string n = name ? name : "", i = id ? id : "", k = kind ? kind : "";
    Changes changes;
    if (n == "cheats") act_cheats(state, i, k, value, changes);
    else if (n == "performance") act_performance(i, k, value, changes);
    else if (n == "display") act_display(state, i, k, value, changes);
    else if (n == "overview") act_overview(i, k, changes);
    else if (n == "setup") act_setup(state, i, k, changes);
    else if (n == "advanced") act_advanced(state, i, k, value, changes);
    else if (n == "tools") act_tools(i, k, changes);
    else if (n == "launcher") act_launcher(i, k, value, changes);
    else if (n == "release_notes") act_release_notes(i, k, changes);
    else if (n == "trophies") act_trophies(state, i, k, value, changes);
    else if (n == "controls") act_controls(state, i, k, value, changes);
    else if (n == "u3mp") act_mp(state, "u3mp", U3MP_BUTTONS, i, k, value, changes);
    else if (n == "multiplayer") act_mp(state, "multiplayer", U2MP_BUTTONS, i, k, value, changes);
    else if (n == "tlou_mp") act_mp(state, "tlou_mp", {}, i, k, value, changes);
    else return 2;
    Value result = Value::object();
    result.set("config", std::move(changes.config));
    result.set("ini", std::move(changes.ini));
    result.set("game", std::move(changes.game));
    result.set("ini_all", std::move(changes.ini_all));
    if (changes.call.is_object()) result.set("call", std::move(changes.call));
    if (changes.ui.is_object()) result.set("ui", std::move(changes.ui));
    return give(json::dump(result, false), out, cap);
}

}  // extern "C"
