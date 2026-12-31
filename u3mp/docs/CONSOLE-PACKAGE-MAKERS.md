# The console package makers

The launcher's Multiplayer tabs (Crossplay) can make a package for a console from the player's own dumps and their
finished multiplayer import. Two programs do it; the launcher starts them with `--request request.json` and reads
their progress lines (`launcher-qt/native/core.cpp`, `ps4pkg_*` and `ps3pkg_*`).

| path | what |
|---|---|
| `u3mp/ps4pkg-source/` | the PS4 update maker: `ucmr_ps4pkg` (prints `@PS4PKG {...}` lines) and `ps4pkg_tool` (tests, maintainer). It writes the files of a PS4 patch for the player's own CUSA id and a `project.gp4`; the player builds the `.pkg` with their own tool. See its README. |
| `u3mp/ps3pkg-source/` | the PS3 package maker: `ucmr_ps3pkg` (prints `@PS3PKG {...}` lines), `ps3pkg_tool` and `glue_test`. It puts the network layer into the player's decrypted EBOOT and writes the `.pkg`. See its README. |
| `u3mp/ps3pkg-source/ppu/` | the PS3 network layer ("ps3net"): 64-bit PowerPC code that replaces the game's PSN calls with an RPCN client. One layer for Uncharted 2, Uncharted 3 and The Last of Us. BearSSL (third-party C, kept as it is) is in `ppu/tls/bearssl/`. |
| `u3mp/patcher/ps4pkg/u3mp-ps4.link` | ready-made: the PS4 helper as copies from the player's retail executable plus our bytes (one per helper version) |
| `u3mp/patcher/ps3pkg/ps3net.bin` | ready-made: the built network layer |
| `u3mp/docs/PS4-PACKAGE-PLAN.md`, `PS3-PACKAGE-PLAN.md` | the decisions and their history |

## Build

```
sh u3mp/ps4pkg-source/build.sh --install   # ucmr_ps4pkg into u3mp/patcher/ps4pkg/
sh u3mp/ps3pkg-source/ppu/build_ppu.sh     # the layer: u3mp/ps3pkg-source/out/ps3net.bin (clang, ld.lld, llvm-objcopy)
sh u3mp/ps3pkg-source/build.sh --install   # ucmr_ps3pkg and the layer into u3mp/patcher/ps3pkg/
sh u3mp/ps3pkg-source/ppu/test/build_host.sh   # the layer's tests on the PC
```

Windows: MSYS2 clang64 from Git Bash. Linux and macOS: the system's clang++ (`CXX=` chooses another).

The package builds run `tools/console_makers.sh`: it builds both programs from this source and checks that the two
ready-made data files are there. The programs are not committed (`.gitignore`); the two data files are.

**The layer is committed as a built file.** The package builds do not build `ps3net.bin`: they ship the committed
one. So every change under `u3mp/ps3pkg-source/ppu/` must rebuild the layer (`build_ppu.sh`, then
`build.sh --install`) and commit `u3mp/patcher/ps3pkg/ps3net.bin` in the same pull request; otherwise the launcher
keeps shipping the old layer.

## Keys

No key is part of this source. The PS3 maker signs the package's EBOOT.BIN only when the request names RPCS3's key
files and the loader's curve table (`selfsign.h`). The launcher gets both by itself when MAKE is pressed
(`launcher-qt/native/core.cpp`, `ps3_sign_files`): each file is fetched at one fixed commit of its public repository
(RPCS3's `key_vault.h` / `key_vault.cpp`; the curve table `data/ldr_curves` from webMAN MOD) and used only when its
SHA-256 is the expected one. A player's own `ps3/ldr_curves` in the launcher's folder is used first. When the files
cannot be had, the package is made unsigned and the maker's status line says so.
