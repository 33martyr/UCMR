// online_section.h - the launcher's online section (online_section.cpp) as u3_online_api.cpp drives it.
// Every call comes from the launcher's thread, one at a time (u3_online_api.cpp holds a lock).
#pragma once

#include <string>

#include "json.h"

namespace online {

// once; state: {"dns": the launcher's u3mp_dns setting, "direct": the launcher was started to play at once (no
// automatic sign-in)}; false when it could not open
bool open(const std::wstring &user_dir, const json::Value &state);
// about every 200 ms; host: {"game_alive": the launcher's game process runs, "game": the chosen game ("u1" / "u2" / "u3"),
// optional "dns": the launcher's u3mp_dns (a change there is taken into the section's DNS box; act and handoff read it too)};
// returns {"config": {launcher settings to change}}
json::Value tick(const json::Value &host);
// the section's tree for Uncharted 3's ("u3") or Uncharted 2's ("u2") MULTIPLAYER page: an array with one section
json::Value page(const std::string &game);
// a click ("button"), typed text ("entry") or Enter ("enter") on a node "online:..." of that game's page; returns as tick
json::Value act(const std::string &game, const std::string &id, const std::string &kind, const json::Value &value,
                const json::Value &host);
// before the game starts: {"set": {name: value}, "unset": [names]} for its environment. The values are secret.
json::Value handoff(const std::string &game, const json::Value &host);
// the launcher is gone (close, or its pipe ended): sessions without a linked game end now; the rest stay until their game
// leaves. No automatic sign-in from here on.
void linger();
// a game is linked through a session's relay right now
bool linked();
// the end: every session ends (waits up to about 2 s per session)
void close();

}  // namespace online
