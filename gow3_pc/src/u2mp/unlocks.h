// u2mp unlocks: every multiplayer unlockable reported unlocked / owned, and the GOTY skin and booster
// tables the PS4 net.bin lacks. See unlocks.cpp and u2mp/docs/UNLOCKS.md.
#pragma once
#include <cstdint>
#include <vector>

namespace u2mp {

// Hooks the unlock-condition check (0xa4bb40) and the co-op weapon upgrade level (0xa4d280).
void install_unlocks(int &installed);

// Binds the GOTY skin (5a4731d2) and booster (916e03b0) tables from net-patch9 over the PS4 stubs (plus
// net-npc-info, character attributes, speakers, material parameters and default settings: UNLOCKS.md 3.1)
// and lists every booster in 0x113a788. Idempotent and cheap once done; only acts while NET_SM > 1 (call it
// whenever the multiplayer menus are up: progression.cpp does, from 0x64e810).
void unlocks_refresh();

// Text of a skin name id that no text bank has (the GOTY DLC skins whose names came from the PS3 DLC
// banks): a label made from the skin's actor package name. NULL for other ids. For the TextDb miss path.
const char *unlocks_text(uint32_t id);

// CRC of the skin table's ids in order (0 until the tables are bound): the PCs of a match must agree,
// since the player data message sends skins by position (session.cpp compares it at join).
uint32_t unlocks_skin_fingerprint();

// Skin and booster ids in record order, for the PS3 index maps (ps3_convert.cpp; crossplay-ps3.md section 11): `pc` = the
// tables the game indexes now, `ps3` = net-patch9's own tables (the PS3's order; empty when not imported). Skin side
// 0 hero, 1 villain. False while the game has neither table.
struct IndexTableIds {
    std::vector<uint32_t> skin_pc, skin_ps3;
    std::vector<uint8_t> side_pc, side_ps3;
    std::vector<uint32_t> booster_pc, booster_ps3;
};
bool unlocks_index_tables(IndexTableIds &out);

// The local player's chosen hero and villain actor packages, NULL until a choice is applied.
const char *unlocks_local_skin();
const char *unlocks_local_villain();

// Re-applies each net slot's character index and the local slot's art to the 10-entry per-slot table. In a co-op
// game each slot instead gets the net game's character of its co-op rank (tracker +0x198), as on PS3.
void unlocks_apply_slot_skins();
// 5.8b: the icon of the skin a slot plays, for a team list that is about to show `shown` (a slot art record's own
// icon); `slot` is the row's skin index when known, else -1. 0: leave the picture as it is.
uint32_t unlocks_slot_face(uint32_t shown, int32_t slot);

// The actor package of co-op rank `rank` (0..2) in the current net game, NULL outside a co-op game (or when the
// character is not in the skin table).
const char *unlocks_coop_character(int rank);

}  // namespace u2mp
