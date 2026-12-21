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
// join the game's file index at once (runtime_file_reindex_overlays). Of the changed files the game has already read:
//   level and actor packages, pictures (.pak, .dds)  read again each time they are loaded: nothing to do
//   the level registry (pak23_ps4.txt, pak22_ps4.txt) loaded at boot: its changed and new level entries are read into
//                                                    the game's level table at once (the game's updater: u3fix
//                                                    level_defs.cpp, runtime_level_table_u2.cpp), on the game's thread when it
//                                                    asks for the result, so the game goes on into multiplayer as PS3
//   the net script module (dc1/ps4/net.bin) read by an earlier LAN game and kept in memory
//                                                    loaded again by the U3 helper before the game goes online, when
//                                                    the helper has said it does (op 2): PS3 1.19 does the same at each
//                                                    online start (it releases its own net module and loads the
//                                                    downloaded net18.bin as the net module); op 4 says RELOAD until
//                                                    the helper has done it (op 3)
//   anything else (another script module read before the sync, kept in memory)
//                                                    needs a restart of the game; the result says so, and so does a
//                                                    registry the updater could not take.
// A script module the game has not loaded yet is read from the new file when it is loaded; Uncharted 3 reserves its
// memory for the file's current size (u3fix module_size.cpp), else (that hook not in place) a changed one also needs a
// restart.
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
#define LEVEL_SYNC_RELOAD 4       // op 4: a sync changed the net script module the game holds (after op 2): the caller
                                  // loads it again from the new file before the game goes online, then says so (op 3)
#define LEVEL_SYNC_AVAILABLE 16   // op 2's answer: this game has a sync command (NONE: it has none)
#define LEVEL_SYNC_UPDATE_DUE 17  // op 5's answer: the last sync ended KEPT because the import itself is not current
                                  // (the launcher's update is due or not finished): the level data differs from the
                                  // players who have it, so the game does not go online with it (PS3: the current
                                  // update before online play). An older runtime treats op 5 as a poll: never 17.

#ifdef __cplusplus
extern "C" {
#endif
// game: 3 (Uncharted 3) or 2 (Uncharted 2). op 0: start a sync (a running one goes on); op 1: poll. op 2 (starts
// nothing): the caller loads the net script module again when a sync changed it after the game had read it, so such a
// change is no reason for a restart from now on (switch UNCHARTED_U3_NET_RELOAD=0: not taken, a restart as before);
// answers AVAILABLE when the game has a sync command, NONE when it has none. op 4: RELOAD while the net script module
// the game holds is older than its file (a sync changed it), else DONE; op 3: the caller has loaded it again (DONE).
// op 5 (starts nothing): UPDATE_DUE after a finished sync of this game that was kept because the import is not
// current (the importer's status "later"), else DONE.
// An older runtime treats ops 2 to 4 as a poll: never AVAILABLE or RELOAD. *step: the Connecting bar's step (0..18) to show; note: a short text for the player (UTF-8,
// NUL-ended, cut to cap), for KEPT and RESTART.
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
// What a changed file the game has already read means for this run (by its name, relative to the import's folder).
enum class Read { PerUse, Registry, Held };
Read read_kind(const std::string &rel);
// The final result for a finished Progress: DONE, KEPT or RESTART. `opened`: was this changed file read by the game?
// `taken`: a level registry among them whose change the game's updater takes (none: it counts as held).
// `reloaded`: a changed file the caller loads again (the net script module after op 2): as a file read per use.
int outcome(const Progress &p, int exit_code, const std::function<bool(const std::string &)> &opened, std::string &note,
            const std::function<bool(const std::string &)> &taken = {},
            const std::function<bool(const std::string &)> &reloaded = {});

// A level registry as the game's level table loader reads it: an entry starts at each line that begins with
// "level-name"; its name is the first word after that key, its body the lines after that line up to the next entry
// (what the loader hands its entry reader). Text before the first entry belongs to none.
struct LevelEntry {
    std::string name, body;
};
// false: an entry without a name, or a name twice (the loader would make two entries: not taken)
bool registry_entries(const std::string &text, std::vector<LevelEntry> &out);
// The entries that differ between the registry the game loaded and the one on disk now. `ok` false: not readable as
// a registry (the change cannot be taken in the running game). Entries taken away are only counted (removed): the
// game's level table keeps them, unused, until the next start.
struct RegistryChange {
    bool ok = false;
    std::vector<LevelEntry> changed, added;   // changed: same name, other body; added: names the game does not know
    std::vector<std::string> removed;          // names taken away
};
RegistryChange registry_change(const std::string &before, const std::string &after);
// The game's level table updater: reads the changed entries again and adds the new ones, on the game's thread that
// asked for the sync's result. false (why: a short reason for the log): nothing or not all of it was taken, a restart
// reads it. Registered once the game's image is checked (Uncharted 3: u3fix level_defs.cpp; Uncharted 2:
// runtime_level_table_u2.cpp); none: a restart.
using RegistryUpdater = bool (*)(int game, const RegistryChange &change, std::string &why);
// why_none: when fn is null, why there is none (the log line that asks for a restart names it)
void set_registry_updater(int game, RegistryUpdater fn, const std::string &why_none = std::string());
// A script module file (Uncharted 3: dc1/ps4/<name>.bin, by its name relative to the import's folder). Its memory is
// reserved from the module list the game read at boot: without the game's reservation hook (u3fix module_size.cpp, then
// follow is true) a changed module file the game loads later could overrun its block, so it asks for a restart even
// when the game has not read it yet. Uncharted 2 needs nothing (follow stays true).
bool script_module(const std::string &rel);
// The net script module's file (dc<n>/ps4/net.bin): the one module the U3 helper loads again (op 2).
bool net_module(const std::string &rel);
void set_module_sizes_follow(int game, bool follow);
// The module list (dc<n>/ps4/modules.bin): the game reads it once, at boot. A server's net.bin of another size changes
// only that module's size word in it; when module memory follows the file sizes that word no longer matters, so such a
// change needs no restart.
bool module_list(const std::string &rel);
// before -> after changes nothing but module size words (the word at +0x10 of each 0x28-byte entry of a module list)
bool module_sizes_only(const std::string &before, const std::string &after);
// A text bank (.../text1/.../<n>.networking, .common or .subtitles): the game keeps the bank of its language in memory.
// With the game's reloader it is loaded again from the new file on the game's thread that polls (the way the game's
// language switch loads a bank; Uncharted 3: u3fix text_banks.cpp); without one a restart reads it.
bool text_bank(const std::string &rel);
// (game, the file relative to the import's folder, its size now) -> false (why): not loaded, a restart reads it
using TextReloader = bool (*)(int game, const std::string &rel, uint64_t size, std::string &why);
void set_text_reloader(int game, TextReloader fn, const std::string &why_none = std::string());
// The text bank reloader of Uncharted 2 or 3 (runtime_text_banks.cpp) when the image holds every byte it relies on,
// else null (why_none says why).
TextReloader text_banks(int game, unsigned char *image, uint64_t size, std::string &why_none);
// the bytes text_banks checks for that game, each address with its bytes (for the stand-in image test)
void text_banks_sites(int game, void (*each)(uint64_t at, const unsigned char *bytes, size_t length));
// The game's /data folder on the host: after a sync, Uncharted 3's u3-ps3-values.bin (the import's recipe step
// ps3-values, made anew when the net script module changes) is put there when it differs, as the launcher does before
// the game starts; the U3 helper reads it again after the sync (v7.313).
void set_game_data_dir(const std::string &dir);

// Uncharted 2 (runtime_level_table_u2.cpp): the updater when the image holds every byte it relies on, else null.
RegistryUpdater u2_level_table(unsigned char *image, uint64_t size);
// a package of a new entry as the game's boot reader stores it (name after its rules; package-ts: a texture dictionary)
struct U2Package {
    std::string name;
    bool texture_dictionary;
};
// the package lines of an entry as the boot reader reads them, and with actors its actor lines (none when actor_lines
// is off, as the boot reader skips them then); false (why): a line the updater does not take (an actor line without
// actors)
bool u2_level_lines(const LevelEntry &entry, bool texture_streaming, std::vector<U2Package> &out, std::string &why,
                    std::vector<std::string> *actors = nullptr, bool actor_lines = true);
// the bytes u2_level_table checks, each address with its bytes (for the stand-in image test)
void u2_level_table_sites(void (*each)(uint64_t at, const unsigned char *bytes, size_t length));
// Uncharted 2's level registry room: the level table's entries (the boot reader takes one fewer) and the name cache's
// bytes. The game has 0x200 and 0xb400; u2_level_caps_install raises them to 0x400 and 0x20000 before the game starts
// (a server with many levels, art groups as actor lines), with memory from alloc_near (within 32-bit reach of the
// image's code). Not the Uncharted 2 image, no memory or UNCHARTED_U2_LEVEL_CAPS=0: nothing changes (why says so).
struct U2LevelCaps {
    uint32_t entries;
    uint32_t name_bytes;
};
U2LevelCaps u2_level_caps_install(unsigned char *image, uint64_t size, unsigned char *(*alloc_near)(size_t bytes),
                                  std::string &why);
U2LevelCaps u2_level_caps();
// the bytes u2_level_caps_install checks (before it changes some of them), for the stand-in image test
void u2_level_caps_sites(void (*each)(uint64_t at, const unsigned char *bytes, size_t length));
}  // namespace level_sync
#endif
#endif
