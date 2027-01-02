/* runtime_tlou_unlocks: the launcher's "Unlock everything" in The Last of Us Remastered: the player's guns with all their
 * upgrades, the character's upgrades, the recipes and the collectibles; in Factions every item of the loadouts. */
#pragma once
#include "runtime.h"
#include <cstdint>

namespace tlou_unlocks {

using WeaponData = unsigned char *(ABI *)(uint32_t weapon); /* the game's: looks up a weapon's data */

/* Finds the game's functions; returns why it cannot. */
const char *find(unsigned char *image, uint64_t size);

/* Once per frame, in the game's own thread, with the pages of the debug menus that give weapons (weapons) and hold the
 * settings of Factions (net). */
void frame(bool on, unsigned char *weapons, unsigned char *net, WeaponData weapon_data);

}  // namespace tlou_unlocks
