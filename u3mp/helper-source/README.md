# Uncharted 3 multiplayer helper: source

The source of the helper that the patcher loads into Uncharted 3 (the built helper is in `u3mp/patcher/build/v*`).
This folder has no version in its name on purpose: it is never renamed, so a pull request here never collides with a
new helper version.

| File | What it is |
|---|---|
| `u3_lan_profiles.cpp` | the main file (C++ since helper v7.278, C before); it ends with a note where the maintainer's build adds a generated block (see below) |
| `u3x_fixes.cpp` | the reimplemented functions: where ported code goes |
| `u3x_private.cpp` | the online parts (server sign-in, online services, online profile download and upload, the online thread's protocol pieces), compiled together with `u3x_fixes.cpp` |
| `tools/` | the helper build tools (`u3_helper_build`, `u3x_splice`, `public_scan`), their build scripts and `ci_build_helper.sh` (the build without the game) |
| `agc_port.inc`, `kr_port.inc` | parts included by `u3_lan_profiles.cpp` |
| `plat.h`, `plat_*.inc` | the platform layer and TLS |
| `u3_bearssl.inc`, `u3_bearssl.h` | BearSSL 0.6 (MIT), third-party C kept as it is: compiled on its own; the C++ code includes only its public headers (`u3_bearssl.h`) |
| `spec/`, `reimpl2/` | the descriptions of the function groups and their new code as it was tested |

**The generated block.** Every helper build (the `Helper` check and workflow, or a build on your own PC) compiles `u3x_fixes.cpp` and `u3x_private.cpp` to assembly and puts
it at the end of `u3_lan_profiles.cpp` as one block (from the line
`/* ===== u3x (C++): generated from u3x_fixes.cpp ... do not edit by hand ===== */` to the end of the file). That
block is build output and is not committed: the `u3_lan_profiles.cpp` here ends with a short note where it goes.
Never add or commit such a block.

**Built on GitHub.** The helper is built without the game by the workflow `Helper` (`.github/workflows/helper.yml`,
script `tools/ci_build_helper.sh`): it compiles the helper (P1, LLVM 22), then `u3_helper_build relink` (P4) takes the
committed build folder `u3mp/patcher/build/v<old>` and writes the new `link.json` and `build.json`. A pull request that
touches this folder or the build tools gets that build as a check. Every merge to main that changes the helper's source
(not its notes, `spec/` or the test and scan tools) makes a new helper version by itself, and so does a run by hand on
main: `tools/ship_helper.sh` commits the new build folder (moved with `git mv`), and the workflow opens the pull
request `helper-v<new>` and merges it at once with its own token (no other token or secret; the repository setting
"Allow GitHub Actions to create and approve pull requests" is on for this; without it the branch would be left for
the maintainer). Runs on main go one at a time, so a batch of merges ends in one version. `tools/check_helper_built.sh`
stops a release (`tools/release.sh` and the release build) while the helper's source has changes that no helper
version holds. Such a `build.json` has no `image_sha256` (the image is only made on the player's
PC); the importer checks the `link.json` hash and the menu shell instead, and the launcher identifies the import by the
`link.json` hash. Relink keeps every hook and stub of the earlier image, so a change that needs a new image hook or
stub (a new flag in `u3_helper_build`'s `version_options`) is built by the maintainer with the game, with the same
scripts: `GAME=<PS4 game folder> REF=<frozen v7.212 build folder> tools/ci_build_helper.sh <work folder>` (the full
image and its `link.json` against the game's menu shell: `u3_helper_build link-game`), then `tools/ship_helper.sh
<work folder> "<title>" --push`. `tools/test_u3_helper_build.sh`
(proof 3, `u3_helper_build relink-check`) checks relink against the full build on the same inputs.

**Tests.** The old-versus-new tests that used to be in `tests/` are retired: the code they compared against has been
replaced. The group tests that check the helper now are maintainer-only; the maintainer runs them on helper changes before
merging them.

How to contribute here without conflicts: [CONTRIBUTING.md, section 7](../../CONTRIBUTING.md#-7-helper-source-working-side-by-side).
