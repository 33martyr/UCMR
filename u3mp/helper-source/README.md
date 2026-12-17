# Uncharted 3 multiplayer helper: source

The source of the helper that the patcher loads into Uncharted 3 (the built helper is in `u3mp/patcher/build/v*`).
This folder has no version in its name on purpose: it is never renamed, so a pull request here never collides with a
new helper version.

| File | What it is |
|---|---|
| `u3_lan_profiles.cpp` | the main file (C++ since helper v7.278, C before); it ends with a note where the maintainer's build adds a generated block (see below) |
| `u3x_fixes.cpp` | the reimplemented functions: where ported code goes |
| `u3x_private.cpp` | the online parts (server sign-in, online services, online profile download and upload, the online thread's protocol pieces), compiled together with `u3x_fixes.cpp` |
| `tools/` | the maintainer's helper build tools (`u3_helper_build`, `u3x_splice`, `public_scan`) and their build scripts |
| `agc_port.inc`, `kr_port.inc` | parts included by `u3_lan_profiles.cpp` |
| `plat.h`, `plat_*.inc` | the platform layer and TLS |
| `u3_bearssl.inc`, `u3_bearssl.h` | BearSSL 0.6 (MIT), third-party C kept as it is: compiled on its own; the C++ code includes only its public headers (`u3_bearssl.h`) |
| `spec/`, `reimpl2/` | the descriptions of the function groups and their new code as it was tested |

**The generated block.** The maintainer's build compiles `u3x_fixes.cpp` and `u3x_private.cpp` to assembly and puts
it at the end of `u3_lan_profiles.cpp` as one block (from the line
`/* ===== u3x (C++): generated from u3x_fixes.cpp ... do not edit by hand ===== */` to the end of the file). That
block is build output and is not committed: the `u3_lan_profiles.cpp` here ends with a short note where it goes.
Never add or commit such a block.

**Tests.** The old-versus-new tests that used to be in `tests/` are retired: the code they compared against has been
replaced. The group tests that check the helper now are maintainer-only and are run before every helper version.

How to contribute here without conflicts: [CONTRIBUTING.md, section 7](../../CONTRIBUTING.md#-7-helper-source-working-side-by-side).
