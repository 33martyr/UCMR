# Runtime

The runtime that runs the Uncharted executables on Windows (see the [main README](../README.md)).
It started from the gow3_pc project, whose names it keeps internally (`gow3-probe.exe`, `GOW3_*`
settings, `gow3_*` files).

| Path | Contents |
|---|---|
| `src/` | The C runtime: loader (`probe.c`) and the PS4 system libraries the games use: memory, threads, files, save data, audio (ATRAC9, MP3), pad, video decoding, services. |
| `gpu/` | The GPU library: the shadPS4 video core (command processor, shader recompiler, Vulkan renderer, buffer and texture caches) and `gpu/shim/` (window, settings, in-game menu, fibers, Videodec2, movie scaling). |
| `scripts/` | Preparation of a game executable (`prepare.py`, `link_modules.py`, `content_profile.py`) and the update view (`game_update.py`). |
| `tests/` | Unit tests of runtime and GPU parts (CMake targets, built on demand). |

Build: `./build.sh` from an MSYS2 CLANG64 shell (packages: [packaging/windows/README.md](packaging/windows/README.md)).
The result is `out/gow3-probe.exe`; `tools/probe_uncharted.py` starts it with a prepared game.

Useful settings (environment, for diagnostics; the launcher sets the usual ones):

| Variable | Effect |
|---|---|
| `GOW3_GPU_ID=<n>` | Vulkan device to use (index in the log's GPU list). |
| `GOW3_EXCLUSIVE_FULLSCREEN=1` / `=0` | Fullscreen asks the system for an exclusive display mode, or is the desktop-sized window that Borderless is. Unset: exclusive on Windows and Linux, not on macOS. |
| `GOW3_ASYNC_READBACK=1` | GPU readbacks without waiting for the frame (launcher: Faster GPU readbacks). |
| `GOW3_FRAME_STATS=1`, `GOW3_FAULT_STATS=1`, `GOW3_PERF_DIAG=1` | Frame, fault and wait statistics every 5 s in the log. |
| `GOW3_THREADED_BEGIN=1`, `=0` | Command buffers begin on the Vulkan recording thread (the default on macOS) or on the thread that submits them (elsewhere). |
| `GOW3_DRIVER_CACHE=1`, `=0` | The Vulkan driver's own pipeline cache is kept between sessions (file `pipelines.driver` in the shader cache folder), or not. On by default on macOS: MoltenVK converts every shader to Metal's language otherwise, at every start. The MoltenVK we build compiles each stored Metal library when it is first used, so an emptied macOS shader cache no longer holds the start. |
| `GOW3_MOTION_WARMUP=1`, `=0` | The shaders with motion vectors (FSR 2 and 3) are stored without the buffer addresses of their session, so the next start loads them in the warm-up, or not. On by default on macOS |
| `GOW3_GPU_PROFILE=1` | GPU time per render pass (slows rendering). |
| `GOW3_FAULT_TRACE=1` | The first 64 access violations, written straight to the log. |
| `GOW3_DUMP_SHADERS=1` | Shader binaries, IR and SPIR-V to the shader dump folder. |
| `GOW3_COLORLESS_JOIN`, `GOW3_MOTION_JOIN`, `GOW3_TRIM_EMPTY_TARGETS`, `GOW3_KEEP_DEPTH_WRITABLE`, `GOW3_KEEP_CLEARED_PASS` (`=0` / `=1`) | Turn off or on the render pass merges for Uncharted 3's deferred lights, Uncharted 1's depth prepass and lit geometry, and cleared passes (fewer passes, less memory traffic on tile-based GPUs such as Apple silicon). Unset, they are on only under MoltenVK. |
| `GOW3_DEPTH_READ_SHARED=0` | A draw that samples the depth picture it also tests stencil with (Uncharted 3's deferred lights) moves the picture between two layouts again. |
| `GOW3_EARLY_FRAGMENT_TESTS=0` | Pixel shaders whose only side effect is noting a missing memory page go back to testing depth after they ran. |
| `GOW3_FRAME_THREAD_PRIORITY=0` | Windows and macOS: the threads each frame waits for (command, draw recording, Vulkan recording and present; on Windows the copy threads too) no longer get a core before the game's other threads and other programs. On Linux this is off; `1` turns it on where the system allows it. |
| `GOW3_SRW_LOCKS=0`, `GOW3_SPIN_LOCKS=<µs>` | 0: the locks as the C++ library and macOS make them: shared locks without the system's reader/writer lock (Windows, macOS), and short locks that sleep as soon as they are taken (macOS; otherwise how long they are tried before, 3 µs). |
| `UNCHARTED_TOAST_TEST=1` (or a text) | One notification at the top right once the game shows frames (`src/uncharted_toast.h`). |
