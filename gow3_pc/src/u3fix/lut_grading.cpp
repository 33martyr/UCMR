// Uncharted 3 1.02, 28 Nov 2026: the PS3 colour grading of the render settings, dropped by the PS4 build.
//
// Every render-settings record has a colour-grading block: lut-enable (+0x740) and, on PS4 after seven PS4-only words, 35
// parameters at +0x760 (shoulder r, g, b; toe strength, toe angle; then hue shift, saturation and luminance for the
// global, red, green, blue, cyan, yellow, magenta, white, black and grey zones). PS3 1.19 turns that block into a
// 32x32x32 RGBA8 colour table every frame, from the current (blended) settings, whenever lut-enable is above one half,
// and the post pass looks every pixel up in it. The PS4 build only picks ready-made tables named by its own words
// (+0x750 count, +0x754 / +0x758 names, +0x75c blend); no level names one, so every map shows the identity table and the
// PS3 grading (15 multiplayer and co-op records, e.g. Facility, Museum, Ruins, Chateau, Warzone) is lost.
//
// The bake below follows our behaviour description of the PS3 table: a shoulder and toe curve per channel, then hue,
// saturation and luminance shifts for the whole picture, for dark, grey and bright colours and for six hue zones. It
// works in double precision and gives the PS3 bytes for the settings of every multiplayer and co-op map. A colour whose
// hue is exactly 0 (r > g = b) and whose hue shifts add up to exactly 0 comes out magenta: PS3 does that too.
// The table layout is the one of the PS4 identity table (index r + 32 g + 1024 b, lattice values 8k + k/4), so it drops
// into the PS4 post pass unchanged.
//
// Only multiplayer and co-op (net games) are graded: the PS4 campaign never had the grading (some campaign records do
// turn lut-enable on), so the campaign keeps the PS4 look. The net-game flag is the one retarget_mode.cpp watches.
//
// The LUT state holds two tables for the post pass: +0x18, read only when lut-enable is above one half AND the record
// names a PS4 table, and +0x30, the neutral table made at start, read in every other case. Our records name no PS4
// table, so the post pass always reads +0x30: that is where the graded table has to stand. (Until 22 Dec 2026 it was
// written to +0x18, which nothing read: the tables were baked, but no map showed them.)
//
// The hook wraps the PS4 LUT update (called with the LUT state and the current render settings each frame). In a net
// game, when lut-enable is above one half and the record names no PS4 table (as PS3: even when all 35 values are zero),
// it asks for a table of those values (a bake thread makes it, only when the values changed), puts each finished table
// into a 3D texture made the way the game makes its neutral table, and puts that texture in the neutral table's place.
// In every other case the game's own neutral table goes back first, before the game's update, which may read it too. Two
// textures take turns, so a new table never overwrites the one the frame in flight samples. A new table shows a frame or
// two after the values change (PS3 bakes in the same frame).
// U3_PS3_GRADING=0 (or the word grading-ps4 in u3-switches.txt) keeps the PS4 behaviour: no hook.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <algorithm>
#include <array>
#include <cfenv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace u3fix {

namespace {

// ---- the table ----

namespace grading {

constexpr int kSteps = 32;              // steps of a colour channel in the table
constexpr double kTiny = 0x1p-24;       // the table's values lie this fraction (or a few of them) below the ideal ones
constexpr double kSameTone = 1e-7;      // tones closer than this count as equal
constexpr double kNoHueShift = 1e-12;   // hue shifts that cancel out may leave a rounding error of this size at most

// Hues are counted in sixths of the colour circle: red 0, yellow 1, green 2, cyan 3, blue 4, magenta 5.
constexpr double kCircle = 6.0;
constexpr double kRed = 0.0, kGreen = 2.0, kBlue = 4.0;

double unit(double v) { return v > 0.0 ? std::min(v, 1.0) : 0.0; }

// A setting as a number the formulas can work with: not a number counts as 0, the rest is kept between two limits that
// no map comes near.
double limited(float value, double low, double high) {
    return std::isnan(value) ? 0.0 : std::clamp(static_cast<double>(value), low, high);
}

// Settings count in whole steps of 1/32767, cut toward zero.
double in_whole_steps(double value) { return std::trunc(value * 32767.0) / 32767.0 * (1.0 - kTiny); }

struct Shift {
    double hue, saturation, value;
};
Shift operator+(const Shift &a, const Shift &b) {
    return {a.hue + b.hue, a.saturation + b.saturation, a.value + b.value};
}
Shift operator*(double weight, const Shift &s) { return {weight * s.hue, weight * s.saturation, weight * s.value}; }

struct Settings {
    std::array<double, 3> shoulder;   // red, green, blue
    double toe_end;                   // the toe reaches up to this tone
    double toe_angle;                 // slope of the toe at black
    std::array<Shift, 6> hues;        // zones around red, yellow, green, cyan, blue, magenta
    Shift picture, white, black;
    double white_from, black_to;      // the values where the white zone starts and the black zone ends
};

Settings read_settings(const float *lut) {
    const auto zone = [lut](int first) {
        const auto shift = [lut](int i) { return in_whole_steps(limited(lut[i], -100.0, 100.0)); };
        return Shift{shift(first), shift(first + 1), shift(first + 2)};
    };
    Settings s;
    for (std::size_t channel = 0; channel < 3; ++channel) s.shoulder[channel] = limited(lut[1 + channel], -0.9, 0.9);
    s.toe_end = std::max(in_whole_steps(limited(lut[4], 0.0, 100.0)), 0.0001);
    s.toe_angle = in_whole_steps(limited(lut[5], 0.0, 1.0));
    s.picture = zone(6);
    s.hues = {zone(9), zone(21), zone(12), zone(18), zone(15), zone(24)};
    s.white = zone(27);
    s.black = zone(30);   // the zone at 33 (grey) has no effect
    s.white_from = in_whole_steps(0.8);
    s.black_to = in_whole_steps(0.2);
    return s;
}

using Tones = std::array<double, kSteps>;

// The brightness curve of one channel. The shoulder is a straight line that bends down (or up) to end at 1, the toe
// darkens what is left below its end.
Tones make_tones(double shoulder, double toe_end, double toe_angle) {
    const double slope = (1.0 + shoulder) / (1.0 - shoulder);
    const double bend = (1.0 - shoulder) / 2.0;
    Tones tones;
    for (int step = 0; step < kSteps; ++step) {
        const double x = (8 * step + step / 4) / 255.0;
        const double bent = std::max(x - bend, 0.0) / (1.0 - bend);
        const double y = slope * x - (slope - 1.0) * bent * bent;
        tones[static_cast<std::size_t>(step)] = y * (toe_angle + (1.0 - toe_angle) * std::min(y / toe_end, 1.0));
    }
    return tones;
}

struct Colour {
    double hue, saturation, value;
    bool pure_red;
};

// The tones are never negative, so a colour that is not grey has a value above 0.
Colour describe(double red, double green, double blue) {
    const double value = std::max(std::max(red, green), blue);
    const double range = value - std::min(std::min(red, green), blue);
    if (range < kSameTone) return {kGreen * (1.0 - 3.0 * kTiny), 0.0, value, false};   // a grey counts as green

    double hue;
    bool pure_red = false;
    if (value == red) {
        pure_red = std::fabs(green - blue) < kSameTone;
        hue = pure_red ? kRed : kRed + (green - blue) / range;
        if (hue < 0.0) hue += kCircle;
    } else if (value == green) {
        hue = kGreen + (blue - red) / range;
    } else {
        hue = kBlue + (red - green) / range;
    }
    return {hue * (1.0 - 3.0 * kTiny), range / value * (1.0 - 2.0 * kTiny), value, pure_red};
}

// The sum of all zones for one colour. The zones of two neighbouring hues overlap in the middle third between them and
// always add up to 1 there, so together they are one blend from the hue below to the hue above.
Shift shift_of(const Settings &s, const Colour &c) {
    const double white = unit(100.0 * (c.value - s.white_from));
    const double black = unit(100.0 * (s.black_to - c.value));
    const auto below = static_cast<std::size_t>(c.hue);   // 0..5
    const double above_share = unit(3.0 * (c.hue - static_cast<double>(below)) - 1.0);
    const Shift hue_zones = (1.0 - above_share) * s.hues[below] + above_share * s.hues[(below + 1) % s.hues.size()];
    return s.picture + (1.0 - white - black) * hue_zones + white * s.white + black * s.black;
}

// How much of a channel a hue holds: all of it up to one sixth of the circle away from the channel's own hue, none from
// two sixths on.
double share(double hue, double own_hue) {
    const double way = std::fabs(hue - own_hue);
    return unit(2.0 - std::min(way, kCircle - way));
}

unsigned char stored(double channel) {
    return static_cast<unsigned char>(std::min(static_cast<int>(channel * 65536.0 / 255.0), 255));
}

void store_graded(const Settings &s, const Colour &c, unsigned char *rgba) {
    const Shift shift = shift_of(s, c);
    const double value = unit(c.value + shift.value);
    const double saturation = unit(c.saturation + shift.saturation);
    const auto channel = [value, saturation](double part) { return stored(value * (1.0 - saturation * (1.0 - part))); };
    if (c.pure_red && std::fabs(shift.hue) < kNoHueShift) {   // pure red without a hue shift comes out as magenta
        rgba[0] = channel(1.0);
        rgba[1] = channel(0.0);
        rgba[2] = channel(1.0);
    } else {
        const double turned = c.hue - kCircle / 2.0 * shift.hue;   // a shift of 1 is half a turn
        const double hue = turned - kCircle * std::floor(turned / kCircle);
        rgba[0] = channel(share(hue, kRed));
        rgba[1] = channel(share(hue, kGreen));
        rgba[2] = channel(share(hue, kBlue));
    }
    rgba[3] = 255;
}

}  // namespace grading

// Fills the 32 x 32 x 32 colour table (red fastest, then green, then blue) from the 36 grading values of a map.
void bake_table(const float *lut, unsigned char *rgba) {
    std::fesetround(FE_TONEAREST);   // the caller puts its own mode back
    const grading::Settings settings = grading::read_settings(lut);
    std::array<grading::Tones, 3> tones;
    for (std::size_t channel = 0; channel < 3; ++channel)
        tones[channel] = grading::make_tones(settings.shoulder[channel], settings.toe_end, settings.toe_angle);

    for (const double blue : tones[2]) {
        for (const double green : tones[1]) {
            for (const double red : tones[0]) {
                grading::store_graded(settings, grading::describe(red, green, blue), rgba);
                rgba += 4;
            }
        }
    }
}

// ---- the hook ----

constexpr unsigned kTableBytes = 32 * 32 * 32 * 4;

// UpdateLut_Texture's start: its frame, clearing the blend pair, and the test of lut-enable and the PS4 table count
constexpr unsigned char kUpdate[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x58, 0x02, 0x00, 0x00,
    0x48, 0x8d, 0x0d, 0x1d, 0xc8, 0x88, 0x00, 0x48, 0x8b, 0x01, 0x48, 0x89, 0x45, 0xd0, 0x48, 0xc7, 0x47, 0x08, 0x00, 0x00,
    0x00, 0x00, 0x48, 0xc7, 0x07, 0x00, 0x00, 0x00, 0x00, 0xc7, 0x47, 0x10, 0x00, 0x00, 0x80, 0xbf, 0x48, 0x85, 0xf6, 0x0f,
    0x84, 0xeb, 0x06, 0x00, 0x00, 0xc5, 0xfa, 0x10, 0x05, 0x4f, 0x08, 0x5f, 0x00, 0xc5, 0xf8, 0x2e, 0x86, 0x40, 0x07, 0x00,
    0x00, 0x0f, 0x83, 0xd5, 0x06, 0x00, 0x00, 0x83, 0xbe, 0x50, 0x07, 0x00, 0x00, 0x00};
constexpr unsigned kMoved = 10;   // push rbp; mov rbp, rsp; push r15; push r14; push r13 (no rip-relative operand)
// where the default table is made: memory kind 0xe, the shape and the texels, the texture call, the view call, both
// stored as the default (+0x30) and the sampled table (+0x18)
constexpr unsigned char kDefault[] = {0xc7, 0x45, 0xb8, 0x0e, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x7d, 0xb8, 0x4c, 0x8d, 0x7d,
                                      0xa0, 0x48, 0x8d, 0x55, 0x90, 0x4c, 0x89, 0xfe, 0xe8, 0xab, 0xec, 0x01, 0x00, 0x48,
                                      0x89, 0xc6, 0xe8, 0xc3, 0x96, 0x01, 0x00, 0x48, 0x8b, 0x9d, 0x60, 0xff, 0xff, 0xff,
                                      0x48, 0x89, 0x43, 0x30, 0x48, 0x89, 0x43, 0x18};
constexpr unsigned kMakeTextureCall = 22, kMakeViewCall = 30;
// inside the texture call, its per-level copy of the texels: the level's place and size, the tiling of the level, and
// the copy into the texture's memory in the GPU's layout
constexpr unsigned char kLevel[] = {0x45, 0x31, 0xc0, 0x48, 0x8d, 0x7d, 0xb8, 0x48, 0x8d, 0x75, 0xb0, 0x4c, 0x89, 0xe2,
                                    0x44, 0x89, 0xe9, 0xe8, 0x9a, 0xd7, 0x18, 0xff, 0x31, 0xc9, 0x4c, 0x89, 0xff, 0x4c,
                                    0x89, 0xe6, 0x44, 0x89, 0xea, 0xe8, 0xfa, 0xc9, 0x18, 0xff};
constexpr unsigned kSpanCall = 17, kTilingCall = 33;
constexpr unsigned char kCopy[] = {0x4c, 0x01, 0xf7, 0x44, 0x89, 0xe8, 0x48, 0xc1, 0xe0, 0x04, 0x48, 0x8b, 0x8d, 0x78,
                                   0xff, 0xff, 0xff, 0x48, 0x8b, 0x34, 0x01, 0x4c, 0x89, 0xfa, 0xe8, 0xd4, 0xde, 0x18, 0xff};
constexpr unsigned kCopyCall = 24;

using UpdateFn = void(__attribute__((sysv_abi)) *)(unsigned char *state, const unsigned char *settings);
// (memory kind, shape, per-level texels) -> texture
using MakeTextureFn = unsigned char *(__attribute__((sysv_abi)) *)(const uint32_t *kind, const void *shape, const void *levels);
// (unused, texture) -> the view the LUT state holds
using MakeViewFn = unsigned char *(__attribute__((sysv_abi)) *)(void *unused, unsigned char *texture);
// (offset out, size out, texture, level, slice): where a level lies in the texture's memory
using SpanFn = uint32_t(__attribute__((sysv_abi)) *)(uint64_t *offset, uint64_t *size, const unsigned char *texture,
                                                     uint32_t level, uint32_t slice);
// (tiling description out, texture, level, slice)
using TilingFn = uint32_t(__attribute__((sysv_abi)) *)(void *tiling, const unsigned char *texture, uint32_t level, uint32_t slice);
// (destination, linear texels, tiling description): the copy in the GPU's layout
using CopyFn = uint32_t(__attribute__((sysv_abi)) *)(void *dst, const void *src, const void *tiling);

UpdateFn g_update = nullptr;
MakeTextureFn g_make_texture = nullptr;
MakeViewFn g_make_view = nullptr;
SpanFn g_span = nullptr;
TilingFn g_tiling = nullptr;
CopyFn g_copy = nullptr;
// the game's net-game flag (non-zero in multiplayer and co-op, 0 in the campaign; image 0x17d5c61, see retarget_mode.cpp)
constexpr uint64_t kNetGame = 0x17d5c61;
const unsigned char *g_net_game = nullptr;

// What the LUT update and the bake thread share (made once and never freed: the thread lives as long as the process).
// A bake takes 5..10 ms and region blends change the settings every frame, so it runs on a thread of its own; the LUT
// update asks for the latest values and puts each finished table into a texture (well under a millisecond).
struct Shared {
    std::mutex lock;
    std::condition_variable wake;
    bool thread_started = false;
    float asked[36] = {};          // the latest values asked for
    bool asked_valid = false;
    bool asked_new = false;        // not yet taken by the bake thread
    std::vector<unsigned char> done = std::vector<unsigned char>(kTableBytes);   // the latest finished table
    bool done_new = false;         // not yet put into a texture
    float done_values[36] = {};
    double done_ms = 0;
    // the two textures (and the views the LUT state holds) that take turns; game thread only
    unsigned char *texture[2] = {};
    unsigned char *view[2] = {};
    int current = -1;              // the view with the newest table, -1 before the first
    unsigned char *neutral = nullptr;   // the game's own neutral table while one of ours stands in its place
    bool broken = false;
    unsigned reports = 0;
};
Shared &shared() {
    static Shared *s = new Shared;
    return *s;
}

void bake_thread() {
    Shared &s = shared();
    std::vector<unsigned char> table(kTableBytes);
    std::unique_lock<std::mutex> hold(s.lock);
    for (;;) {
        s.wake.wait(hold, [&s] { return s.asked_new; });
        float lut[36];
        std::memcpy(lut, s.asked, sizeof lut);
        s.asked_new = false;
        hold.unlock();
        const auto start = std::chrono::steady_clock::now();
        bake_ps3_grading_lut(lut, table.data());
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        hold.lock();
        s.done.swap(table);   // an older table not yet used is dropped: only the latest counts
        std::memcpy(s.done_values, lut, sizeof lut);
        s.done_ms = ms;
        s.done_new = true;
    }
}

uint64_t rel_target(const unsigned char *image, uint64_t call) {
    int32_t rel;
    std::memcpy(&rel, image + call + 1, 4);
    return call + 5 + static_cast<int64_t>(rel);
}

// a 32x32x32 RGBA8 3D texture made as the game makes its default table, filled with the given table; its view
unsigned char *make_texture(const unsigned char *table) {
    // shape: width, height, depth 32, one level; then the format words of the default table
    const uint64_t shape[2] = {0x0001002000200020ull, 0x000000080001001cull};
    struct Level {
        const void *texels;
        uint32_t row, slice;
    } level = {table, 32 * 4, 32 * 32 * 4};
    const uint32_t kind = 0xe;   // the memory kind the default table uses
    unsigned char *texture = g_make_texture(&kind, shape, &level);
    return texture ? g_make_view(nullptr, texture) : nullptr;
}

// copies a table into an existing texture's memory, in the GPU's layout, as the texture call does when it makes one
bool refill(unsigned char *texture, const unsigned char *table) {
    uint64_t offset = 0, bytes = 0;
    g_span(&offset, &bytes, texture, 0, 0);
    if (bytes < kTableBytes || bytes > (16u << 20)) return false;
    alignas(32) unsigned char tiling[256] = {};
    g_tiling(tiling, texture, 0, 0);
    uint32_t word0, word1;
    std::memcpy(&word0, texture, 4);
    std::memcpy(&word1, texture + 4, 4);
    const uint64_t base = (static_cast<uint64_t>(word1 & 0x3f) << 32 | word0) << 8;   // the texture's base address
    if (!base) return false;
    g_copy(reinterpret_cast<unsigned char *>(base + offset), table, tiling);
    return true;
}

// puts the finished table into a texture: the first one makes both textures, later ones fill the texture the frame in
// flight does not sample
bool use_done_table(Shared &s) {
    if (s.current < 0) {
        for (int i = 0; i < 2; i++) {
            s.view[i] = make_texture(s.done.data());
            if (!s.view[i]) return false;
            std::memcpy(&s.texture[i], s.view[i] + 8, 8);   // the view holds its texture after one word
            if (!s.texture[i]) return false;
        }
        s.current = 0;
        return true;
    }
    const int next = 1 - s.current;
    if (!refill(s.texture[next], s.done.data())) return false;
    s.current = next;
    return true;
}

// the table the post pass reads for our records (+0x30); one 8-byte access each way, as the post pass may read it any time
unsigned char *shown_table(unsigned char *state) {
    return __atomic_load_n(reinterpret_cast<unsigned char **>(state + 0x30), __ATOMIC_ACQUIRE);
}
void show_table(unsigned char *state, unsigned char *view) {
    __atomic_store_n(reinterpret_cast<unsigned char **>(state + 0x30), view, __ATOMIC_RELEASE);
}

bool is_ours(const Shared &s, const unsigned char *view) { return view && (view == s.view[0] || view == s.view[1]); }

// the game's own neutral table goes back into its place, when one of ours stands there (with the lock held)
void put_neutral_back(Shared &s, unsigned char *state) {
    if (is_ours(s, shown_table(state))) show_table(state, s.neutral);
}

void show_graded(unsigned char *state, const unsigned char *settings, const float lut[36]) {
    Shared &s = shared();
    std::lock_guard<std::mutex> hold(s.lock);
    if (s.broken) return;
    if (!s.asked_valid || std::memcmp(lut, s.asked, sizeof s.asked) != 0) {
        std::memcpy(s.asked, lut, sizeof s.asked);
        s.asked_valid = s.asked_new = true;
        if (!s.thread_started) {
            try {
                std::thread(bake_thread).detach();
            } catch (const std::system_error &) {
                s.broken = true;
                std::printf("Uncharted 3: PS3 colour grading: no bake thread; PS4 default table kept\n");
                std::fflush(stdout);
                return;
            }
            s.thread_started = true;
        }
        s.wake.notify_one();
    }
    if (s.done_new) {
        s.done_new = false;
        if (!use_done_table(s)) {
            s.broken = true;
            std::printf("Uncharted 3: PS3 colour grading: could not make or fill its texture; PS4 default table kept\n");
            std::fflush(stdout);
            put_neutral_back(s, state);
            return;
        }
        if (s.reports < 40) {
            s.reports++;
            const float *v = s.done_values;
            std::printf("Uncharted 3: PS3 colour grading table baked (%.1f ms) for render settings %p: shoulder %.3f %.3f %.3f, "
                        "toe %.3f/%.3f, global hue/sat/lum %.3f %.3f %.3f\n",
                        s.done_ms, static_cast<const void *>(settings), v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
            std::fflush(stdout);
        }
    }
    if (s.current < 0) return;   // until the first table is done the game's neutral table stays
    unsigned char *const shown = shown_table(state);
    if (!is_ours(s, shown)) s.neutral = shown;
    show_table(state, s.view[s.current]);
}

// the game's update; before it the neutral table goes back when these settings are not graded, after it ours
__attribute__((sysv_abi)) void update_lut(unsigned char *state, const unsigned char *settings) {
    float lut[36];
    const bool graded = state && settings && *g_net_game != 0 && ps3_grading_inputs(settings, lut);
    if (state && !graded) {
        Shared &s = shared();
        std::lock_guard<std::mutex> hold(s.lock);
        put_neutral_back(s, state);
    }
    g_update(state, settings);
    if (graded) show_graded(state, settings, lut);
}

}  // namespace

bool ps3_grading_inputs(const unsigned char *settings, float lut[36]) {
    float enable;
    uint32_t ps4_tables;
    std::memcpy(&enable, settings + 0x740, 4);
    std::memcpy(&ps4_tables, settings + 0x750, 4);
    if (!(enable > 0.5f) || ps4_tables != 0) return false;
    lut[0] = enable;
    std::memcpy(lut + 1, settings + 0x760, 35 * 4);
    return true;   // all zero too: PS3 bakes those as well
}

void bake_ps3_grading_lut(const float lut[36], unsigned char *rgba) {
    std::fenv_t saved;
    std::fegetenv(&saved);
    bake_table(lut, rgba);
    std::fesetenv(&saved);
}

bool install_ps3_lut_grading(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("U3_PS3_GRADING");
    if ((env && env[0] == '0') || user_switch("grading-ps4")) {
        std::printf("Uncharted 3: PS3 colour grading off (U3_PS3_GRADING=0 or grading-ps4): PS4 identity table\n");
        std::fflush(stdout);
        return false;
    }
    const uint64_t update = find_unique(image, size, kUpdate, sizeof kUpdate);
    const uint64_t made = find_unique(image, size, kDefault, sizeof kDefault);
    const uint64_t level = find_unique(image, size, kLevel, sizeof kLevel);
    const uint64_t copy = find_unique(image, size, kCopy, sizeof kCopy);
    if (size <= kNetGame || update == kNotFound || made == kNotFound || level == kNotFound || copy == kNotFound) {
        std::printf("Uncharted 3: PS3 colour grading: LUT update not found, not applied\n");
        std::fflush(stdout);
        return false;
    }
    g_net_game = image + kNetGame;
    g_make_texture = reinterpret_cast<MakeTextureFn>(image + rel_target(image, made + kMakeTextureCall));
    g_make_view = reinterpret_cast<MakeViewFn>(image + rel_target(image, made + kMakeViewCall));
    g_span = reinterpret_cast<SpanFn>(image + rel_target(image, level + kSpanCall));
    g_tiling = reinterpret_cast<TilingFn>(image + rel_target(image, level + kTilingCall));
    g_copy = reinterpret_cast<CopyFn>(image + rel_target(image, copy + kCopyCall));
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    // stub + 0: mov rax, update_lut; jmp rax. stub + 16: the function's first instructions, then jmp [rip] back to the
    // rest of it (the way the game's own update is called from update_lut).
    const uint64_t handler = reinterpret_cast<uint64_t>(&update_lut);
    stub[0] = 0x48; stub[1] = 0xb8;
    std::memcpy(stub + 2, &handler, 8);
    stub[10] = 0xff; stub[11] = 0xe0;
    unsigned char *original = stub + 16;
    std::memcpy(original, image + update, kMoved);
    original[kMoved] = 0xff; original[kMoved + 1] = 0x25;
    std::memset(original + kMoved + 2, 0, 4);
    const uint64_t back = reinterpret_cast<uint64_t>(image + update + kMoved);
    std::memcpy(original + kMoved + 6, &back, 8);
    g_update = reinterpret_cast<UpdateFn>(original);
    if (!finish_stub(stub) || !jump_to(image, update, kMoved, stub)) return false;
    std::printf("Uncharted 3: PS3 colour grading of the render settings in net games at the LUT update %#llx "
                "(U3_PS3_GRADING=0 turns it off)\n",
                static_cast<unsigned long long>(update));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
