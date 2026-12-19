UCMR - unofficial PC port, macOS preview
=================================================================
Source: https://github.com/UC-Resurrected/UCMR

THIS IS A PREVIEW.
This package is a preview of the macOS port: the launcher window, the multiplayer imports and the
game runtime, built for macOS from the same sources as the Windows and Linux packages. On Apple
silicon the games have been played: all three on an M5 Pro, Uncharted 1 on an M1 Max. No game has
been played on an Intel Mac yet, so PLAY may fail or the game may misbehave there. Multiplayer has
been played alone in custom games; a match with other players has not been reported from a Mac yet.

What you need
- macOS 13.3 (Ventura) or newer.
- An Intel Mac with AVX (2011 or newer), or a Mac with Apple silicon (M1 or newer) with Rosetta 2:
  the package is built for Intel processors (the game runtime runs the PS4's own processor code),
  and Apple silicon runs it through Rosetta 2, which macOS offers to install at the first start.
  On Apple silicon the games need macOS 15 (Sequoia) or newer: Rosetta 2 runs the PS4's AVX
  instructions only from macOS 15 on. For Apple silicon there is also UCMR_macos_arm64: the
  launcher and tools run natively, and only the game runtime goes through Rosetta 2.
- For the games: a Mac with Metal (every Mac that runs macOS 13). The game renders through Vulkan,
  which MoltenVK (in the package) carries out on Metal.
- The launcher's controller navigation and the games use the package's own SDL3; keyboard and
  mouse always work.

Getting started
1. Open UCMR_macos.dmg and drag UCMR to the Applications folder (or anywhere you like).
2. Start UCMR. The package is not signed with an Apple developer certificate, so macOS asks the
   first time: if it says UCMR "cannot be opened", open System Settings > Privacy & Security and
   click "Open Anyway" next to UCMR (once). In a terminal the same is:
     xattr -dr com.apple.quarantine /Applications/UCMR.app
3. Keep UCMR in a folder you can write to (Applications is fine): the launcher's update replaces
   the app itself.

Where your data goes
- Settings, saves, logs and the multiplayer imports live in ~/Library/Application Support/UCMR,
  never inside the app. To keep them next to the app instead, make a folder named UCMR_data beside
  UCMR.app before the first start.
- To remove UCMR, delete UCMR.app; your data stays until you delete that folder too.

What works in this preview
- The launcher window with all its pages, settings and the game-folder choice.
- The Uncharted 2 and Uncharted 3 multiplayer imports, from your own game files (GNU objdump for
  the Uncharted 3 Havok tables ships in the package). They build and pass their checks on macOS,
  but a whole import has not been tested on a Mac yet.
- The game runtime: PLAY starts it, as on Windows. Uncharted 1, 2 and 3 have been played with it on
  Apple silicon (M1 Max, M5 Pro); no game has been played on an Intel Mac yet.
- Add to Steam (close Steam first), the desktop shortcuts and the memory monitor.
- The launcher's own update (it downloads the new app and replaces this one).
- Multiplayer: Uncharted 2 and Uncharted 3 custom games have been played alone on an M5 Pro. A match
  with other players (online, or over LAN in Uncharted 3) has not been reported from a Mac yet.
- Not on macOS: DLSS (Windows only); the freeze report names no threads (macOS lets only debuggers
  stop another program's threads), it still saves the game's log when the game freezes.

Good to know
- What changed in each version: the release notes on the project's GitHub Releases page.

License
GNU GPL v2 or later (LICENSE.txt in UCMR.app/Contents/Resources/UCMR); the source is at the
address at the top. Not covered by the GPL and licensed separately: the multiplayer helper
u3mp/patcher/build/<version>/profile-helper.bin, a separate work by this fork's author. The bundled
libraries' licenses are in licenses/ (Qt in licenses/qt, FFmpeg in licenses/ffmpeg, BearSSL in
licenses/bearssl, MoltenVK, the Vulkan loader, SDL3 and the others in licenses/runtime, GNU
binutils' objdump in licenses/binutils).
This is an unofficial fan project, not affiliated with, endorsed or supported by Sony Interactive
Entertainment, Naughty Dog or Bluepoint Games.
