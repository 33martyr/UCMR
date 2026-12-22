// u2mp internals shared by the C++ files of the module.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Guest code is x86-64 System V; the runtime is Windows x64. Every function the guest calls, and
// every guest function we call, uses this convention.
#define U2MP_GUEST __attribute__((sysv_abi))

extern "C" unsigned char *runtime_near_image_alloc(size_t bytes, int executable);

namespace u2mp {

// The loaded Uncharted 2 1.02 image (addresses below are image offsets of that build).
struct Image {
    unsigned char *base = nullptr;
    uint64_t size = 0;
    const uint64_t *segments = nullptr;  // {address, size, flags} triples
    uint64_t segment_count = 0;

    template <typename T> T *at(uint64_t offset) const { return reinterpret_cast<T *>(base + offset); }
    bool executable(uint64_t offset, uint64_t length) const;
    bool matches(uint64_t offset, const unsigned char *bytes, size_t length) const;
};

extern Image image;

// Executable bytes within rel32 range of the image (shared 64 KiB blocks); NULL when none is left.
unsigned char *near_stub(size_t bytes);
// Replaces the guest function at `offset` (its first `length` bytes, at least 5) with a jump to
// `host`, a U2MP_GUEST function. The original code is not kept: only for functions we port whole.
bool replace_function(uint64_t offset, unsigned length, void *host, const char *name);
// Points the call instruction at `offset` (which must call `expected_target`) at `host` instead.
bool retarget_call(uint64_t offset, uint64_t expected_target, void *host, const char *name);

void log(const char *format, ...) __attribute__((format(printf, 1, 2)));

// Uncharted 2 1.02 addresses (image offsets), each checked in install.cpp before use.
namespace addr {
constexpr uint64_t menu_manager = 0x1136640;      // the frontend menu manager object
constexpr uint64_t show_page = 0x5cb990;          // ShowPage(menu, page id, flags)
constexpr uint64_t cb_multiplayer = 0x5eb160;     // BUTTON_MULTIPLAYER callback (stripped: ret)
constexpr uint64_t reg_multiplayer = 0x5ed9db;    // its registration (id 0xed9d8ae1)
}  // namespace addr

// String ids: CRC-32 of the name, MSB first, polynomial 0x04C11DB7, no init, no final xor.
constexpr uint32_t sid(const char *s, uint32_t crc = 0) {
    for (; *s; ++s) {
        crc ^= uint32_t(uint8_t(*s)) << 24;
        for (int i = 0; i < 8; ++i) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
    }
    return crc;
}
static_assert(sid("BUTTON_MULTIPLAYER") == 0xed9d8ae1u, "string id function");

void install_frontend(int &installed);
void install_natives(int &installed);   // natives.cpp: the co-op / net script natives
void install_remaining(int &installed); // remaining.cpp: the last stubbed callbacks and Applies
void mute_players_frame();              // remaining.cpp: Mute Players list callbacks in the table (per session frame)
void install_menus(int &installed);     // menus.cpp: the multiplayer menu queries (u2mp/docs/MENUS.md)
void menus_help_bar_frame();            // menus.cpp: help bar L1 / R1 pictures, per menu frame (MENUS.md 3.8.1)
void install_menuimages(int &installed); // menuimages.cpp: net image ids, lost menu image types (MENUS.md 7)
void install_unlocks(int &installed); // unlocks.cpp: every MP item unlocked, GOTY skin/booster tables (UNLOCKS.md)
void install_loading(int &installed);  // loading.cpp: PS3 match loading screen (PORT-FRONTEND4.md)
void loading_hide(const char *why);
// loading.cpp: the menu's text-in-rect item (0x5b5450) as the loading screen draws its texts: colour transform
// `xform` (10 floats), text centred in (x, y, w, h) of the 1280x720 canvas. False, nothing drawn, when the
// function's start is not as expected or there is no text.
bool menu_text_in_rect(const float *xform, const char *text, float x, float y, float w, float h);
// loading.cpp: a menu is up: the menu manager's state word s32 [0x1136640 + 0x1014] is not 0 (PS3 +0x5b4,
// parity-m-features.md 10.2). False when the PS4 users of the word are not as expected (logged once).
bool menu_up();
void install_dlc(int &installed);       // dlc.cpp: DLC maps offered only when imported (u2mp/docs/DLC.md)
void install_menudraw(int &installed);  // menudraw.cpp: 2D command arena 192 KiB -> 2 MiB (PORT-MENUDRAW.md)
void install_frontend2(int &installed); // frontend2.cpp: partial menu functions vs PS3 (PORT-FRONTEND2.md)
void install_frontend6(int &installed); // frontend6.cpp: "Starting in" popup, vote level preload (PORT-FRONTEND6.md)
void install_netanim(int &installed);   // netanim.cpp: snapshot clip phases + NetAnimCmdGenerator slot 4, PS3 0x453c10 (PORT-NETANIM.md)
bool netanim_phases_installed();        // netanim.cpp: every snapshot leaf carries the 10-bit phase (the PC form)
// netanim.cpp: an art group's anim index table (the one a net anim index points into): per index the entry's name id
// and its clip's frame count (0: no clip); false when not readable. The count alone: -1 when not readable.
bool netanim_group_table(const void *group, std::vector<uint32_t> &ids, std::vector<uint16_t> &frames);
int32_t netanim_group_count(const void *group);
// netanim.cpp: changes when the group's table is loaded anew (entry table address, first and last id); 0 not readable.
uint64_t netanim_group_stamp(const void *group);
void install_ps3_events(int &installed); // ps3_convert.cpp: events and anim data in the PS3 form for PS3 peers
// ps3_convert.cpp: the thread that runs the net frame (session.cpp frame_work) calls this every frame; only that thread
// builds the net game map, every other caller gets the last map built (crossplay-ps3.md 11.1).
void ps3_mark_net_thread();
// ps3_convert.cpp: a PS3 host's LoadLevel named a net game this PC lacks and was not applied (crossplay-ps3.md 11.4):
// true once per refusal, with the PS3's index. The session code leaves the match with "map not on PC".
bool ps3_load_level_refused(int32_t &index);
// ps3_convert.cpp: the one net game index map between a PS3 and this PC (crossplay-ps3.md 11.1, ps3_match.h), built
// over the bound *net-games* table: -1 = no such game on the other side.
int32_t net_game_from_ps3(int32_t ps3_index);
int32_t net_game_to_ps3(int32_t pc_index);
void install_frontend3(int &installed); // frontend3.cpp: matchmaking, vote, leader back-out (PORT-FRONTEND3.md)
void install_spawn(int &installed); // spawn.cpp: spawner lookup at match start (PORT-SPAWN.md)
//void scan_type_vtables();        // spawn.cpp: find the per-type update pointers in the image (off: see session.cpp frame_work)
void install_gameplay2(int &installed); // gameplay2.cpp: connection event Applies (PORT-GAMEPLAY2.md)
void install_visibility(int &installed); // visibility.cpp: PS3 KickVisibilityJob 0x494c38 (PORT-GAMEPLAY3.md 7)
void install_scripttime(int &installed); // scripttime.cpp: net-timer track-group delta (PORT-SCRIPTTIME.md)
void install_hud(int &installed);       // hud.cpp: multiplayer HUD draw, PS3 0x8aef68 (PORT-HUD.md)
void install_medals(int &installed);    // medals.cpp: default icon for medals net.pak lacks
void hud_weapon_tick();                 // hud.cpp: weapon panel trigger, from the frame (not the HUD draw)
// hud.cpp: white text through the game's DrawText (0xcc9a70) at (x, y) of the 1280x720 canvas; nothing when
// install_hud did not check DrawText's bytes. The menu version text (session.cpp, spec parity-e-flow2.md 2.11).
void hud_menu_text(float x, float y, float scale, const char *text);
void install_scoreboard(int &installed); // scoreboard.cpp: in-match scoreboard, PS3 0x4cbf00 / 0x4cbc10
void sync_netstat_ranks();               // session.cpp: copy current NetStatGame levels from the trackers
void install_ticker(int &installed);     // ticker.cpp: PAGE_MULTIPLAYER stats ticker refresh (parity-ticker-respawn.md 1)
void ticker_refresh();                   // ticker.cpp: from the multiplayer page's per-frame update (main thread)
void install_rosternames(int &installed); // rosternames.cpp: player display names in the team lists (NetStatGame +0x3918)
void install_matchend(int &installed); // matchend.cpp: match-end watch, test time limit (PORT-GAMEPLAY3.md 6)
void install_solocoop(int &installed); // solocoop.cpp: co-op minimum players 2 -> 1, solo custom Elimination, solo boost spots
void install_gameplay3(int &installed); // gameplay3.cpp: ShowResults::Enter + results countdown (PORT-GAMEPLAY3.md)
void install_nullsites(int &installed); // nullsites.cpp: replay stream fallback at WaitReady::Exit (PORT-NULLSITES.md)
void install_netpatch(int &installed);  // netpatch.cpp: the PS3 server live-data module net-patch9 (PORT-NETPATCH.md)
void install_tier2(int &installed);     // tier2.cpp: event/data fallbacks that need the loaded game data
bool tier2_patch_weapon_damage();        // tier2.cpp: retry until the weapon table is loaded
int netpatch_load();                    // netpatch.cpp: bind net-patch9's symbols when MP is entered (again when the file changed)
uint64_t netpatch_hash(const uint8_t *data, size_t size);  // netpatch.cpp: a file's hash (FNV-1a 64, never 0)
const uint8_t *netpatch_value(uint32_t sid);   // netpatch.cpp: that symbol's value in the server's file last loaded, also when
                                               // the PS4 game keeps its own (dc_lookup finds that one); NULL without
uint64_t netpatch_file_hash();          // netpatch.cpp: netpatch_hash of the net-patch9 last bound, 0 for none
bool netpatch_online_weapons();         // netpatch.cpp: net-patch9's own online weapon settings map is bound (PS3 values)
bool netpatch_server_map(uint32_t map); // netpatch.cpp: a map of the server's bound map table that the PS4 game lacks
// False when the *net-games* record `index` plays on a DLC map whose map pack was not imported.
bool dlc_net_game_available(int32_t index);
// True when the level registry (pak22_ps4.txt, read on each call) has an entry for `level` (dlc.cpp).
bool level_registered(const char *level);
// netinit.cpp: state the removed PS3 multiplayer init set up (u2mp/docs/NETINIT.md). Both idempotent.
void install_crashlog();   // crashlog.cpp: last-chance exception log (diagnostics)
void netheap_install();                     // netheap.cpp: memory context 0x14 gets a heap of its own
void *netheap_alloc(size_t size, size_t align);
void netinit_prepare();   // when Multiplayer is entered
void netinit_match();     // at match start
void netinit_dump(const char *when);   // diagnostics: the tables as the game finds them
// session.cpp: a loaded package by id (no request), NULL when absent.
const uint8_t *package_by_id(uint32_t id);
// menuimages.cpp: "net-u2mp" when the import wrote pak22/ps4/net-u2mp.pak (PS3 menu images), else NULL.
const char *extra_net_package();
// menus.cpp: a random game type of the chosen matchmaking playlist, -1 when none.
int32_t playlist_pick_type();
// ShowPage(menu manager, page id, 0) in the guest.
void show_page(uint32_t page);
// remaining.cpp: the game's message box with body text `body`, the OK button and second text `second` (0 none),
// both game text ids (PS3 0x42a3e8); logs an id the text banks lack.
void game_message_box(uint32_t body, uint32_t second);
// dlc.cpp: the map packs present on this PC as bits (1 << pack: bit 1 map pack 1, bit 2 map pack 2; bit 0 the
// base game, always set).
uint32_t dlc_packs();
// dlc.cpp: the map pack of the *net-games* record's map (0 base, 1 / 2 map pack), -1 unknown; `local_ok` says
// whether this PC can play that map (false when the pack is absent here; Ruins falls back to the base map).
int32_t dlc_net_game_pack(int32_t index, bool &local_ok);
// dlc.cpp: true when the *net-games* record's map is a map pack map that a PC without the pack plays as its base
// version (the Ruins: map pack 1 replaces the PS4 base ruins-multi), so PCs with and without the pack load other maps.
bool dlc_net_game_has_base(int32_t index);
// menus.cpp: the playlist record's maximum party size (+0x1c) and maximum player count (+0x18, PS3 0x49a958);
// 0 for an unknown playlist id.
int32_t playlist_max_party(uint32_t id);
int32_t playlist_max_players(uint32_t id);
// teams.cpp: AssignTeams' per-slot party group and level (spec parity-e-flow2.md 2.6).
void install_teams(int &installed);
// Tracker slot `slot` (0..9): its party id (0 none) and its level (0 = empty slot, read as 1).
void teams_set_slot(int slot, uint32_t party, uint32_t level);
// menus.cpp: the game type's and the map's names of a *net-games* record, in the game's language ("" unknown); false
// when there is no such record. On the game's thread.
bool net_game_names(int32_t index, std::string &type, std::string &map);
// The community server's own folder below the user dir, "u2mp/servers/<id>": what one server's play leaves on this PC
// (films, career) stays there, so it never shows on another server. The id is the launcher's UNCHARTED_U2MP_SERVER
// ("s" + 10 hex digits, the importer's set id); "" without a usable one (no DNS).
std::string server_rel();
// True when the function at `offset` is a stripped stub: ret, then alignment padding.
inline bool is_ret_stub(uint64_t offset) {
    static const unsigned char stub[] = {0xc3, 0x66, 0x66, 0x66, 0x66};
    return image.matches(offset, stub, sizeof stub);
}

}  // namespace u2mp
