// runtime_level_sync.h - Uncharted 3 and Uncharted 2 multiplayer: the server's live data synced by the game itself
// when the player picks Play Online (Uncharted 3) or Multiplayer (Uncharted 2), as PS3 does on its Connecting page.
//
// PS3 downloads the server's live data there (Uncharted 3 1.19: net18.bin, the level and actor archives of its
// live-data lists: the Lab maps, the skins; Uncharted 2 GOTY: net-patch9.bin and the maps' spawn packages) and mounts
// it, "Syncing Level Data..." on Uncharted 3's bar. The PC game reads PS4 files, so the downloaded PS3 data must also be
// converted: the game runs the import's converter for it (u3import / u2import --server-only, the command the launcher
// hands the game in UNCHARTED_U3MP_SYNC / UNCHARTED_U2MP_SYNC), on its own thread, and shows its work on the same bar:
//   steps 1..7    the server's game data checked and downloaded ("Connecting...")
//   steps 8..18   the converter makes the PS4 files from it ("Syncing Level Data...")
// The converter writes the files into the import's overlay folders, which the game reads (--app0-overlay): new files
// join the game's file index at once (runtime_file_reindex_overlays). A file the game has already read that changed
// (a table it loaded at boot) needs a restart of the game; the result says so.
//
// The U3 helper calls it through its host table (uncharted_host.h, level_sync); Uncharted 2's Multiplayer entry
// (src/u2mp/session.cpp) calls runtime_level_sync_game(2, ...). Implementation: runtime_level_sync.cpp.
#ifndef RUNTIME_LEVEL_SYNC_H
#define RUNTIME_LEVEL_SYNC_H

#include <stdint.h>

#ifdef __cplusplus
#include <functional>
#include <string>
#include <vector>
#endif

// results of runtime_level_sync
#define LEVEL_SYNC_NONE (-1)      // start: no sync for this game (LAN, no import, an older launcher); poll: none started
#define LEVEL_SYNC_RUNNING 0      // start: started; poll: still running (*step: the bar's step)
#define LEVEL_SYNC_DONE 1         // the server's files are in place (nothing changed, or only files not read yet)
#define LEVEL_SYNC_KEPT 2         // not synced (note: why); the game goes on with the files it has
#define LEVEL_SYNC_RESTART 3      // in place, but a file the game already read changed: the game must start again

#ifdef __cplusplus
extern "C" {
#endif
// game: 3 (Uncharted 3) or 2 (Uncharted 2). op 0: start a sync (a running one goes on); op 1: poll. *step: the
// Connecting bar's step (0..18) to show; note: a short text for the player (UTF-8, NUL-ended, cut to cap), for KEPT and
// RESTART.
int runtime_level_sync_game(int game, int op, uint32_t *step, char *note, uint32_t cap);
// the U3 helper's entry (host table): runtime_level_sync_game(3, ...)
int runtime_level_sync(int op, uint32_t *step, char *note, uint32_t cap);
// runtime_file.cpp: the game opened this host file (only files below an import's folder are kept)
void runtime_level_sync_opened(const char *host_path);
// runtime_file.cpp: every /app0 overlay indexed again (files the sync added become visible)
void runtime_file_reindex_overlays(void);
#ifdef __cplusplus
}

namespace level_sync {
// The converter's output, line by line ("@U3MP {json}" or "@U2MP {json}" events; anything else is log text), as the
// bar's state.
struct Progress {
    uint32_t step = 0;             // the bar's step so far (never goes back)
    bool converting = false;       // the converter makes files (steps 8..18)
    bool finished = false;         // the final "server" event came
    std::string status;            // its status: ok, failed, later
    std::string note;              // its note
    std::vector<std::string> changed;   // files (relative to the import's recipe folder) whose content changed
    void feed(const std::string &line);
};
// A program run with its output (stdout and stderr) read line by line; its exit code, or -1 when it could not start.
// The one platform function here (Windows: CreateProcessW and a pipe; elsewhere: posix_spawn and a pipe).
int run_lines(const std::vector<std::string> &argv, const std::function<void(const std::string &)> &line);
// The final result for a finished Progress: DONE, KEPT or RESTART. `opened`: was this changed file read by the game?
int outcome(const Progress &p, int exit_code, const std::function<bool(const std::string &)> &opened, std::string &note);
}  // namespace level_sync
#endif
#endif
