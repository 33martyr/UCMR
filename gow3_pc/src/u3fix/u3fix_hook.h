// u3fix_hook.h: what the u3fix fixes share: finding code by its bytes, stub pages within jump range of the image, jumps.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <initializer_list>

namespace u3fix {

constexpr uint64_t kNotFound = ~uint64_t{0};

// offset of the only place the bytes occur in the image; kNotFound when none or more than one
uint64_t find_unique(const unsigned char *image, uint64_t size, const unsigned char *bytes, uint64_t length);
// a read-write page within rel32 range of the image (nullptr when none is free)
unsigned char *stub_page_near(const unsigned char *image, uint64_t size);
// makes the stub page read-execute
bool finish_stub(unsigned char *stub);
// writes jmp rel32 to stub at image+at, the rest of the replaced length as nops (the image is still writable then)
bool jump_to(unsigned char *image, uint64_t at, unsigned length, const unsigned char *stub);
// a short copy of a guest string for the log: at most max characters, never past the end of its memory page; "(?)"
// when the pointer is null or its memory cannot be read. text must hold max + 1 bytes.
void guest_text(const char *p, char *text, size_t max);
// a stub that keeps every volatile register (rax, rcx, rdx, rsi, rdi, r8..r11, xmm0..xmm15), calls handler with the
// registers moved as `arguments` says (rsp then points at the saved xmm0..xmm15, 16 bytes each, which the handler may
// change: they are loaded back after the call), then runs `tail` (the replaced instruction, or its equal) and jumps
// back to image + back. With keep_flags the flags are kept as well (for a replaced instruction that leaves them alone,
// followed by code that tests them). nullptr when no stub page is free.
unsigned char *call_stub(unsigned char *image, uint64_t size, std::initializer_list<unsigned char> arguments,
                         uint64_t handler, const unsigned char *tail, unsigned tail_length, uint64_t back,
                         bool keep_flags = false);
// true (with one log line) when the environment variable `name` is "0": the fix it names stays off
bool switched_off(const char *name);
// one log line: the fix found part of its bytes but not all of them as expected, so it changed nothing
void bytes_differ(const char *fix);
// a repeated event (a skip a fix makes): add() counts one and sets *line_due when a count line is due, at most once a
// minute while it keeps happening (never for the first one, which the caller reports itself); returns the total
struct EventCount {
    std::atomic<uint64_t> total{0};
    std::atomic<int64_t> next_line{0};   // steady clock, ms
    uint64_t add(bool *line_due);
};

// throws ignore the motion-sensor throw option, as the runtime has no motion data (throw_tilt.cpp)
bool install_throw_tilt(unsigned char *image, uint64_t size);
// weapon recoil follows and returns at the same speed at any frame rate (recoil_rate.cpp)
bool install_recoil_rate(unsigned char *image, uint64_t size);
// the reference rates: net games as PS3 multiplayer, the campaign as the PS4 version
constexpr float kRecoilRateNetGame = 30.0f;
constexpr float kRecoilRateCampaign = 60.0f;
// the follow fraction for a frame of dt seconds at reference rate `rate`: the game's per-frame fraction k (clamped as
// the game clamps it: above 1 or NaN gives 1, below 0 gives 0) turned into 1 - (1 - c)^(rate * dt); c itself when dt
// is not finite or not above 0
float recoil_follow_fraction(float k, float dt, float rate);
// the hold after a shot frame of dt seconds: max(0, 1/rate - dt)
float recoil_hold_after_shot(float dt, float rate);
// a frame without a shot: the time the return steps use, max(0, dt - hold); hold becomes max(0, hold - dt). With a dt
// that is not finite or not above 0: dt, hold unchanged.
float recoil_return_time(float &hold, float dt);
// a tied team round reads team -1 with the sign kept instead of crashing (tie_team.cpp)
bool install_tie_team(unsigned char *image, uint64_t size);
// aim assist: the aim-assist update's poll of the reticle occlusion query asks again each time instead of keeping the
// session's first answer (the whole game), and in net games aim assist is off while that local player aims with the
// mouse and keyboard (aim_assist.cpp)
bool install_aim_assist(unsigned char *image, uint64_t size);
// aim assist screen (Uncharted 2 and 3): the aim-assist weight measures its cone in PS3 screen pixels (720 lines) in net
// games, or always (Uncharted 2 multiplayer, where it also has no aim assist with the mouse and keyboard); game names
// the game in the log (aim_screen.cpp)
bool install_aim_screen(unsigned char *image, uint64_t size, const char *game, bool always);
// Uncharted 2 and 3: the aim sensitivity slider has the game's own range, as on PS3 (aim_sensitivity.cpp)
bool install_aim_sensitivity(unsigned char *image, uint64_t size);
// the level sync takes the server level registry's changes into the running game's level table (level_defs.cpp)
bool install_level_defs(unsigned char *image, uint64_t size);
// the bytes install_level_defs checks, each address with its bytes, then the four numbers it reads with their 1.02
// values (capacity at 0x10e9d41 and 0x10ea0b4, array sizes at 0x10eb00c and 0x10eb090) (for the stand-in image test)
void level_defs_sites(void (*each)(uint64_t at, const unsigned char *bytes, size_t length));
// a script module's reservation follows the size of its file (module_size.cpp)
bool install_module_size(unsigned char *image, uint64_t size);
void module_size_sites(void (*each)(uint64_t at, const unsigned char *bytes, size_t length));
// the hook itself: queued module (+0x18 own path, +0x28 size, +0x2d root flag), request (+0x10 name, +0x20 size), module
// object (+0x420 cached file size)
extern "C" __attribute__((sysv_abi)) void u3fix_module_size(unsigned char *queued, unsigned char *request, unsigned char *module);
// the reticle query object: the kept sample count (below 0: none kept, the reader asks the GPU) and its frame
constexpr unsigned kReticleCount = 0x28, kReticleFrame = 0x30;
// polls in a row without a finished query that keep the last answer
constexpr unsigned kKeepPolls = 30;
using AimReticleReader = uint64_t(__attribute__((sysv_abi)) *)(unsigned char *query, uint64_t *frame);
struct AimReticleKeep {
    int64_t count = 0;
    int64_t frame = 0;
    unsigned empty = 0;   // polls in a row that put the last answer back
    bool have = false;
};
// one poll: the kept answer is marked stale before read(query, frame), and a poll that finds no finished query (count 0,
// frame 0) puts keep's answer back for up to kKeepPolls polls
uint64_t aim_reticle_poll(unsigned char *query, uint64_t *frame, AimReticleReader read, AimReticleKeep &keep);
// five net events written with aligned vector stores are allocated 16-byte aligned (netevent_align.cpp)
bool install_netevent_align(unsigned char *image, uint64_t size);
// the collision probe skips an object without a probe part (probe_guard.cpp)
bool install_probe_guard(unsigned char *image, uint64_t size);
uint64_t probe_skips();   // objects skipped so far
// the net spider manager fills its flocking job data pairs like the base class (spider_pairs.cpp)
bool install_spider_pairs(unsigned char *image, uint64_t size);
// the pairs {group i, settings} at +0x340 + 0x10 i for the groups created (at most 2) of the manager at self
void fill_spider_pairs(unsigned char *self, int32_t groups);
// weapon IK is skipped for a frame whose final locator is not finite (weapon_ik_guard.cpp)
bool install_weapon_ik_guard(unsigned char *image, uint64_t size);
uint64_t weapon_ik_skips();   // frames skipped so far
// the teammate spawn prompt is formatted without overrunning its 64-byte stack buffer (spawn_text.cpp)
bool install_spawn_text(unsigned char *image, uint64_t size);
// the length of the longest prefix of text (length bytes) that is at most max bytes and does not end inside a UTF-8
// character
size_t utf8_prefix(const char *text, size_t length, size_t max);
// PhaseSnapshot sends of moving objects at most once per 10-tick slot of the 300 Hz clock (phase_rate.cpp)
bool install_phase_rate(unsigned char *image, uint64_t size);

// the general malloc pool (0x15, Wrapped Malloc) raised to 3 MiB; its use printed every 30 s (net_pool.cpp)
bool raise_net_process_pool(unsigned char *image, uint64_t size);
// a null result at the four network allocation sites skips that message instead of crashing (net_alloc_guard.cpp)
constexpr unsigned kNetAllocSites = 4;   // state message, mask node, queue node, retarget node
bool install_net_alloc_guard(unsigned char *image, uint64_t size);
uint64_t net_alloc_skips(unsigned site);
// the package manager's loaded/unloaded messages printed into the runtime log (package_log.cpp)
bool install_package_log(unsigned char *image, uint64_t size);
// a job counter wait that lasts over 5 s is reported with its counter and callers (counter_wait_log.cpp)
bool install_counter_wait_log(unsigned char *image, uint64_t size);
// a parked job's wait that can never end is ended when its work is done (stuck_counter.cpp)
bool install_stuck_counter(unsigned char *image, uint64_t size);
// an async job counter on the start-of-frame list is given back once, by the list (async_counter_once.cpp)
bool install_async_counter_once(unsigned char *image, uint64_t size);
// the physics casts' cleanup does not run in the middle of a cast kick (cast_list_guard.cpp)
bool install_cast_list_guard(unsigned char *image, uint64_t size);
// asks for the counter to be settled when the wait can never end; true when asked
bool consider_stuck_wait(const unsigned char *counter, int64_t target, int mode, int64_t value, int64_t waited_ms,
                         const char *chain);
// sets the counter from seen to 0 and releases its waiting jobs; on a game thread that holds no job system lock
bool settle_counter_now(unsigned char *counter, int64_t seen, const char *chain);
// settles the counters asked for: called on a game thread that holds no job system lock
void settle_stuck_counters();
// a job the job system drops because its priority queue is full is reported (job_queue_full_log.cpp)
bool install_job_queue_full_log(unsigned char *image, uint64_t size);
// the sound driver runs its mixing job's work itself instead of waiting for a job (audio_mix_direct.cpp)
bool install_audio_mix_direct(unsigned char *image, uint64_t size);
// a graphics context takes a free command buffer when its thread's is still in use (cmdbuf_borrow.cpp)
bool install_cmdbuf_borrow(unsigned char *image, uint64_t size);
// the game's script and animation error messages printed into the runtime log (script_errors_log.cpp)
bool install_script_errors_log(unsigned char *image, uint64_t size);
// each skeleton-to-skeleton animation mapping the game looks up is printed once, found or missing (retarget_log.cpp)
bool install_retarget_log(unsigned char *image, uint64_t size);
// skeleton retargets switch to their multiplayer settings while a net game runs, as on PS3 (retarget_mode.cpp)
bool install_retarget_mode(unsigned char *image, uint64_t size);
// what the retarget_mode watcher knows between two looks (one look every 20 ms)
struct RetargetModeState {
    static constexpr uint32_t kMaxEntries = 48;   // the game's retarget table has room for 48 entries
    bool multiplayer = false;                     // the multiplayer settings are in place
    bool too_many_told = false;
    uint32_t count = 0;                           // entries switched
    uint32_t put_back = 0;                        // multiplayer values put back in a net game
    unsigned char *entry[kMaxEntries] = {};       // the list entry each table entry pointed to at the switch
    uint32_t saved[kMaxEntries] = {};             // its value before the switch
    uint32_t applied[kMaxEntries] = {};           // the value it has to have now
};
enum : int { kRetargetSwitched = 1, kRetargetListAgain = 2, kRetargetPutBack = 4, kRetargetTooMany = 8 };
// one look of the watcher at the image (the table, its count and the net-game byte at their 1.02 offsets)
int retarget_mode_look(unsigned char *image, RetargetModeState &s);
// every job counter's recent history and the jobs counted on it; reports the moment a count goes wrong (job_trace.cpp)
bool install_job_trace(unsigned char *image, uint64_t size);
void counter_story(const void *counter, char *out, size_t size);
// jobs submitted on the counter that have not finished (-1: not a pool counter or no trace)
int64_t pending_jobs(const void *counter);
// the counter's counted jobs are not coming: counter_keep.cpp gives it back after its wait cap
void forget_pending_jobs(const void *counter);
// a job counter given back while jobs counted on it have not finished stays out of the pool until they have, at most
// 2 s (counter_keep.cpp)
bool install_counter_keep(unsigned char *image, uint64_t size);
// what went wrong in the counter's current life (CounterTrouble bits); life: how many times it was made
enum CounterTrouble : uint32_t {
    kCounterReused = 1,      // made while jobs counted on its last life were unfinished
    kCounterBelowZero = 2,   // a job took it from 0 to -1
    kCounterFreedBusy = 4,   // given back while jobs counted on it were unfinished
    kCounterSettled = 8,     // the runtime settled it
};
uint32_t counter_trouble(const void *counter, uint32_t *life);
// a job wait is recorded on the counter's current life (returned; 0: not traced): the give-back that ends that life is
// kept for counter_life_given_back (counter_wait_log.cpp)
uint32_t watch_counter_life(const void *counter);
struct CounterGiveBack {
    uint64_t who;          // the guest code that gave it back
    int64_t value;         // the counter's value then
    uint64_t unfinished;   // jobs counted on it that had not finished
    uint32_t ms_ago;
};
bool counter_life_given_back(const void *counter, uint32_t life, CounterGiveBack *out);
void note_settled(const void *counter, int64_t from);
// the job manager (nullptr before the trace is installed) and its counter update (counter, new value): takes the job
// lock and releases the jobs waiting for that value
const unsigned char *job_manager();
using CounterUpdate = void(__attribute__((sysv_abi)) *)(unsigned char *, int64_t);
CounterUpdate counter_update_function();
// the jobs waiting in each of the 8 priority queues, as text (job_queue_full_log.cpp)
void job_queue_counts(char *out, size_t size);
// an NPC copy on a co-op guest starts its base animation at a finite phase (npc_phase.cpp)
bool install_npc_phase_guard(unsigned char *image, uint64_t size);
// a character's part list may hold an empty entry; showing or hiding its parts skips it (part_flag_guard.cpp)
bool install_part_flag_guard(unsigned char *image, uint64_t size);
bool install_improved_tonemap_curve(unsigned char *image, uint64_t size);
// the auto exposure averages at least one frame: luminance filter size 0 as PS3 (exposure_filter.cpp)
bool exposure_filter_at_least_one(unsigned char *image, uint64_t size);
// names and point popups above players use the HUD's 1280x720 canvas, as on PS3 (hudnet_text_canvas.cpp, issue 64)
bool install_hudnet_text_canvas(unsigned char *image, uint64_t size);
// the multiplayer HUD's centred messages keep their colour while they fade (co-op "Checkpoint" light grey, not cyan),
// as on PS3 (hudnet_fade_colour.cpp)
bool install_hudnet_fade_colour(unsigned char *image, uint64_t size);
// the sound system's error messages ("Unable to locate sound reference ...") go to the log (sound_errors_log.cpp)
bool install_sound_errors_log(unsigned char *image, uint64_t size);
// diagnostic: each script animate call (object, animation, script function) printed into the log (animate_log.cpp)
bool install_animate_log(unsigned char *image, uint64_t size);
// diagnostic: script spawn-particles-at-joint calls and their result in the log (particle_spawn_log.cpp)
bool install_particle_spawn_log(unsigned char *image, uint64_t size);
// in splitscreen the second local player's pad feeds the game's pad port 1 (split_pad.cpp, issue 31)
bool install_split_pad(unsigned char *image, uint64_t size);
// diagnostic: each step of a weapon pickup in a net game printed into the log (pickup_log.cpp)
bool install_pickup_log(unsigned char *image, uint64_t size);
// a party member takes the host's match settings net game by name, not by the host's index (match_settings_netgame.cpp)
bool install_match_settings_netgame(unsigned char *image, uint64_t size);
// the Discord card reads the player's place (campaign, lobby, matchmaking, custom game, match) from the game (discord_place.cpp)
void install_discord_place(const unsigned char *image);
// one frame of the game's pad update (image 0x10ddd90, given as update): twice, second player first, while the game
// has a second local player, else once
using SplitPadUpdate = uint32_t(__attribute__((sysv_abi)) *)(unsigned char *ports);
uint32_t split_pad_frame(unsigned char *image, unsigned char *ports, SplitPadUpdate update);
// in splitscreen each local player gets a view: the two screens' cameras on alternate frames (split_view.cpp, issue 31)
bool install_split_view(unsigned char *image, uint64_t size);
// the screen (0 or 1) of the next splitscreen frame, -1 when the frame is one full view (no splitscreen layout, no
// second local player, or a screen without a camera manager); *next: the screen after that, kept by the caller
int split_view_screen(const unsigned char *image, int *next);
// a splitscreen view is wider than the display's shape (PS3's 840 x 360 of 1280 x 720): the aspect the game's cameras
// use (image 0x18c6b60) is the display's times 21/16 while a screen's frame is built (screen 0 or 1) and the
// display's again in a full view (-1)
void split_view_aspect(unsigned char *image, int screen);
// one frame's camera (image 0x1019cb0, given as camera): from the manager of the frame's screen; first: screen 0's
using SplitViewCamera = void(__attribute__((sysv_abi)) *)(unsigned char *manager, unsigned char *out);
void split_view_camera(unsigned char *image, unsigned char *first, unsigned char *out, SplitViewCamera camera);
// what the render job reads as the game's object motion blur switch: off in a splitscreen frame
bool split_view_object_blur();
// where the heads-up display of a screen is in the image; the frame uses its screen's (-1, one full view: screen 0's)
uint64_t split_view_hud(int screen);
// the address of the camera this pad's sticks are measured against: the game's main camera (image 0x16ea550), or in
// splitscreen the copy kept of the main camera as that pad's screen's last frame left it
uint64_t split_view_stick_camera(unsigned pad);
// the screen (0 or 1) the frame being built is drawn for, -1 when it is one full view
int split_view_built();
// in splitscreen a player's hurt picture shows in their own view only (split_effects.cpp, issue 31)
void install_split_effects(unsigned char *image, uint64_t size);
// once a frame, after the game wrote its settings requests into the frame's render settings (image 0x1b3b4e0):
// what changed in the copy of the frame's screen (0 or 1; -1: one full view, nothing) goes into them, then both
// screens' copies are the frame's settings as the game wrote them
void split_effects_frame(unsigned char *image, int screen);
// around one run of a screen's hurt picture routine (image 0xc1ccc0): begin puts that screen's smoothed values in
// place and returns the address the routine's settings requests name (the screen's copy; the frame's settings when the
// frame is one full view), end keeps the smoothed values for that screen's next run
uint64_t split_effects_begin(unsigned char *image, int screen);
void split_effects_end(unsigned char *image, int screen);
// for a settings request of that screen's routine (the address of the setting it names, the setting's size): when it
// names a setting in the screen's copy, where the value is that the frame's settings last had for it; nullptr
// otherwise. The game writes the first request for an address as it is and mixes each later one in by its weight, so
// the copy's setting gets one request with this value before the routine's.
const unsigned char *split_effects_base(int screen, uint64_t destination, uint32_t size);
// the game fills its two camera records (image 0xfeb710, given as fill; object: its argument) from the frame's camera;
// in a splitscreen frame the other screen's record is then put back to what that screen's last frame wrote
using SplitViewRecords = void(__attribute__((sysv_abi)) *)(unsigned char *object);
void split_view_records(unsigned char *image, unsigned char *object, SplitViewRecords fill);
// the game's frame number that picks this entry (0 .. 31) of its ring of frame settings: the one nearest the counter
long long split_view_frame_number(long long counter, unsigned entry);
// the main thread queued the render job of this frame (its ring entry): the sink learns the frame's number and screen
void split_view_queued(const unsigned char *image, const unsigned char *frame);
// in splitscreen each player's emblem is shown beside their view (split_emblem.cpp, issue 31)
// split_hud.cpp: in a splitscreen view each part of the heads-up display keeps its shape and place, as on PS3
void install_split_hud(unsigned char *image, uint64_t size);
void split_hud_frame(int screen);   // the screen of the frame being built (-1: one full view)
// where a part is drawn: screen position = k * (the game's position - anchor) + anchor, across and down, the anchor
// in screen units (-1 .. 1, up positive)
struct HudPlace {
    float kx, ky, x, y;
};
// PS3's placement of a part in a splitscreen view, from its anchor in the 1280 x 720 layout
HudPlace split_hud_place(float across, float down);
// the placement of the part this request starts (where it returns to in the image), whose pictures and letters lie in
// the box (layout units); false when the part covers most of the layout and is left as it is
bool split_hud_place_of(uint64_t request, float x0, float y0, float x1, float y1, HudPlace *place);
// one queued 2D command (a picture, a list of pictures or a text) placed
void split_hud_command(unsigned char *command, const HudPlace &place);
// letters placed: the vertices from first to end, screen positions
void split_hud_letters(unsigned char *first, const unsigned char *end, const HudPlace &place);
// the game is about to draw its queued 2D (pass), or a part asks for its viewport (no pass): the part before it ends
void split_hud_draw(unsigned char *image, const unsigned char *pass, uint64_t request);
// the game is about to add a letter to this font's buffer
void split_hud_letter(const unsigned char *font);
void install_split_emblem(unsigned char *image, uint64_t size);
// where the GPU keeps pixel (x, y) of a texture that is width pixels wide and stored in small tiles (8 x 8)
unsigned split_emblem_tiled_index(unsigned x, unsigned y, unsigned width);
// a GPU texture descriptor (8 words) of the kind the helper makes for an emblem (square, blue green red alpha bytes,
// small tiles, one level): its edge and where its pixels are; false for any other texture
bool split_emblem_texture(const uint32_t descriptor[8], unsigned *edge, uint64_t *pixels);
// the plain emblem laid over the sprayed one (either may be nullptr; both as the GPU keeps them, bottom row first)
// as edge x edge pixels of red, green, blue, alpha with the colours multiplied by alpha, top row first
void split_emblem_compose(const unsigned char *plain, const unsigned char *sprayed, unsigned edge, unsigned char *out);
// a frame starts: its screen (0 or 1), -1 for one full view. A screen whose last frame did not show its emblem, and
// both screens in one full view, lose their picture
void split_emblem_frame(int screen);
// the game reached the emblem's place in the frame's heads-up display: the sink gets the picture when it is new
void split_emblem_corner(const unsigned char *image);
// a word on its own line in u3-switches.txt in the --user folder (tonemap_curve.cpp)
bool user_switch(const char *word);
// the PS3 improved tonemap curve: rewrites the tonemap constants when the render settings ask for it (tonemap_curve.cpp)
bool improved_tonemap_curve(float *constants, const unsigned char *settings, bool t1_curve, bool display = true);
// the default choice: the improved curve where the render settings' exposure maximum is at least 2 (not Borneo co-op)
bool improved_curve_by_default(const unsigned char *settings);
// the PS3 colour grading in net games: the LUT update samples a table baked from the render settings (lut_grading.cpp)
bool install_ps3_lut_grading(unsigned char *image, uint64_t size);
// true when the render settings ask for PS3 grading (lut-enable above one half, no PS4 table named; as on PS3 also when
// all values are zero); lut gets lut-enable and the 35 parameters in their order (+0x740, then +0x760..+0x7e8)
bool ps3_grading_inputs(const unsigned char *settings, float lut[36]);
// the PS3 colour table of those 36 values: 32x32x32 RGBA8, index r + 32 g + 1024 b (the caller's rounding mode is kept)
void bake_ps3_grading_lut(const float lut[36], unsigned char *rgba);

}  // namespace u3fix
