# RecompLauncher

[RecompLauncher](https://recomplauncher.com) installs and updates UCMR from this repository's GitHub releases. It
reads [`recomplauncher.json`](../recomplauncher.json) (schema: <https://recomplauncher.com/schema/recomplauncher.json>,
guide: RecompLauncher's `docs/DEVELOPERS.md`), which the package scripts put at the top of `UCMR_windows.zip` and
`UCMR_linux.tar.gz`. A file that does not fit the schema is skipped whole, so check it against the schema (or with
RecompLauncher's Developer tools: Settings, Developers, "Add a build") after every change.

What the file tells RecompLauncher:

- **Easy Setup (`inputs`):** the player picks the PS4 game's folder once (the folder with `eboot.bin`): the Collection's
  for the Uncharted tiles, The Last of Us Remastered's for its own tile. Each tile names the inputs it needs, so a player
  with only one of the two games is never asked for the other. RecompLauncher hands the picked folders over as arguments
  (`--game-dir=`, `--tlou-dir=`, `--tlou-update-dir=`); UCMR's launcher takes a folder only when it holds that game, and
  keeps it in `launcher.json`. An input that was not picked leaves its argument out. The Collection's update 1.02 is
  copied into `update` (`into`); The Last of Us' update 1.11 is used from where it is.
- **Checks the player's copy (`inputs[].check`):** the folder must have `eboot.bin` and one of the game's title IDs in
  `sce_sys/param.sfo`: CUSA02320, CUSA02343, CUSA02344 or CUSA02826 for the Collection; CUSA00552, CUSA00554, CUSA00556 or
  CUSA00557 for The Last of Us Remastered. Another ID is refused with a plain reason, so a newly found region has to be
  added here.
- **Setup Step (`prepare`):** `launcher/native/game_starter --check-game-files [<Collection folder>] [--tlou=<folder>]
  [--tlou-update=<folder>]` checks the folders that were picked. The Collection is compared with its file list
  (`tools/game_files_102.json.gz`, the launcher's "Check game files"; `gamefiles.cpp`); for The Last of Us the program and
  the version of the game and of the update are checked (there is no file list for it). It prints RecompLauncher's
  `progress` lines and the verdict last, exits 1 when files are missing, empty or unreadable (the incomplete dumps of
  issues 247 and 296), and leaves `analysis/game-files-checked.txt` (`prepare.done`) when all is complete.
- **One entry per game (`games`):** Uncharted 1, 2 and 3 and The Last of Us Remastered each have their own tile, and Play
  goes straight into the game (`"opens": "game"`): the launcher is started with `--play u1`, `u2`, `u3` or `tlou`, whose
  window stays hidden unless it has to ask something. UCMR's own launcher window (multiplayer import, resolution,
  upscaling, servers) is started from the install folder: the action "Open the UCMR folder". When Easy Setup was skipped,
  RecompLauncher leaves the arguments out, and Play opens that window.
- **Settings in the launcher (`config`, `settings`):** RecompLauncher's settings screen shows texture filtering, depth of
  field, cutscene stretch, Uncharted 3 exposure, speakers, the torch, the unlocks, the experimental shadows and
  textures (under its advanced options) and the performance log. It writes them into `launcher.json` with the same
  keys and values as UCMR's own launcher (JSON values: `"true"`, `"\"16\""`).
- **Save backups (`saves`):** `analysis/uncharted-user/savedata` (all save profiles); The Last of Us' tile has its own,
  `analysis/uncharted-user/tlou/savedata`.
- **Folders and actions:** the install folder (for UCMR's own launcher window), saves and logs (`analysis`, each game's `boot.log`).
- **System:** 64-bit Windows 10 or newer, or Linux with glibc 2.35, with Vulkan 1.3; macOS 13.3 or newer.
- **Mods:** not used. RecompLauncher's Mods tab takes mods from Thunderstore or GameBanana for the mod loaders it knows
  (`nrm`, `otr`, `hmm`); UCMR has no mod loader of its own.

When RecompLauncher starts the launcher or the setup step it sets `RECOMPLAUNCHER=1`. The launcher then skips its own
update check (`launcher-qt/native/updater.cpp`, `updates.cpp`), because RecompLauncher installs new releases itself.
Started any other way, nothing changes.

`launcher.json` sits in the install folder on Windows and with the Linux tar.gz. The macOS app and the AppImage keep it
elsewhere (`~/Library/Application Support/UCMR`, `~/.local/share/UCMR`), and the macOS zip carries the file inside
`UCMR.app`, so RecompLauncher's setup and settings currently reach the Windows and tar.gz packages.

Releases carry each package under its x64 name only (`UCMR_windows_x64.zip`, `UCMR_linux_x64.tar.gz`,
`UCMR_linux_x64.AppImage`, `UCMR_macos_x64.dmg` / `.zip`, which also gives RecompLauncher the processor word), and the
arm64 packages beside them (`UCMR_windows_arm64.zip`, `UCMR_linux_arm64.tar.gz`, `UCMR_linux_arm64.AppImage`,
`UCMR_macos_arm64.dmg` / `.zip`; their game runtime stays x86-64 and the system translates it). A launcher on an arm64
machine looks for the arm64 name first, then the x64 names (`updater.cpp`).
Launchers before 0.10.182 look only for the names before (`UCMR_windows.zip`, ...) and skip releases without them:
they update to 0.10.182, the bridge release that carries both names, and its launcher then takes the x64 names.

## Achievements (Recomp Achievements)

RecompLauncher's achievements are the games' own trophies. RecompLauncher starts the release with `RL_SESSION` set
to a channel (a named pipe on Windows, a Unix socket on Linux and macOS); the launcher passes it on to the game, and
the runtime (`gow3_pc/src/runtime_achievements.cpp`) reports every trophy there as a `native` message: the ones
already earned first (marked `earlier`), then each new one as it is earned. While RecompLauncher shows its toasts
(`quiet`), the runtime shows no trophy popup of its own; the in-game Trophies tab still updates.

One list covers the three Uncharted games: an achievement's id is the game's trophy list number times 100 plus the trophy id
(Uncharted 1: 101-153, Uncharted 2: 201-252, Uncharted 3: 301-358). The platinums are left out (finishing the list
is Mastered). The list RecompLauncher hosts is `docs/recomp-achievements.json`: paste it in the developer hub under
Achievements after changing it. Points: bronze 5, silver 10, gold 25. Each game's "Charted! - Easy" (earned on any
difficulty) is a `progression` achievement, Uncharted 3's the `win`, so the release is Beaten when all three games
are finished. Trophy ids follow the PS4 lists' order (the 8 trophies a game update added come last), checked against
the pictures in the game's trophy packs; the names come from the public trophy lists, since the packs keep theirs
encrypted.

The Last of Us Remastered's list (401-449, its trophy id plus 400) is in its own entry of `recomplauncher.json`, because
in a release with several games each game's `achievements` belong to its entry. Its platinum is left out too. "No Matter
What - Easy" is the `win`; the Left Behind, Factions map and Grounded trophies are `bonus`. An id must never change once
released. A list in that file is unlocked by event names, so the runtime reports these trophies as `event` messages
(`tlou_401` ...), not as `native` ones.

The list says `"console": "ps3"`: the hub takes no `ps4` (PS3 trophy lists have the same form), and the runtime says
the same in its hello.
