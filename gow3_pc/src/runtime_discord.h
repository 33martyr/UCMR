/* Discord "Playing" card for the game being played (runtime_discord.cpp): the game's own title (one Discord
 * application per game), whether the player is in the campaign or in multiplayer, in the campaign the chapter, in
 * multiplayer whether they are in the lobby, matchmaking or a custom game and in a match its game type and map, with
 * the launcher's logo and two buttons (the UCMR Discord server and the download page). It talks to the Discord app on
 * this computer over its local socket; without Discord nothing happens. */
#pragma once

#include <string>

namespace discord_presence {

// Where the player is. The campaign is the default: Uncharted: Drake's Fortune and a game without multiplayer never
// report anything else.
enum class Place { Campaign, Lobby, Matchmaking, Custom, MatchmakingMatch, CustomMatch };

// Once, before the game runs: picks the game's Discord application from UNCHARTED_GAME (u1, u2, u3) and starts the
// thread that keeps the card up to date. Does nothing when started a second time.
void start();
// The player's place now, and in a match the game type's and the map's names in the game's language ("" unknown).
// Any thread; cheap; only a change is sent.
void set(Place place, const std::string &game_type = {}, const std::string &map = {});
// A campaign save's subtitle as the game writes it ("Campaign 90% Complete - <chapter>"): its chapter is shown in
// the campaign. Other subtitles (a profile save's) are ignored.
void set_chapter_from_save(const char *subtitle);
// A function that reports the place with set(), run on the game's thread at most once a second by game_tick()
// (Uncharted 3: read from the game's own state). nullptr: none.
void set_sampler(void (*sampler)());
// Called often on the game's thread (the pad's sampling): runs the sampler when one is due.
void game_tick();

}  // namespace discord_presence
