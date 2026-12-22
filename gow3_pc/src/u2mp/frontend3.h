// u2mp frontend3: what the frontend files share for the matchmaking port (frontend3.cpp), the
// session layer (session.cpp) and the playlists (menus.cpp). See u2mp/docs/PORT-FRONTEND3.md.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ps3_matchmaking.h"

namespace u2mp {

// menuimages.cpp: a net image's material by its PS3 id (PS4 net.pak first, then net-u2mp), NULL when
// none; and a textured quad drawn into the frame's deferred 2D arena (screen units, white, alpha).
uint8_t *menu_net_material(uint32_t id);
void menu_draw_quad(uint8_t *material, float x, float y, float w, float h, float u0, float v0, float u1, float v1,
                    float alpha, float rgb = 1.0f);
// loading.cpp: the multiplayer loading screen (PS3 0x4ae638) with its card systems; see PORT-FRONTEND5.md.
void install_loading(int &installed);

// menus.cpp: the game types of the chosen matchmaking playlist (NetPlayerData+0x104). False when no
// playlist of ours is chosen.
bool playlist_game_types(std::vector<int32_t> &types);
// The position of playlist `id` in the PS3 playlist list, or -1.
int32_t playlist_index(uint32_t id);
// The icon image ids (game type record +8) of playlist `id`'s game types, in game type order, at most `max`;
// 0 when it is not one of ours (menuimages.cpp draws them under the playlist picture, image type 0x25).
int playlist_type_icons(uint32_t id, uint32_t *icons, int max);

namespace session {
// Session message types >= kFrontendMessages are frontend3's (session.cpp forwards them).
constexpr uint8_t kFrontendMessages = 0x10;
// Sends a session message (body[0] = type). slot -1: every member but `except` (host: the clients;
// a client only reaches the host, slot 0).
void send_message(int slot, const std::vector<uint8_t> &body, int except = -1);
// The net clock (PS3 [0xf116d4]+0xc): 300 ticks per second; 0 while not in Multiplayer.
uint32_t net_ticks();
// Moves the net clock by `ticks` (the clock sync with a PS3 host, gamenet.cpp).
void step_net_clock(int32_t ticks);
// Host: creates the match of the current net game and takes the party along (what Start Match
// does in a custom game; matchmaking calls it when the vote countdown ends).
void create_match();
// The rank (badge index) a party member published; 0 when unknown.
uint32_t member_rank(uint32_t net_id);
}  // namespace session

namespace matchmaking {
// Playlist `id` as the PS3 playlist table has it (the server's data, else the game's); without a row there, from our own
// playlist record.
ps3_mm::Playlist playlist(uint32_t id);
// True when the matchmaking page handler is ours (PAGE_MULTIPLAYER_MATCHMAKING 0x64e910).
bool installed();
// Party leader, Start Match in matchmaking mode: PS3 0x43aab0 -> START_MATCHMAKING 0x43e99c.
void leader_start();
// A session message of type >= session::kFrontendMessages from transport slot `from`.
void on_message(uint8_t from, const uint8_t *data, size_t size);
// Host, online: a player reached the transport (a stranger joined our matchmaking room).
void on_peer_joined(uint8_t slot);
// Online: the matchmaking room's host left and the room goes on under a new one (host = this PC). Not reached
// while lobby host migration is off (online.cpp on_host_lost): on_host_left replaces it.
void on_migrated(bool host);
// Online (PS3 state 17 -> 35 -> 19): we left a stranger's matchmaking room because its host went away (or it removed
// us). host: this PC searches again from the first criteria; else a party member waits for its leader in 19.
void on_host_left(bool host);
// ---- with PS3 players (crossplay-ps3.md section 14) ----
// We are in a matchmaking room hosted by a PS3 now: its messages run the vote and the start.
void on_ps3_room();
void on_ps3_vote(int32_t a, int32_t b, uint32_t ticks);   // our net games, -1 for one this PC does not have
void on_ps3_vote_cast(int choice);
void on_ps3_result(int32_t game, uint32_t ticks);
// Our PS3 party leader: went into matchmaking (0x107), left it (0x108), cancelled its Start Match (0x115).
void on_leader_starts();
void on_leader_left();
void on_leader_back();
// We gather, and a PS3 member of our party cannot reach our room (0x103): the party searches again.
void on_party_member_failed();
}  // namespace matchmaking

}  // namespace u2mp
