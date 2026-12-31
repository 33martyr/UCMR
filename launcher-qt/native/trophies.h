// trophies.h - TROPHIES: the trophies of the games and what this player earned, for the launcher's tab, and the
// reset. The game runtime saves each earned trophy in <user>/trophy/trophyNN.txt, one "id time" line each (NN: the
// game's trophy list, 01 Uncharted 1, 02 Uncharted 2, 03 Uncharted 3; The Last of Us: <user>/tlou/trophy/trophy00.txt); a list's platinum counts as earned once all its
// other trophies are, as the console awards it. The names come from the public trophy lists
// (the game's trophy packs keep theirs encrypted); the pictures are the plain PNG files of the game's own packs
// (sce_sys/trophy/trophyNN.trp), copied out once. Part of uncharted_native.dll; Windows, Linux and macOS.
#pragma once

#include "json.h"

#include <string>

namespace trophies {

// The games' lists: [{"list", "game", "trophies": [{"id", "name", "text", "grade" (platinum | gold | silver |
// bronze), "earned", "date" (the day it was earned, "" when not), "picture" (a PNG file, "" when there is none)}]}].
// user_dir: the runtime's user folder; game_dir: the Collection's folder with sce_sys/trophy; last_dir: The Last of Us' (its
// list is left out while this is empty); pictures_dir: where the pictures are copied to.
json::Value lists(const std::string &user_dir, const std::string &game_dir, const std::string &last_dir,
                  const std::string &pictures_dir);

// Forgets the earned trophies of one list (1-4), or of all (0): each trophyNN.txt is moved to
// <user>/trophy-reset/trophyNN-<time>.txt, so nothing is lost for good. False with error set when a file stays.
bool reset(const std::string &user_dir, int list, std::string &error);

}  // namespace trophies
