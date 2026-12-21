# ps4pkg-source

The PS4 update maker `ucmr_ps4pkg` and its pieces. The launcher runs it from the Multiplayer pages ("PS4 package
maker", locked with the maintainers' password until it is finished). It makes the update's files and a `project.gp4` for
the player's own PKG tool; it does not build or sign the .pkg itself. Plain standard C++ (std::filesystem only), builds on
Windows and Linux. Plan and decisions: `../docs/PS4-PACKAGE-PLAN.md`.

## Files

| File | What it does |
|---|---|
| `le.h` | Little-endian read/write helpers, `align_up`, Python-style `slice`. |
| `sha256.h/.cpp` | SHA-256 (FIPS 180-4). Used for the SELF digest and the image2elf report. |
| `sfo.h/.cpp` | Reads and writes `param.sfo` ("\0PSF" header, index entries, key table padded to 4, data table with max lengths; formats 0x0404 int32, 0x0204 utf-8, 0x0004 utf-8 special). `Sfo::load`, `get_string`, `get_int`, `set_string`, `set_int`, `save`. An existing key keeps its format and max length; new keys go in sorted order. |
| `fself.h/.cpp` | `make_fself(elf, options)`: writes a fake-signed SELF. Our own implementation of the format that flatz's make_fself writes. Defaults: paid 0x3100000000000001, ptype fake (1), app version 0, fw version 0, no auth info. |
| `image2elf.h/.cpp` | Port of our `PKG Converter/eboot/image2elf.py`: linked helper image + base image + retail big3 SELF go in, and the PS4 ELF with the helper segments, moved RELA table, new relocations and the U3PLAT1 table comes out, plus `image2elf-report.json` and `plat-table.json`. |
| `ps4link.h/.cpp` | The PS4 executable as a link: copies from the player's retail ELF plus our bytes (`make_link`, `apply_link`; SHA-256 checked both ways). |
| `gp4.h/.cpp` | `write_project`: the files made here into `<project>/files`, and `<project>/project.gp4` (volume pkg_ps4_patch) listing every file with its source. |
| `maker.cpp` | `ucmr_ps4pkg --request request.json` (launcher/native/core.cpp ps4pkg_make writes it): param.sfo as a patch (gp, version +0.01), the executable from the link, our files, the import's overlays, the dump's update files; `@PS4PKG` progress lines. The project goes to `<out>/UCMR U3 PS4 1.03YYYYMMDDHHMM/` (the patch version + the local time of the make, so several packages a day never share a name; an optional request field `time` sets it). |
| `ps4pkg_tool.cpp` | Test and maintainer front end: `sfo-dump`, `sfo-roundtrip`, `sfo-set`, `fself`, `image2elf` (same arguments as the Python tool), `link-make`, `link-apply`. |
| `build.sh` | `sh build.sh` builds `ucmr_ps4pkg` and `ps4pkg_tool` with `clang++ -std=c++17 -O2 -Wall -Wextra`; `--install` copies `ucmr_ps4pkg` into `../patcher/ps4pkg/`. |

## Each helper version: the PS4 executable link (maintainer)

```
B=<the helper builds folder>
cd $B && u3_helper_build ps4 lan-lobby-v<version> <out>    # U3HB_PS4_SRC=<folder>: files that replace the build's (plat.h)
./ps4pkg_tool image2elf --build <out>/boot-linked-ps4.bin --base $B/menu-shell-v1 --game "$G/backup/big3-ps4_Shipping.elf" --out <elf dir>
./ps4pkg_tool link-make "$G/backup/big3-ps4_Shipping.elf" <elf dir>/big3-ps4_Shipping.elf ../patcher/ps4pkg/u3mp-ps4.link
./ps4pkg_tool link-apply "$G/backup/big3-ps4_Shipping.elf" ../patcher/ps4pkg/u3mp-ps4.link <check.elf>   # cmp with the ELF
```

v7.271 (2026-11-29), with the public plat.h that reads /app0/u3mp: the helper compiles with -DU3_PLAT_PS4 without errors
and its object names no Windows library; image2elf gives 18 program headers (region D included) and validates without
errors; the 14 "PRX window" hits are parts of other instructions (checked by disassembly), not branches; the link is
740,308 bytes and rebuilds the ELF exactly. Maker run on the maintainer's dump and import: 65,122 files, the add-on folder
NATHANDRAKEPACK1 left out, param.sfo gp 01.03. Nothing of the PS4 side has run on a console yet.

## Verification (2026-11-29, Windows, clang 22.1.7; the build has no warnings)

Paths: `G` = the dumped PS4 game folder (CUSA02320),
`E` = the folder of the earlier PS4 helper build, `$S` = a temporary folder.

1. **param.sfo**: byte-identical.
   ```
   ./ps4pkg_tool sfo-dump "$G/sce_sys/param.sfo"           # 22 keys: CATEGORY gp, APP_VER 01.02, VERSION 01.01,
                                                            # CONTENT_ID UP9000-CUSA02320_00-UNCHARTEDTRILOGY, TITLE_ID CUSA02320, ...
   ./ps4pkg_tool sfo-roundtrip "$G/sce_sys/param.sfo" $S/rt.sfo && cmp "$G/sce_sys/param.sfo" $S/rt.sfo
   ```
   1608 bytes, identical. `sfo-set` was also checked: setting APP_VER to its current value, or to 01.05 and back, gives the
   original bytes. Setting PARENTAL_LEVEL `int:5` gives the original bytes too. A TITLE_ID longer than its max of 12 is refused.
2. **fself**: byte-identical to the reference script.
   The reference script was run unchanged (`py -3 -I make_fself_python3-1.py --paid 0x3100000000000001 --ptype fake
   $E/out-v7.55/big3-ps4_Shipping.elf <scratch>/fself-ref/big3-ps4_Shipping.self`, the call in build_ps4_eboot.py). Its
   output is identical to `$E/out-v7.55/big3-ps4_Shipping.self` (sha256 ed7d1172...069b).
   ```
   ./ps4pkg_tool fself --paid 0x3100000000000001 --ptype fake "$E/out-v7.55/big3-ps4_Shipping.elf" $S/c.self
   cmp $S/c.self "$E/out-v7.55/big3-ps4_Shipping.self"      # identical, 28896014 bytes (same with no options = defaults)
   ```
   A second check used `$E/out-v7.53/big3-ps4_Shipping.elf` with `--paid 0x3800000000000011 --ptype npdrm_exec
   --app-version 0x0102000000000000 --fw-version 0x5050000`. The script and the C++ tool gave identical output.
3. **image2elf**: byte-identical ELF and plat table.
   ```
   ./ps4pkg_tool image2elf --build "$E/out-v7.55/ps4/boot-linked-ps4.bin" \
       --base <the helper builds folder>/menu-shell-v1 \
       --game "$G/backup/big3-ps4_Shipping.elf" --out $S/i2e
   cmp $S/i2e/big3-ps4_Shipping.elf "$E/out-v7.55/big3-ps4_Shipping.elf"   # identical (sha256 db582d6e...c193)
   cmp $S/i2e/plat-table.json "$E/out-v7.55/plat-table.json"               # identical
   ```
   `image2elf-report.json` differs from the v7.55 one in one line only: `output.file`, which is the output path. The
   Python tool, run unchanged on the same inputs into another folder, gives the same ELF. Its report is byte-identical
   to the C++ report once the output folder name is swapped. The console lines match the Python ones too.

## Open

- **Linux:** the Linux build is not tested yet (there was no Linux machine here). The code uses only standard C++.
  JSON files are written in text mode, so Windows gets CRLF and Linux gets LF, as with Python's `write_text`.
- **Paths in the report:** they are printed like Python's `str(Path)` (preferred separators, no trailing slash).
  Python also drops `.` and doubled separators; the C++ tool does not. On Windows, non-ASCII paths given as
  arguments are not handled (narrow `argv`).
- **`--auth-info`:** this follows the script's intent: a 16-byte {0x88, paid} header, then auth info bytes 8..0x88,
  padded to 0x100. It has no reference output, because this path of the Python 3 script crashes (`str.decode('hex')`).
- **Error cases:** image2elf stops on broken inputs that Python would quietly cut short through its slices (for
  example truncated SELF segments). Valid inputs give identical output.
- **Not done here:** PKG building (gp4 / PkgTool) and `build_ps4_eboot.py`'s compile and link steps.
