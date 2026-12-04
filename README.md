![UCMR AI Generated Picture](docs/UCMR_AI_generated.png)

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
  <a href="https://discord.com/invite/T545xWcpSw"><img src="https://img.shields.io/badge/JOIN-DISCORD-5865F2?style=for-the-badge&logo=discord&logoColor=white"></a>
</p>

A free, **NON-COMMERCIAL** fan project that aims to run PS4 *Uncharted: The Nathan Drake Collection* natively on Windows & Linux (and, as a preview, macOS), using your own copy. Includes *Drake's Fortune*, *Among Thieves* and *Drake's Deception*, plus **Among Thieves & Drake's Deception multiplayer restoration**.

The games' x86-64 code runs directly on your PC, with a runtime for PS4 system libraries and a Vulkan renderer.

> **No game files included. Legally obtained copies required.** Not affiliated with or endorsed by Sony Interactive Entertainment, Naughty Dog or Bluepoint Games.

## Status

- **Singleplayer:** All three games play, with working menus, game switching, saves, audio, cutscenes and controllers. Uncharted 2 and 3 have been played at up to 4K and above 60 FPS on fast GPUs; Uncharted 3 has had less testing.
[Releases](../../releases)
- **Multiplayer:** Beta version, around 90% ported for both U2 and U3! See the [**progress**](/docs/DEVELOPMENT_PLAN.md) for our long-term development plan! We plan to add crossplay by introducing MacOS support, and also PS3, PS4 and PS5 (research being made about how to approach this the best way possible, while keeping it legal). You can also join our [**Discord server**](https://discord.com/invite/T545xWcpSw) to play with the community or report any issues!

## Requirements

- **OS:** Windows 10 or 11, 64-bit, and Linux. macOS 13.3 or newer as a preview (Intel, or Apple silicon through Rosetta 2 with macOS 15 or newer for the games); no game has been played on a Mac yet.
- **arm64 (preview):** arm64 packages for Windows on Arm, Linux on arm64 and Apple silicon. The launcher and tools are native arm64; the game runtime stays x86-64 (it runs the PS4's x86-64 code directly) and your system translates it: Windows 11 24H2 or newer, macOS 15 or newer with Rosetta 2, or Linux (glibc 2.39 or newer) with [FEX-Emu](https://fex-emu.com/) or [box64](https://github.com/ptitSeb/box64) installed. No game has been played on arm64 yet.
- **RAM:** About 6 GB free; 16 GB installed recommended.
- **CPU:** Intel Core 4th generation (Haswell) or newer, or any AMD Ryzen.
- **CPU features:** AVX, F16C, BMI1, MOVBE and LZCNT.
- **Graphics:** NVIDIA, AMD or Intel GPU with Vulkan 1.3 and current drivers.
- **Game:** Your own dumped PS4 Collection; update **1.02** recommended.

Four CPU cores can hold 60 FPS in Drake's Fortune and Uncharted 3. On Ryzen 7000/9000 integrated Radeon graphics, use **Low**: tested performance is 24–39 FPS at 720p.

## Install and update

1. Download **[Windows](../../releases/latest/download/UCMR_windows_x64.zip)**, **[Linux](../../releases/latest/download/UCMR_linux_x64.tar.gz)** or **[macOS](../../releases/latest/download/UCMR_macos_x64.dmg)** (preview: drag UCMR to Applications) from **[releases](../../releases/)** and extract it. On an arm64 machine, take the arm64 package (`UCMR_windows_arm64.zip`, `UCMR_linux_arm64.tar.gz`, `UCMR_macos_arm64.dmg`). On Linux you can take the single-file `UCMR_linux_x64.AppImage` instead: a downloaded AppImage is not allowed to run until you make it executable once (right-click, **Properties**, **Allow executing as program**, or `chmod +x UCMR_linux_x64.AppImage`). The `.zsync` files in a release are for AppImage update tools only; you don't need them.
2. Open **UCMR_Launcher** and select your dumped game folder.
3. Add update **1.02** through **SETUP → step 2**.
4. Choose a game and preset, then press **PLAY**. First launch compiles shaders, so loading and stutter are expected.

- **In-game menu:** `Insert` or `R3 + L2` (configurable in the launcher settings).
- **Settings:** Saved separately for each game.
- **Saves and logs:** In `analysis` beside the launcher.
- **Updates:** Use **UPDATE TO x.y.z** in the launcher. It checks SHA-256, preserves saves, settings and shader caches, and rolls back if an update fails.
- **RecompLauncher:** Installed through [RecompLauncher](https://recomplauncher.com/game/uncharted-the-nathan-drake-collection-pc-port-2), UCMR is updated there instead ([details](docs/RECOMPLAUNCHER.md)).

See [Controls and PC setup](tools/README-Windows.txt) for more help.

## Uncharted 2 & Uncharted 3 multiplayer (beta)

Competitive, co-op and LAN party modes are restored through the **MULTIPLAYER** tab. Import requires your own copies and:

- **PS4 Collection:** Version **1.00** or **1.02**, from any region.
- **PS3 Uncharted 3:** Update **1.19**, from any region.
- **PS3 Uncharted 2:** Update **1.09** or **1.10**, from any region.
- **PS3 data:** The game folder and RPCS3's `dev_hdd0/game` folder with those updates, the game data install and DLC map packs.
- **Executable:** Your decrypted Uncharted 2 `EBOOT.elf` (1.09 or 1.10) and Uncharted 3 `EBOOT.elf` (1.19).
- **Storage:** About **12 GB free**.

Press **IMPORT** and follow the progress log.  Conversion takes approximately 12 minutes, depending on the type of drive (SSD or HDD), and resumes if the launcher is closed. Map and character conversions are still being completed; failed steps appear in the log.

## Legal status

- **No game content distributed:** The repository and releases contain no game files, game code or game-derived data. The launcher and importer download none; they use local files only.
- **Your copies, local processing:** You need a legally obtained PS4 copy and, for multiplayer, PS3 copies. Converted files and patched game images are generated directly on your own PC and never shared by the project.
- **No piracy or decryption:** The project does not obtain games, decrypt them or help bypass protection on games you do not own. It uses your own dumps and rejects encrypted store PKGs.
- **Restoration code:** Multiplayer code was written from scratch to reproduce PS3 behaviour. Apart from short instruction patterns used to locate and verify patches, it contains no code from either game.
- **No bundled game keys or secrets:** Online-profile values are read locally from your own decrypted PS3 executable and placed only in your locally built game image. They never leave your PC.
- **Online service:** Community RPCN servers, with no connection to PlayStation Network, which no longer hosts these games' multiplayer.
- **No affiliation:** Not endorsed or supported by Sony Interactive Entertainment, Naughty Dog, Bluepoint Games or their affiliates. *Uncharted* belongs to Sony Interactive Entertainment LLC; PlayStation, PS3, PS4 and PlayStation logos are trademarks of Sony Interactive Entertainment Inc. Game content and other trademarks belong to their owners and are used only for identification.
- **Free and open source:** No donations, sales or ads. GPL v2 or later source is included for everything covered by that license. Provided “as is”, without warranty. See the license details below for separate packaged components.
- **Rights holders:** [Open an issue](../../issues) with any concern; it will be reviewed promptly!

## Contributing

A small number of regular contributors are welcome through fork-based pull requests.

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
- [**BilalReloaded**](https://github.com/bc160201983): the [original PC port](https://github.com/bc160201983/Uncharted-The-Nathan-Drake-Collection-PC-port), whose PC runtime (`gow3_pc`) this project started from. The launcher and runtime has been rewritten before the first release on this repository,
- **Runtime base:** [gow3_pc](https://github.com/FelipePrado0/gow3_pc) and the [shadPS4](https://github.com/shadps4-emu/shadPS4) video core.
- **Online:** [RPCN](https://github.com/RipleyTom/rpcn) by RipleyTom and [RPCS3](https://github.com/RPCS3/rpcs3); this project is independent and not endorsed by either.
- **Anti-aliasing:** camera motion follows [SuperMedo's Uncharted port](https://github.com/Supermedo/uncharted_pc) (GPL v2).
- **DLSS / DLAA:** NVIDIA DLSS SDK 310.9.16; bridge adapted from [IFreemz](https://github.com/IFreemz/shadPS4-Bloodborne-DLSS-FSR) (MIT). NVIDIA, RTX and DLSS are NVIDIA trademarks.
- **Libraries:** FSR, imgui, magic_enum, miniz, xbyak, LibAtrac9, FFmpeg, SDL3, Qt 6 (LGPL v3), Python, Pillow, NumPy, Opus, BearSSL.
- **License:** GNU GPL v2 or later ([LICENSE](gow3_pc/LICENSE)). The online components and the multiplayer helper are separate works outside the GPL: building this source alone gives no online play.
- **Reusing:** keep the notices, publish your source under the same license, and link to [this project](https://github.com/UC-Resurrected/UCMR).
