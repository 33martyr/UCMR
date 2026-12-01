UCMR - unofficial PC port, Linux preview
=================================================================
Source: https://github.com/UC-Resurrected/UCMR

THIS IS A PREVIEW: NO GAME HAS BEEN PLAYED ON LINUX YET.
This package is a preview of the Linux port: the launcher window, the multiplayer imports and the
game runtime (gow3_pc/out/gow3-probe), built for Linux. The runtime starts and passes its own tests
on Linux, but nobody has played Uncharted 1, 2 or 3 with it on Linux yet, so PLAY may fail or the
game may misbehave. Online and LAN multiplayer have not been tried on Linux yet (see below). To play
today, use the Windows package (UCMR_windows.zip), on Windows or through Proton/Wine. The Linux
port goes on phase by phase (docs/WINDOWS-DEPENDENCIES.md in the source).

What you need
- A 64-bit Linux with glibc 2.35 or newer (for example Debian 12, Ubuntu 22.04, Mint 21 or
  newer), X11 or Wayland, for the launcher, the imports and the game runtime.
- For the games: a graphics card with Vulkan 1.3 and a current driver (Mesa or the NVIDIA driver),
  and a CPU with AVX (Intel "Sandy Bridge" 2011 or newer, AMD FX or newer). CPUs older than Intel
  "Haswell" or AMD Ryzen lack some instructions the PS4's CPU has (MOVBE, BMI1, F16C, LZCNT); the
  runtime then carries them out itself, as on Windows (a little slower).
- On an arm64 machine (Asahi Linux on Apple silicon, Snapdragon, Ampere): the arm64 package
  (UCMR_linux_arm64.tar.gz or UCMR_linux_arm64.AppImage) with glibc 2.39 or newer (Ubuntu 24.04,
  Debian 13, Fedora 40, openSUSE Tumbleweed or newer). Its launcher and tools are arm64; the game
  runtime stays x86-64 (it runs the PS4's own processor code) and needs FEX-Emu or box64 installed
  (your distribution's package). The launcher starts the runtime through it.
- The usual desktop libraries: fontconfig, freetype, libxkbcommon, libGL/libEGL, libX11/libxcb
  or libwayland-client. The less common Qt helpers (xcb-cursor, xcb-icccm, ...) ship in
  launcher-qt/lib.
- For the Uncharted 3 multiplayer import's Havok tables: GNU objdump (the binutils package, for
  example "sudo apt install binutils"). Without it the import skips that step and says so.
- Controller navigation in the launcher window uses the system's SDL3 (libSDL3.so.0) when it is
  installed; keyboard and mouse always work.

Getting started
1. Extract the whole folder wherever you like and keep its contents together:
     tar -xzf UCMR_linux.tar.gz
2. Run "UCMR_Launcher" in the UCMR_linux folder (double-click it, or ./UCMR_Launcher in a
   terminal).
3. The launcher adds itself to your desktop's application menu ("UCMR Launcher", with its icon)
   at the first start, and points it at the new folder when you start it from somewhere else. If you
   remove, hide or edit the entry, the launcher leaves it as it is (delete
   analysis/uncharted-user/menu-entry.txt to have it made again).

The AppImage instead (UCMR_linux.AppImage, the same launcher as one file)
- Make it executable and start it: chmod +x UCMR_linux.AppImage, then double-click it or run
  ./UCMR_linux.AppImage. It adds its menu entry at the first start, as above.
- It keeps its settings, logs, saves and the multiplayer imports in ~/.local/share/UCMR. To keep
  them next to the AppImage instead, make a folder named UCMR_data beside it before the first start.
- At the first start it offers to install itself: it moves to ~/Applications/UCMR_linux.AppImage
  and starts from there, so the menu entry no longer depends on your download folder. It asks once
  (delete analysis/uncharted-user/appimage-install.txt in its data folder to be asked again).
- If you already use the tarball, the first start offers to use its games, imports and settings.
  The AppImage then keeps using that folder (nothing is copied or moved), so keep it; delete
  ~/.local/share/UCMR/uses-install.txt to have the AppImage use its own data folder again.
- Its update replaces the AppImage file itself, so keep it in a folder you can write to. AppImage
  tools (AppImageUpdate, Gear Lever, AppImageLauncher) can update it too.
- To remove it, delete the AppImage; its menu entry disappears with it. Your data stays in
  ~/.local/share/UCMR (or UCMR_data) until you delete that too.
- It needs FUSE (most desktops have it). Where it says FUSE is missing, start it with
  ./UCMR_linux.AppImage --appimage-extract-and-run, or use the tarball.

What works in this preview
- The launcher window with all its pages, settings and the game-folder choice.
- The Uncharted 2 and Uncharted 3 multiplayer imports (u2mp/bin/u2import, u3mp/bin/u3import and
  u3fix), from your own game files. They build and pass their checks on Linux, but a whole import
  has not been tested on Linux yet.
- The game runtime: PLAY starts it, as on Windows. It builds and passes its tests on Linux; a
  whole game has not been played with it on Linux yet.
- Add to Steam (close Steam first; on a Steam Deck switch to desktop mode and exit Steam), the
  desktop shortcuts, the freeze report and the memory monitor.
- The launcher's own update: it updates itself once a release carries the Linux package; until
  then download the new tarball and extract it over this folder.
- Online and LAN multiplayer: the online libraries (the RPCN sign-in and Uncharted 2's online link)
  have Linux builds in a release package, and the Uncharted 3 multiplayer helper (v7.267 and
  newer) reaches the network through the game runtime on Linux as on Windows, but no match has
  been played on Linux yet.
- Not on Linux: DLSS (Windows only).

Good to know
- Settings, saves and logs live in the analysis/ folder beside the launcher, as on Windows.
- Steam Deck / SteamOS Gaming Mode: the launcher, its shortcuts and Add to Steam entries start
  there too (the window uses X11 through gamescope's Xwayland).
- If the launcher closes right after you start it, read launcher-start.log: it is beside
  UCMR_Launcher (tarball), or in ~/.local/share/UCMR or UCMR_data (AppImage). It names the
  session, missing libraries and Qt's errors; attach it to a bug report. Logs of earlier starts
  stay there for 15 days as launcher-start.<date>.log.
- What changed in each version: the release notes on the project's GitHub Releases page.

License
GNU GPL v2 or later (LICENSE.txt); the source is at the address at the top. Not covered by the
GPL and licensed separately: the multiplayer helper u3mp/patcher/build/<version>/profile-helper.bin,
a separate work by this fork's author. The bundled libraries' licenses are in licenses/ (Qt in
licenses/qt, FFmpeg in licenses/ffmpeg, BearSSL in licenses/bearssl, the system libraries that ship
in launcher-qt/lib in licenses/distro).
This is an unofficial fan project, not affiliated with, endorsed or supported by Sony Interactive
Entertainment, Naughty Dog or Bluepoint Games.
