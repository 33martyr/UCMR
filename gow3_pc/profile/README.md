# The runtime's profile

`windows-x64/default.profdata` and `macos-x64/default.profdata` hold how often each part of the Windows and of the macOS
runtime ran while the games were played.
`gow3_pc/build.sh` gives it to clang, which then lays the code out and inlines it for what really runs
(profile-guided optimization). It changes the speed, not what the runtime does. It has the names of the runtime's own
functions and counts, nothing from the games.

- Used by the Windows and the macOS builds, each with its own. A profile fits the system and the compiler that recorded
  it; Linux builds have another compiler and standard library and go without.
- It ages well: a function changed since the recording is built as without a profile, and so is code of a newer
  standard library. An older clang can't read it; the build then goes on without it.
- `GOW3_PGO=off gow3_pc/build.sh` builds without it.

## Recording a new one

1. Run the `Build Windows` or the `Build macOS` workflow by hand with `recording` ticked. Its `recording-runtime`
   (`recording-runtime-macos`) download has the recording `gow3-probe` and the `llvm-profdata` of the same clang.
2. Put that `gow3-probe` in place of the one in a test copy of the package (`gow3_pc/out`), set `GOW3_PGO_DIR` to
   an empty folder and play: campaigns, multiplayer maps, co-op. It is slower than the normal one. Each run writes a
   `run-*.profraw` there, renewed every 30 seconds.
3. `llvm-profdata merge -o gow3_pc/profile/<system>-x64/default.profdata <folder>/run-*.profraw`
4. Compare the frame rate with the old build, also on a map that was not recorded.
