// native.h - uncharted_native.dll: the launcher's own native code (C++, this project's work), called from Python with
// ctypes. One function per feature; text in and out is UTF-8, one record per line, fields separated by tabs.
// A function that fills `out` returns 0 when it fits, or -needed (buffer size in bytes) to be called again.
#pragma once

#include <wchar.h>

#ifdef _WIN32
#define UN_API __declspec(dllexport)
#else
#define UN_API __attribute__((visibility("default")))
#endif
#define UN_VERSION 1

/* Paths passed in: UTF-16 (wchar_t) on Windows, as the API always was; UTF-8 (char) on Linux. */
#ifdef _WIN32
typedef wchar_t un_path_char;
#else
typedef char un_path_char;
#endif

#define UN_ERR_NO_STEAM 1   /* no Steam account folder on this PC */
#define UN_ERR_BAD_FILE 2   /* a shortcuts.vdf that can't be read: out = "<file>: <reason>"; nothing was written */
#define UN_ERR_OS 3         /* a file couldn't be written: out = the reason */

/* Linux: the app ID of the game's window (SDL_APP_ID) and the name of its .desktop file (shortcuts.cpp game_entry) */
#define GAME_APP_ID "io.github.uc_resurrected.UCMR.Game"

#ifdef __cplusplus
extern "C" {
#endif

UN_API int un_version(void);

/* The update installer (apply.cpp; game_starter --apply-update calls it): argv[0] = the full path of the staged
 * tools/apply_update, then its arguments (--root, --wait-pid, --no-restart, --quiet), UTF-8. Returns the exit code. */
UN_API int un_apply_update(int argc, const char *const *argv);

/* Steam ("Add to Steam": TOOLS, actions.cpp add_to_steam) */
UN_API int un_steam_running(void);
/* request lines: root\t<port folder>, starter\t<UCMR_Launcher.exe>, python\t<python.exe>, script\t<launcher script>,
 * per_game, game\t<key>\t<name> (one per game). out lines: <name>\t<exe>\t<start folder>\t<options> */
UN_API int un_steam_targets(const char *request, char *out, int cap);
/* request lines: target\t<name>\t<exe>\t<start>\t<options>, name\t<a name of ours>, icon\t<file>, game_dir\t<folder>,
 * account\t<userdata\id folder>\t<name> (optional: these accounts instead of every one found).
 * out lines: account\t<folder>\t<name>\t<shortcuts.vdf>\t<backup or empty>\t<added>\t<updated>\t<removed>\t<pictures>\t<ids> */
UN_API int un_steam_add(const char *request, char *out, int cap);
UN_API int un_steam_roundtrip(const char *path);

/* Freeze reports (the game starter's hang watchdog, tools/hang_report.py).
 * un_thread_report out: text lines, threads grouped by identical stacks (native frames as module+offset, game-code
 * frames as offsets from guest_base). un_minidump: 1 written, 0 failed. */
UN_API int un_thread_report(unsigned long pid, unsigned long long guest_base, unsigned long long guest_size, char *out,
                            int cap);
UN_API int un_minidump(unsigned long pid, const un_path_char *path);
/* Freeze watchdog (hang.cpp): a thread that watches the game's log for its Frame stats lines; none for `seconds` while
 * the game runs writes hang-<time>.txt beside the log (and a minidump in dumps, in the source tree or with
 * UNCHARTED_HANG_DUMP=1). un_hang_watchdog: its id, 0 not started. un_hang_reports out: the reports so far. */
UN_API int un_hang_watchdog(unsigned long pid, const un_path_char *log, const un_path_char *dumps, int seconds, const un_path_char *root);
UN_API int un_hang_reports(int id, char *out, int cap);

/* Resource tracking for long sessions (leaks): a background thread writes <folder>\memory-<time>.csv every `seconds`
 * until the game ends; the newest 10 such files stay. out: the file's path. 0 started, 1 not started. */
UN_API int un_memory_monitor(unsigned long pid, const un_path_char *folder, double seconds, char *out, int cap);

/* Settings core (config.cpp): tables, and the per-game runtime settings file <user_dir>\probe-<game>.ini.
 * un_settings_table name: "ini_defaults" (key\tvalue), "fps_limits" (value\tlabel), "presets"
 *   (name\ttitle\tsummary\tdetail\tresolution\tupscale\tkey=value;...).
 * un_ini_read out: key\tvalue lines (defaults, then the file's keys). un_ini_write updates: key\tvalue lines; 0 ok. */
UN_API int un_settings_table(const char *name, char *out, int cap);
UN_API int un_ini_read(const un_path_char *user_dir, const char *game, char *out, int cap);
UN_API int un_ini_write(const un_path_char *user_dir, const char *game, const char *updates);
/* The launcher's settings file (launcher.json): read with its defaults, the Wine merge with the prefix's own file and
 * the version migrations (which also update the runtime settings files); out: the settings as JSON.
 * un_config_write: writes the JSON given (any layout) in the file's layout, safely; 0 ok, 1 not written, 2 bad JSON. */
UN_API int un_config_read(const un_path_char *config_file, const un_path_char *prefix_file, const un_path_char *user_dir, int wine,
                          char *out, int cap);
UN_API int un_config_write(const un_path_char *config_file, const char *config_json);

/* Game detection and system helpers (system.cpp). un_system_tables: GAMES, LANGUAGES, CHEATS as JSON.
 * un_system what: unix_path, windows_path, shared_config, slow_drive, is_game_dir, update_dir, app_version, voices,
 * launcher_version, recipe_version, u3mp_release, desktop, u3mp_default_data and u2mp_default_data (arg = launcher
 * folder), sfo (param.sfo as JSON), starter_version and find_update (the game starter: update path, then a message); 0 ok ("" = none), 1 unknown what,
 * 2 no answer (app_version: no readable APP_VER; an empty one is ""). */
UN_API int un_system_tables(char *out, int cap);
UN_API int un_wine(void);
UN_API int un_system(const char *what, const un_path_char *arg, char *out, int cap);
UN_API int un_pid_alive(unsigned long pid, const char *program);   /* program: "u3import" (see system.cpp) */

/* Controllers through SDL3 (gamepads.cpp). un_pad_init: loads SDL3 once (root: the launcher's folder); 1 when
 * controllers can be read. un_pad_state out: the number of controllers, the first one's style (playstation, xbox or
 * empty) and the buttons held (space-separated), one per line. un_pad_nav (the window's menu navigation): the held
 * buttons of all pads as bits by SDL button index (21 / 22: left / right trigger) and the left stick; returns the
 * pad count, -1 without SDL. */
UN_API int un_pad_init(const un_path_char *root);
UN_API int un_pad_state(char *out, int cap);
UN_API int un_pad_nav(unsigned *buttons, int *lx, int *ly);

/* The game starter's settings from its environment (starter.cpp). what: hardware_threads, job_sleep (arg: executable;
 * 1/0), job_workers, u3_exposure, instance_suffix, u3mp_image (arg: executable; a message line, then JSON). */
UN_API int un_starter(const char *what, const char *arg, char *out, int cap);
/* The runtime's environment (runtime_env.cpp): inputs and result as JSON (see the file); 0 ok, 1 failed (out: why).
 * It writes the player's files as the game starter did (probe-pad.txt, upscaler=off, capture folders): call it once,
 * with room for the result. */
UN_API int un_runtime_env(const char *inputs_json, char *out, int cap);
/* The game starter's files (starter_files.cpp): game_executable [root], user_dir [root, suffix], boot_view [root, game,
 * update], window_icon [root, game]; args as a JSON array. 0 ok, 1 failed (out: why), 2 unknown what. */
UN_API int un_starter_files(const char *what, const char *args_json, char *out, int cap);
/* The code patches (patch_tables.cpp) for an executable and the current settings: un_image_patches out: the list as JSON
 * (as un_apply_patches takes it); un_apply_image_patches applies them to the linked image (as un_apply_patches).
 * 1: a setting is not valid (out: why). */
UN_API int un_image_patches(const char *executable, char *out, int cap);
UN_API int un_apply_image_patches(const un_path_char *image, const char *executable, char *out, int cap);
/* The Uncharted 3 multiplayer menu patches (patch_tables.cpp mp_image_patches) for the multiplayer image, which the
 * patches above skip; 0 also when none apply to the executable. */
UN_API int un_apply_mp_image_patches(const un_path_char *image, const char *executable, char *out, int cap);
/* The game's preparation (prepare.cpp, gow3_pc/scripts/prepare.py): boot.bin, eboot.elf, entry.bin and analysis.json in
 * out_dir from the game folder's executable. out: the lines prepare.py prints; 1 failed (out: why). */
UN_API int un_prepare(const un_path_char *game, const un_path_char *out_dir, const char *executable, char *out, int cap);

/* The game starter's code patches (patcher.cpp). un_apply_patches: the patch list as JSON (tools/game_patcher.py);
 * out: the log; 0 applied and written, 1 not written (last line: why), negative: out too small (nothing written).
 * un_pattern_find out: match offsets without overlaps (at most limit; 0 all), one per line; 1 unreadable. */
UN_API int un_apply_patches(const un_path_char *image, const char *patches_json, char *out, int cap);
UN_API int un_pattern_find(const un_path_char *file, const char *pattern, int limit, char *out, int cap);
/* un_resolution_patch: the render resolution in the linked image `data` (in place, only when it worked); extra_mib:
 * how much the memory areas grew. 0 patched, 1 the code is not as expected, 2 too large (out's last line: why). */
/* un_render_resolution: the render size that fits of the size chosen and smaller ones, patched into the image at
 * `image`; out: "<w> <h> <extra MiB>", then the log lines. 0 ok, 1 not as expected (last line: why). */
UN_API int un_render_resolution(const un_path_char *image, const char *executable, int width, int height, int multiplayer,
                                char *out, int cap);
UN_API int un_resolution_patch(unsigned char *data, unsigned long long size, int width, int height, int move,
                               long long *extra_mib, char *out, int cap);

/* The launcher's pages built natively (pages.cpp): un_page gives a page's tree (JSON array) for the settings
 * (launcher.json), un_page_act what a click on its control changes ({"config": {...}}). 2: not a native page. */
UN_API int un_page(const char *name, const char *config_json, char *out, int cap);
UN_API int un_page_act(const char *name, const char *id, const char *kind, const char *value_json,
                       const char *config_json, char *out, int cap);

#ifdef __cplusplus
}
#endif
