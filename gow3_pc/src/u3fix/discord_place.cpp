// Uncharted 3 1.02: the player's place for the Discord card (runtime_discord.h), read from the same game state the
// multiplayer helper shows friends (u3mp/helper-source/spec: G18 3.7 and its data table, G19 the friend card, G39,
// G20). Runs on the game's thread (discord_presence::game_tick), about once a second.
//
// Multiplayer is active from the helper's NetInit to its NetShutdown (a flag of the net state); outside it the
// player is in the campaign. In multiplayer: a match exists (the net game manager's match state), a matchmaking
// search runs (the net state), or the net menu mode says which multiplayer menu the player is in (1 Find Game,
// that is matchmaking; 2 Custom Game). In a match the net game played (the manager's net game index) names its map
// and its game type: its record in the net game table gives the map id and the game type, the map table the map's
// text id, the rule sets the game type's text id, and the game's text table the words in the player's language.
// Installed only when match_settings_netgame.cpp found its bytes, which places the game's data where these offsets
// are.
#include "u3fix_hook.h"

#include "../runtime_discord.h"

#include <cstring>
#include <string>

namespace u3fix {

namespace {

const unsigned char *g_image = nullptr;

// game data and functions (image offsets)
constexpr uint64_t kMultiplayer = 0x17d5c61;   // u8 non-zero: multiplayer is active
constexpr uint64_t kSearch = 0x17d5c98;        // s32 non-zero: a matchmaking search runs
constexpr uint64_t kMenuMode = 0x17d603c;      // u32: the net menu mode (1 Find Game, 2 Custom Game)
constexpr uint64_t kMatch = 0x17d1868;         // s32 non-zero: a match exists
constexpr uint64_t kNetGame = 0x17d167c;       // s16: the net game played (index into the net game table)
constexpr uint64_t kSymbolValue = 0x11f2bf0;   // script symbol -> pointer to its value
constexpr uint64_t kTextFind = 0xf32ae0;       // text table find(table, text id) -> text or null
constexpr uint64_t kTextTable = 0x17026b8;     // the game's text table
constexpr uint32_t kNetGames = 0x3b9a067d;     // {s32 count, pad, records of 0xd0}: +4 map id, +0xc game type
constexpr uint32_t kRuleSets = 0xf985c7b6;     // {s32 count, pad, entries of 0x58}: +0 text id of the type's name
constexpr uint32_t kMaps = 0x0dec97a4;         // {s32 count, pad, entries of 0x98}: +0 map id, +4 text id of its name

template <typename T> T at(const unsigned char *p, uint64_t o) {
    T v;
    std::memcpy(&v, p + o, sizeof v);
    return v;
}

// a script table {s32 count, pad, pointer to the entries}: entry i of `size` bytes, nullptr when there is none
const unsigned char *entry(uint32_t table, int64_t i, uint64_t size) {
    using SymbolValue = void **(__attribute__((sysv_abi)) *)(uint32_t);
    void **value = reinterpret_cast<SymbolValue>(const_cast<unsigned char *>(g_image) + kSymbolValue)(table);
    if (!value || !*value || i < 0) return nullptr;
    const unsigned char *t = static_cast<const unsigned char *>(*value);
    const unsigned char *entries = at<const unsigned char *>(t, 8);
    return entries && i < at<int32_t>(t, 0) ? entries + size * uint64_t(i) : nullptr;
}

std::string text(uint32_t id) {
    using TextFind = const char *(__attribute__((sysv_abi)) *)(void *, uint32_t);
    const char *t = reinterpret_cast<TextFind>(const_cast<unsigned char *>(g_image) + kTextFind)(
        const_cast<unsigned char *>(g_image) + kTextTable, id);
    return t ? t : "";
}

void names(int32_t game, std::string &type, std::string &map) {
    type.clear();
    map.clear();
    const unsigned char *record = entry(kNetGames, game, 0xd0);
    if (!record) return;
    if (const unsigned char *rules = entry(kRuleSets, at<int32_t>(record, 0xc), 0x58)) type = text(at<uint32_t>(rules, 0));
    const uint32_t map_id = at<uint32_t>(record, 4);
    for (int64_t i = 0;; ++i) {
        const unsigned char *m = entry(kMaps, i, 0x98);
        if (!m) break;
        if (at<uint32_t>(m, 0) == map_id) {
            map = text(at<uint32_t>(m, 4));
            break;
        }
    }
}

void report() {
    using P = discord_presence::Place;
    if (!at<uint8_t>(g_image, kMultiplayer)) return discord_presence::set(P::Campaign);
    const uint32_t mode = at<uint32_t>(g_image, kMenuMode);
    if (at<int32_t>(g_image, kMatch)) {
        static int32_t named = -1;
        static std::string type, map;
        const int32_t game = at<int16_t>(g_image, kNetGame);
        if (game != named || map.empty()) {   // again while the tables are not loaded yet
            named = game;
            names(game, type, map);
        }
        return discord_presence::set(mode == 2 ? P::CustomMatch : P::MatchmakingMatch, type, map);
    }
    if (at<int32_t>(g_image, kSearch) || mode == 1) return discord_presence::set(P::Matchmaking);
    discord_presence::set(mode == 2 ? P::Custom : P::Lobby);
}

}  // namespace

void install_discord_place(const unsigned char *image) {
    g_image = image;
    discord_presence::set_sampler(report);
}

}  // namespace u3fix
