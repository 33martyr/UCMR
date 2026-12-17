// The in-game menu's view of the player's RPCN friend list (gpu/shim/gow3_overlay.cpp, its Friends section), in every
// game. Uncharted 2's online code (online.cpp) keeps a copy of the rows here each time it reads the list, so the menu
// can read them on the present thread. In Uncharted 1 and 3 (and in Uncharted 2 until its own online code runs) a
// small thread of its own keeps the link to RPCN up for the list: it reads only friend news (a friend request shows
// a notification at the top right) and nothing of the game.
#pragma once
#include <string>
#include <vector>

namespace u2mp::online {

struct MenuFriend {
    enum Kind { Friend, RequestIn, RequestOut };
    std::string name;    // online id
    std::string state;   // "Offline", what the friend is playing, "Friend request" or "Request sent"
    bool online = false;
    Kind kind = Friend;
};

/// Starts the menu's link to RPCN (once; nothing when Uncharted 2's online code has the link, or when the player is
/// not signed in to RPCN in the launcher). Call it once the game shows frames.
void menu_link_start();

/// The rows in the game's order (friends in this game, the others online, offline, then the requests), and the line
/// above them: who is signed in, or why there is no list. False while there is no list: online is off, the link is
/// not up, or the list has not been read yet.
bool menu_friends(std::vector<MenuFriend>& rows, std::string& status);

struct MenuRecent {
    std::string name; // online id
    std::string game; // "Uncharted 3" or "Uncharted 2"
    std::string when; // the day of the last match together (YYYY-MM-DD, UTC)
};

/// The players met in recent matches (u3-recent-players.txt, written by the Uncharted 3 helper, and Uncharted 2's
/// file when the launcher names one) who are neither friends nor in a friend request, newest first; the status line
/// as for menu_friends. False while the friend list is not known (nobody can be left out yet).
bool menu_recent_players(std::vector<MenuRecent>& rows, std::string& status);

/// Sends a friend request to that online id, or accepts its request.
void menu_friend_add(const std::string& online_id);
/// Removes that friend, declines its request or cancels ours.
void menu_friend_remove(const std::string& online_id);

} // namespace u2mp::online
