// dctools/serverdata.hpp: the community server's game data (DATA2) as the PS3 game sees it once online.
// net18.bin lists the packs the game downloads (<dir>/<name>-7.psarc, mounted at <dir>, so a member <m> is the game
// file <dir>/<m>) and marks the actor list's entries it downloads as single paks (build/main/actor33/<name>.pak). The
// game reads a file from these before its own archives: a server file is the PS3 game's file of that path. A file the
// list names and the folder does not have (the server does not serve it) is absent.
#pragma once
#include "u3fix.hpp"

namespace u3::serverdata {

// one file of the server's data
struct File {
    std::string archive;   // the pack that holds it, or the file itself (entry 0)
    size_t entry = 0;      // the pack's entry (1-based); 0: a plain file
    Bytes read() const;
};

// net18.bin's level list: (dir, name) of the packs <dir>/<name>-7.psarc, in its order; empty when there is none
std::vector<std::pair<std::string, std::string>> level_list(const Bytes &net18);
// net18.bin's actor list: the names of the entries the game downloads (build/main/actor33/<name>.pak)
std::vector<std::string> actor_list(const Bytes &net18);

// every file the server's data in `usrdir` (DATA2's USRDIR) gives the game, by game path ("build/main/pak23/x.pak"):
// the listed packs in list order (a later pack's file replaces an earlier one's), then the listed actor paks. Empty
// without usrdir or its net18.bin. Made once per folder.
const std::map<std::string, File> &files(const std::string &usrdir);
// the server's paks in one game folder ("build/main/pak23"): name without ".pak" -> file
std::map<std::string, File> paks(const std::string &usrdir, const std::string &dir);

}  // namespace u3::serverdata
