# RecompLauncher

[RecompLauncher](https://recomplauncher.com) installs and updates UCMR from this repository's GitHub releases. It
reads [`recomplauncher.json`](../recomplauncher.json) (schema: <https://recomplauncher.com/schema/recomplauncher.json>,
guide: RecompLauncher's `docs/DEVELOPERS.md`), which the package scripts put at the top of `UCMR_windows.zip` and
`UCMR_linux.tar.gz`. A file that does not fit the schema is skipped whole, so check it against the schema (or with
RecompLauncher's Developer tools: Settings, Developers, "Add a build") after every change.

What the file tells RecompLauncher:

- **Easy Setup (`inputs`):** the player picks the PS4 game's folder once (the folder with `eboot.bin`). RecompLauncher
  writes it into `launcher.json` as `game_dir` on every start (`config.game_path`), so UCMR's launcher uses it. Update
  1.02 is found beside it as before (`<folder>-patch`), or set in UCMR's launcher.
- **Checks the player's copy (`inputs[].check`):** the folder must have `eboot.bin` and one of the Collection's title IDs
  in `sce_sys/param.sfo`: CUSA02320, CUSA02343, CUSA02344 or CUSA02826. Another ID is refused with a plain reason, so a
  newly found region has to be added here.
- **Setup Step (`prepare`):** `launcher/native/game_starter --check-game-files <folder>` compares the folder with the
  Collection's file list (`tools/game_files_102.json.gz`, the launcher's "Check game files"; `gamefiles.cpp`). It
  prints RecompLauncher's `progress` lines and the verdict last, exits 1 when files are missing or the wrong size (the
  incomplete dumps of #247 / #296), and leaves `analysis/game-files-checked.txt` (`prepare.done`) when the copy is
  complete.
- **Settings in the launcher (`config`, `settings`):** RecompLauncher's settings screen shows texture filtering, depth of
  field, cutscene stretch, Uncharted 3 exposure, speakers, the torch, the unlocks, the experimental shadows and
  textures (under its advanced options) and the performance log. It writes them into `launcher.json` with the same
  keys and values as UCMR's own launcher (JSON values: `"true"`, `"\"16\""`).
- **Save backups (`saves`):** `analysis/uncharted-user/savedata` (all save profiles).
- **Folders and actions:** saves and logs (`analysis`, each game's `boot.log`).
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
