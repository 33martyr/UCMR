// gp4.h - the update package as a project for the player's own PKG tool: the files we make (the executable,
// param.sfo, the helper's files) are written to a folder, and a .gp4 project (XML) lists every file of the update with
// the place it comes from (our folder, the multiplayer import, the player's dump), so nothing large is copied.
// This program does not build or sign the .pkg itself.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include "le.h"

namespace ps4pkg {

// One file of the update: its path in the game folder (/app0, "/" separated, no leading slash) and where its bytes
// are (a file on this PC, or bytes in memory that write_project writes into the project folder).
struct PkgFile {
    std::string path;
    std::filesystem::path source;
    Bytes data;
};

struct PkgProject {
    std::string content_id;   // the player's own (param.sfo)
    std::vector<PkgFile> files;
};

// Writes <dir>/files/... (the in-memory files) and <dir>/project.gp4 (volume type pkg_ps4_patch); returns the .gp4.
std::filesystem::path write_project(const PkgProject &p, const std::filesystem::path &dir);

}  // namespace ps4pkg
