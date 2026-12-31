<p align="center">
  <img src="docs/UCMR_logo.jpg" width="420" alt="UC:R, Uncharted Reloaded">
</p>

<p align="center">
  <a href="https://recomplauncher.com/game/uncharted-the-nathan-drake-collection-pc-port-2">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-dark.svg">
      <img src="https://recomplauncher.com/assets/press/launcher/badge-light.svg" alt="Get it on RecompLauncher">
    </picture>
  </a>
</p>
<p align="center">
  <a href="../../releases/latest/download/UCMR_windows_x64.zip"><img src="https://img.shields.io/badge/%E2%AC%87%20DOWNLOAD-%20Windows (x64)-118a06?style=for-the-badge"></a>
  &nbsp;
  <a href="../../releases/latest/download/UCMR_linux_x64.tar.gz"><img src="https://img.shields.io/badge/%E2%AC%87%20DOWNLOAD-%20Linux (x64)-118a06?style=for-the-badge"></a>
  &nbsp;
  <a href="../../releases/latest/download/UCMR_macos_x64.dmg"><img src="https://img.shields.io/badge/%E2%AC%87%20DOWNLOAD-%20macOS (x64)%20-118a06?style=for-the-badge"></a>
  <br>
  <a href="../../releases/latest/download/UCMR_windows_arm64.zip"><img src="https://img.shields.io/badge/%E2%AC%87%20DOWNLOAD-%20Windows (arm64)-771ca6?style=for-the-badge"></a>
  &nbsp;
  <a href="../../releases/latest/download/UCMR_linux_arm64.tar.gz"><img src="https://img.shields.io/badge/%E2%AC%87%20DOWNLOAD-%20Linux (arm64)-771ca6?style=for-the-badge"></a>
  &nbsp;
  <a href="../../releases/latest/download/UCMR_macos_arm64.dmg"><img src="https://img.shields.io/badge/%E2%AC%87%20DOWNLOAD-%20macOS (arm64)%20-771ca6?style=for-the-badge"></a>
  <br>
  &nbsp;
  <a href="https://discord.gg/yKWBZax23y"><img src="https://img.shields.io/badge/JOIN-DISCORD-5865F2?style=for-the-badge&logo=discord&logoColor=white"></a>
</p>

<h1 align="center">🎮 CROSSPLAY IS HERE: PC ⇄ PS3</h1>
<p align="center">
  <a href="#crossplay-pc-and-ps3-together"><img src="https://img.shields.io/badge/WINDOWS-%E2%9C%94-118a06?style=for-the-badge"></a>
  <a href="#crossplay-pc-and-ps3-together"><img src="https://img.shields.io/badge/LINUX-%E2%9C%94-118a06?style=for-the-badge"></a>
  <a href="#crossplay-pc-and-ps3-together"><img src="https://img.shields.io/badge/MACOS-%E2%9C%94-118a06?style=for-the-badge"></a>
  &nbsp;<b>⇄</b>&nbsp;
  <a href="#crossplay-pc-and-ps3-together"><img src="https://img.shields.io/badge/PS3%20CONSOLE-%E2%9C%94-0070d1?style=for-the-badge&logo=playstation3&logoColor=white"></a>
  <a href="#crossplay-pc-and-ps3-together"><img src="https://img.shields.io/badge/RPCS3-%E2%9C%94-0070d1?style=for-the-badge"></a>
</p>
<p align="center">
  <b>Uncharted multiplayer now supports crossplay between every PC platform and the PS3.</b><br>
  Windows, Linux and macOS players share matches with PS3 players, on a real console or in RPCS3.
</p>

A free, **NON-COMMERCIAL** fan project that aims to run PS4 *Uncharted: The Nathan Drake Collection* natively on Windows & Linux and macOS, using your own copy. Includes *Drake's Fortune*, *Among Thieves* and *Drake's Deception*, plus **Among Thieves & Drake's Deception multiplayer restoration**.

The games' x86-64 code runs directly on your PC, with a runtime for PS4 system libraries and a Vulkan renderer.

> **No game files included. Legally obtained copies required.** Not affiliated with or endorsed by Sony Interactive Entertainment, Naughty Dog or Bluepoint Games.

## Requirements

| System | Download | You need | Status |
|---|---|---|---|
| **Windows** | Windows (x64) | Windows 10 or 11, 64-bit | Supported |
| **Linux** | Linux (x64) | glibc 2.35 or newer (Ubuntu 22.04, Debian 12 or newer) | Supported |
| **Mac, Apple silicon** | macOS (arm64) or (x64) | macOS 15 or newer, with Rosetta 2 | Preview: played on M1 Max and M5 Pro |
| **Mac, Intel** | macOS (x64) | macOS 13.3 or newer | Preview, untested |
| **Windows on Arm** | Windows (arm64) | Windows 11 24H2 or newer | Preview, untested |
| **Linux on Arm** | Linux (arm64) | glibc 2.39 or newer, with [FEX-Emu](https://fex-emu.com/) or [box64](https://github.com/ptitSeb/box64) | Preview, untested |

- **Game:** Your own dumped PS4 Collection, as a folder or as a package (`.pkg`) made from the dump; update **1.02** recommended.
- **CPU (x64 PCs):** Any with AVX (Intel Core 2nd generation or AMD FX, 2011 or newer). Recommended: Intel Core 4th generation (Haswell) or newer, or any AMD Ryzen; older ones run a little slower.
- **Graphics:** NVIDIA, AMD or Intel GPU with Vulkan 1.3 and a current driver. On a Mac: any with Metal, nothing to install.
- **RAM:** About 6 GB free; 16 GB installed recommended.
- **On Arm:** The game runtime stays x86-64 and your system translates it.

Four CPU cores can hold 60 FPS in Drake's Fortune and Uncharted 3. On Ryzen 7000/9000 integrated Radeon graphics, use **Low**: tested performance is 24–39 FPS at 720p. An Apple M5 Pro holds 60 FPS in all three games.

## Singleplayer

**Status:** All three games play, with working menus, game switching, saves, audio, cutscenes and controllers. Uncharted 2 and 3 have been played at up to 4K and above 60 FPS on fast GPUs; Uncharted 3 has had less testing.

**Install:**

1. Download the UCMR Launcher from **[releases](../../releases/)** and extract it.
2. Open **UCMR_Launcher** and select your dumped game folder. If your dump is a package (`.pkg`), press **Install from PKG** instead: the launcher unpacks it and uses that folder. Update 1.02 has the same button, in step 1 of a Multiplayer tab.
3. Choose a game and preset, then press **PLAY**. First launch compiles shaders, so loading and stutter are expected.

- **In-game menu:** `Insert` or `R3 + L2` (configurable in the launcher settings). **Settings** are saved separately for each game; **saves and logs** are in `analysis` beside the launcher.
- **Updates:** Use **UPDATE TO x.y.z** in the launcher. It checks SHA-256, preserves saves, settings and shader caches, and rolls back if an update fails. Installed through [RecompLauncher](https://recomplauncher.com/game/uncharted-the-nathan-drake-collection-pc-port-2), UCMR is updated there instead ([details](docs/RECOMPLAUNCHER.md)).
- **More help:** [Controls and PC setup](tools/README-Windows.txt).

## Multiplayer (beta)

**Status:** Around 90% ported for both U2 and U3: competitive, co-op and LAN party modes are restored. Our [**progress**](/docs/DEVELOPMENT_PLAN.md) page has the long-term plan: crossplay by introducing All PCs (Windows, Linux, macOS), PS3, PS4 and PS5 together. **Crossplay between PS3 and every PC platform is ALREADY available: see below!**

### Crossplay: PC and PS3 together

> [!IMPORTANT]
> **PC players (Windows, Linux, macOS) and PS3 players now play in the same matches**, over the Reloaded server.

- **On PC:** the multiplayer import below is all you need.
- **On a PS3 or in RPCS3:** open the **MULTIPLAYER** tab's **Crossplay** section and choose your game ID under *Your PS3 release* (for example BCES-00509, printed on the disc and its case) and press **MAKE** under *PS3 package maker*. The launcher downloads that release's update from Sony and builds a package from it that signs in to RPCN instead of PlayStation Network; no copy of the game is needed on the PC. The list holds the disc, Game of the Year and free-to-play releases; one marked *own copy* (the Uncharted 2 Game of the Year releases, for example) has no update on Sony's server, so its package is made from your own PS3 copy. Install it on your console (PS3HEN or custom firmware) or in RPCS3, press **R2** in the game's main menu to open the RPCN page, and sign in with your RPCN account.
- **Status:** an Uncharted 3 match between a real PS3 and the PC version has been played. Uncharted 2's PS3 package is still being tested on a console.

**Install:** 

1. Open the **MULTIPLAYER** tab. Its first step is Update **1.02** (the campaigns play without it). 
2. Follow the remaining steps.
3. Press **IMPORT** and follow the progress log: it takes about 5 minutes depending on the drive (SSD or HDD) and resumes if the launcher is closed. Map and character conversions are still being completed; failed steps appear in the log. The import needs your own copies of:

- **PS4 Collection** **1.02**, **PS3 Uncharted 3** update **1.19** and **PS3 Uncharted 2** update **1.09** (BASE) or **1.10** (GOTY), each from any region.
- **PS3 data:** Your own game folder (disc dump or your store copy), your disc image (`.iso`), or a package of your copy with its RAP licence. The **DLC files** step is optional: RPCS3's `dev_hdd0/game` folder, or a DLC package with its RAP licence, adds the DLC map packs you own (the game folder is looked at first). When you press **Import**, the launcher uses what your game folder already holds (an `EBOOT.elf`, the installed update or the update's `.pkg`); only what is missing is downloaded: the game's free update, from Sony's PS3 update server. Everything it installs or prepares goes into `U3 Data` / `U2 Data` beside the `U3 Multiplayer` / `U2 Multiplayer` folder you chose.
- **Executable:** The import reads your copy's Uncharted 2 (1.09 or 1.10) and Uncharted 3 (1.19) `EBOOT`. The launcher prepares it on your PC, a store copy's only with its own RAP licence (found in RPCS3's `dev_hdd0/home/<user>/exdata`). The keys are read from RPCS3's public key files, downloaded from RPCS3's repository and checked by their SHA-256. An `EBOOT.elf` you made yourself with RPCS3 is used as it is when it is in your game folder.
- **Storage:** About **10 GB free**.

## Legal status

- **No game content distributed:** The repository and releases contain no game files, game code or game-derived data. The importer uses local files only; the only game files the launcher downloads are the games' free PS3 updates, from Sony's own update server, checked against the SHA-1 Sony lists for them.
- **Your copies, local processing:** You need a legally obtained PS4 copy and, for multiplayer, PS3 copies. Converted files and patched game images are generated directly on your own PC and never shared by the project.
- **No piracy, no licence bypass:** The project does not obtain, share or unlock games, and gives no access to a game you have not legally obtained. Everything works on your own copies. A store copy is used, and a store package (game or DLC) installed, only with that copy's own RAP licence, which you supply and the launcher checks before it writes anything: a package whose licence does not match is refused. The only packages installed without a licence are the games' own free updates, which Sony publishes without one.
- **Local processing, for interoperability only:** To let your own PS3 copy work together with your own PS4 copy, the launcher reads that copy's executable and packages on your PC, as RPCS3 does. No keys are part of this project: they are read from RPCS3's public key files, downloaded from RPCS3's repository and checked by SHA-256. The files it makes stay on your PC and are never uploaded or shared.
- **Restoration code:** Multiplayer code was written from scratch to reproduce PS3 behaviour. Apart from short instruction patterns used to locate and verify patches, it contains no code from either game.
- **No bundled game keys or secrets:** Online-profile values are read locally from your own PS3 executable and placed only in your locally built game image. They never leave your PC.
- **PS4 packages:** **Install from PKG** opens only packages made from a dump (fake packages, FPKG). It is done by [orbis](https://github.com/Antti/orbis), a separate program with its own published key for such packages. A package as the PlayStation Store ships it stays locked to the console, and nothing here gets around that.
- **Online service:** The Reloaded community server (the launcher uses no other one), with no connection to PlayStation Network, which no longer hosts these games' multiplayer.
- **No affiliation:** Not endorsed or supported by Sony Interactive Entertainment, Naughty Dog, Bluepoint Games or their affiliates. *Uncharted* belongs to Sony Interactive Entertainment LLC; PlayStation, PS3, PS4 and PlayStation logos are trademarks of Sony Interactive Entertainment Inc. Game content and other trademarks belong to their owners and are used only for identification.
- **Free and open source:** No donations, sales or ads. GPL v2 or later source is included for everything covered by that license. Provided “as is”, without warranty. See the license details below for separate packaged components.
- **Rights holders:** [Open an issue](../../issues) with any concern; it will be reviewed promptly!

## Contributing

A small number of regular contributors are welcome through fork-based pull requests. Official builds and releases come from the maintainer only (they need the maintainer key); without the key everything still builds as an unofficial test build, so you can test a change before sending it. Every release file is also signed (`<file>.sig`, `tools/update_signing/`), and the launcher installs an update only when its signature checks out, so a file that did not come from UCMR's release build is never installed.

**In scope:** Game-breaking glitches (crashes, freezes, soft-locks, broken audio or controls) and visual issues (colours, textures, geometry, effects or HUD).

**Out of scope:**

- Online play, RPCN and matchmaking, which are maintained privately.
- Build and release setup: `.github/workflows/`, `tools/release.sh`, `tools/VERSION`, launcher self-updates and `u3mp/patcher/maintainer/`.
- Game files in any form. Fixes must be code or recipes that run on the player's PC.

Comment on an issue and wait for a reply before starting. Submit one small fix per branch, rebased on `main`, with the problem, reproduction steps, changes and test results. The maintainer reviews, tests and merges. If you are interested in contributing, please follow [CONTRIBUTING.md](CONTRIBUTING.md); all pull requests are GPL v2 or later. And thank you in advance! ❤️

## Credits and license

- [**Johnny**](https://github.com/fidalgojoao): launcher, Uncharted 2 and 3 multiplayer restoration, pak tools.
- [**Tha14**](https://github.com/Tha14): launcher, Uncharted 2 and 3 multiplayer.
- [**33martyr**](https://github.com/33martyr): Uncharted 3 multiplayer map and character visual fixes.
- [**Facusch01**](https://github.com/Facusch01): Uncharted 3 co-op fixes.
- [**Eska**](https://github.com/eskatore): macOS build fixes, and the Mac performance work: testing, GPU traces and the analysis that found the cause of the low frame rate on Apple silicon.
- [**BilalReloaded**](https://github.com/bc160201983) and [**FelipePrado0**](https://github.com/FelipePrado0): the [original runtime](https://github.com/FelipePrado0/gow3_pc) and the [shadPS4](https://github.com/shadps4-emu/shadPS4) video core. Both have already been rewritten in new C++ code.
- **Online:** [RPCN](https://github.com/RipleyTom/rpcn) by RipleyTom and [RPCS3](https://github.com/RPCS3/rpcs3); this project is independent and not endorsed by either.
- **PS4 package install:** [orbis](https://github.com/Antti/orbis) (Apache 2.0 or MIT), an independent reimplementation of the PS4 package format in Rust, written by [videobitva](https://github.com/videobitva/orbis) and maintained by [Antti](https://github.com/Antti), unpacks the game and update 1.02 from your own dump packages. Thanks to both; orbis is independent of this project.
- **PS3 install:** the launcher's PS3 package install, RAP licences, EBOOT reading and DLC licence check follow [RPCS3](https://github.com/RPCS3/rpcs3) (GPL v2), and its keys come from RPCS3's own key files, downloaded from RPCS3's repository. Thanks to the RPCS3 team; this project is independent and not endorsed by RPCS3.
- **The Last of Us Remastered:** what the game expects from the PS4's system functions follows [ravencaio's tlou-remastered-pc](https://github.com/ravencaio/tlou-remastered-pc) (GPL v2 or later).
- **Anti-aliasing:** camera motion follows [SuperMedo's Uncharted port](https://github.com/Supermedo/uncharted_pc) (GPL v2).
- **DLSS / DLAA:** NVIDIA DLSS SDK 310.9.16; bridge adapted from [IFreemz](https://github.com/IFreemz/shadPS4-Bloodborne-DLSS-FSR) (MIT). NVIDIA, RTX and DLSS are NVIDIA trademarks.
- **Libraries:** FSR, imgui, magic_enum, miniz, xbyak, LibAtrac9, FFmpeg, SDL3, Qt 6 (LGPL v3), Python, Pillow, NumPy, Opus, BearSSL.
- **License:** GNU GPL v2 or later ([LICENSE](gow3_pc/LICENSE)). The online components and the multiplayer helper are separate works outside the GPL: building this source alone gives no online play.

**Reusing:** keep the notices, publish your source under the same license, and link to [this project](https://github.com/UC-Reloaded/UCMR).
