# Overlay rebuild recipe (patcher phase 1)

Goal: regenerate the four game-data overlays the launcher loads over the retail PS4 game
(`work/overlay-r3` > `overlay-r2` > `overlay-port` > `overlay-mp`) from a user's own game copies, so
the patcher ships only scripts. This folder is the recipe; `../tools/` holds every script it runs.

## Inputs (what the user points the patcher at)

| input | how it is recognised (region-agnostic, content only) | what is read |
|---|---|---|
| PS4 Nathan Drake Collection folder (`--ps4`) | `eboot.bin`, `sce_sys/param.sfo`, `u3data/build/main/{pak23_ps4.txt,core.psarc,dc1,pak23,actor33,sound1}`, `u2data/build/main/sound1` | retail paks, dc1, text, `u2data`/`u3data` sound streams, `param.sfo` TITLE_ID (for the PKG of phase 2) |
| PS3 Uncharted 3 data (`--ps3-u3`, repeatable, folders are scanned 4 levels deep) | **disc**: `build/main/pak23.psarc` or `actor33.psarc`; **update** (1.19): `dlc-patch18.psarc` / `dlc-patch13.psarc`; **data2** (written by the game/server): `net18.bin`, `build/main/*-7.psarc`; **dlcmaps**: `dlc-map1..4.psarc`. `PARAM.SFO` is only used to label the folder and to reject a non-Uncharted-3 title. | see the steps |
| PS3 Uncharted 2 data (`--ps3-u2`) | `build/main/pak22.psarc` / `actor27.psarc` / `dc1.psarc` | nothing today (0 overlay files come from U2; the folder is required because the patcher is for owners of all three games) |

On this PC: PS4 `D:/2. PS Games/PS4/Uncharted - The Nathan Drake Collection [CUSA02320]`; PS3 U3 disc
`D:/2. PS Games/PS3/Uncharted 3 - ... [BCES01670]/PS3_GAME/USRDIR` (GOTY 01.10), update
`RPCS3/dev_hdd0/game/BCES01670/USRDIR` (1.19), data2 `.../BCES01670DATA2/USRDIR`, dlcmaps
`.../BCES01176/USRDIR`; PS3 U2 `D:/2. PS Games/PS3/Uncharted 2 - Among Thieves [BCES00757]/PS3_GAME/USRDIR`
(01.00; RPCS3 also has `BCES00757` 1.09 and `BCUS98123` 1.33).

### Map packs (DLC): where they come from, and when some are missing (PR #54)

The four map packs are optional. The import takes each pack from the first place that has it:
1. the game folder: a Game of the Year disc's `goty-dlc.psarc` (all four packs and the GOTY-only content), else
   `dlc-map1..4.psarc` under the disc's own title ID;
2. RPCS3 `dev_hdd0/game`, found from the game folder (up to 5 folders up), in the order of the U3 title IDs
   (`launcher-qt/native/ps3titles.h`: BCUS98233, BCUS98379, ... BCKS15011, every region);
3. any other scanned folder that has one.

A pack is never taken twice (`PS3_DLCMAPS` lists the chosen folders, `|` between them). A pack found nowhere does
not stop the import: its levels, actors, sounds and registry pieces are left out ("skipped ... its DLC map pack was
not found"; `scratch/dlc-left-out-<family>.txt` for world-levels and netgame-order-119), and the `ps3-values` step writes the packs this
import has (kind 13) and the packs each PS3 net game needs (kind 10, from net18.bin's level table). The helper
offers only the maps every player in the room has, and the profile's **DLC** row (as PS3 1.19) turns the map
packs on or off for matchmaking. Bit 4 of the pack masks is the content only `goty-dlc.psarc` has (the
ship-graveyard, London streets, Oasis and Old Quarter levels): without a GOTY disc it stays off.

Tested 2026-11-28: GOTY disc (all files as before), a non-GOTY disc with all four packs from `BCES01176` (35
GOTY-only actors and 22 sounds left out, 0 failed), and packs 1 and 3 only (0 failed).

## Running it

```
u3mp/bin/u3import.exe --recipe --ps4 "<PS4 folder>" --ps3-u3 "<U3 disc folder>" --ps3-u3 "<RPCS3 dev_hdd0/game>" \
                      --out "<output folder>" [--allow-missing-u2] [--speech-langs all] [--continue-on-error]
u3mp/bin/u3import.exe --verify-output "<output folder>"   # compares with manifest.tsv, per family
u3mp/bin/u3import.exe --recipe --list                     # the step table
```

The driver is C++ (`u3mp/patcher/importer`: `recipe.cpp`, the former `rebuild_overlays.py` / `recipe_lib.py`); the
launcher's import (`u3import.exe` without `--recipe`) runs the same recipe after the multiplayer image. Every script
step runs `u3fix.exe` (next to `u3import.exe`); no step needs Python.

Output: `<out>/work/overlay-*` (the overlays), `<out>/work/backup-*` (what the DC fix steps replaced and read back; the
level and actor converters keep no backup since 1.32.7 and remove the 5+ GB `backup-pak23-levels` / `backup-actor33` of
older imports, and they drop the PS3 paks they unpacked into `scratch` when they finish),
`<out>/scratch/<job>` (rendered job folders), `<out>/_recipe/state.json` + `log.txt`. Re-running on the
same `--out` skips steps whose recorded outputs are unchanged and steps whose files already equal
the reference manifest, so updates are incremental. ffmpeg for the steps that say so (`--list`, `needs`).
A step runs again only when something it uses changed (its fingerprint, recorded per part in state.json):
* `def`: the step file, without the words for people (`title`, `notes`, `status`, `applied`, `family`, versions);
* `data`: the files of its job folders that are not code (`plan.tsv`, `jobs.tsv`, `data/` ...; not `*.cpp`, `*.hpp`,
  `*.h`, `*.md`), `tools/dcconv` when a command names `{{DCCONV}}`; a copy step: its list and the speech languages;
* `code`: for each `u3fix.exe` command, that u3fix step's code id: the package build (`tools/code_ids.cpp`) writes
  into u3fix.exe a hash of exactly the compiled objects that step runs (the object defining its function and every
  object it needs, found through the symbols), so a change in another step's code, or a comment, reruns nothing;
* `inputs`: `"fingerprint_inputs"` (1.28.0: `netgame-order-119` and `booster-table` follow the server's
  net18.bin; 1.36.15: `convert-dc1` follows the disc's goty-patch.psarc), the whole PS3 game data (DATA2) for steps that need it, and the paks a higher overlay hides;
* `dlc`: the DLC map packs found (which of dlc-map1..4, and whether the GOTY disc has them), for steps with
  `"uses_dlc": true` and copy steps whose list reads DLC data. A pack added to the RPCS3 folder later reruns only these
  steps; the other steps stay as they are. A record without this part gets it filled in without a rerun.

Converter changes (actor and level steps): `jobs.tsv` / `plan.tsv` hold the hash of every built pak, so a converter
change that alters a pak also needs its new hash recorded: `u3fix.exe actors --apply --rehash ...` builds every row
again and writes the new hashes into `jobs.tsv` (run it without `RECIPE_SHADOWED`, so the hidden rows are recorded too).
Only the paks whose hash changed are rebuilt on the players' update.

Later steps edit files earlier steps made (net.bin, level and actor paks): a file counts as unchanged when it has the
hash the last step writing it recorded. A step that runs again first gets fresh copies of its files: the first step
writing each of them runs again too, and the steps between rerun when they find the file changed (an unchanged step
finds its own edit already made). A file every step writing it recorded with the same hash was never edited after
its first writer made it, so it already is a fresh copy and reruns nothing (a script step that changes nothing
records every file its `writes` patterns match: each rerun of `coop-voice-fort` used to re-copy all ~47 000
speech files through `copy-ps3-speech`, ten minutes on a hard disk). The log says for each step why it runs ("runs
because its code changed (u3fix levels)") or that it is "already applied, unchanged". Records of the previous fingerprint (step file + all files of
its job folders) are carried over once when that one covered all the code the step runs; otherwise the step runs once.
The import contacts no server and reads no server data (no DATA2: not RPCS3's, not a download). The steps that read
the server's net18.bin read the PS3 1.19 update's own net.bin instead (u3import `base_data2`: written as net18.bin into
`<data>/servers/base/data2`, the import's own set "base"), so LAN has PS3's offline net game tables, modes and playlists;
the steps that read only server files (`eula-pages`) are skipped, and the Lab maps, Lab actors and Lab pictures are left
out as a missing pack. When the player plays online the game runs `u3import --server-only` (gow3_pc
runtime_level_sync.cpp): it downloads the server's current game data and runs again only the steps whose DATA2 term
differs, so every PC converts the server's version (same net game order, issue 92).

Hidden files (1.8.0): the game loads the overlays first-wins (r3, r2, port, mp), so a level or actor pak of a
lower overlay with the same path as one in a higher overlay is never read. 740 manifest files are hidden that way
(r2 pak23 179, port pak23 85, port actor33 452, r2 actor33 24; recipe.cpp). The driver writes
them to `<out>/_recipe/shadowed.tsv` and passes it as `RECIPE_SHADOWED`; the level and actor builders (u3fix levels / actors) skip
them (a hidden pak that a visible `copy` row needs is still built), the manifest-state check ignores them, and
`u3import --verify-output` counts them as `hidden` instead of `missing` and gives the match rate over the files the game
loads. `--all-files` builds them as well (only for comparing every file with the manifest). No later step reads or
patches a hidden pak (checked 2026-11-06: the only writers of those paths are the two builders).
Worker processes: `--jobs N`, default logical cores - 2 (`RECIPE_JOBS` for the u3fix actor and sound-bank
steps). The level step uses all logical cores by default; `RECIPE_LEVELS_JOBS` (or `--jobs` on `u3fix levels`)
tunes it.
The level converter (stage, ingame, vischeat, empty, hud, windoff) is C++ in `tools/fixes/dctools` (u3fix.exe levels);
the sky rows too (dctools/ps4stage.cpp sky_convert).

## Files in this folder

| file | what |
|---|---|
| `manifest.tsv` / `manifest.json` | reference: overlay, path, size, sha256, mtime of all 15 541 overlay files (`recipe_tools make_manifest`, recipe_tools.cpp) |
| `provenance.tsv` | per file: class and source (`recipe_tools provenance`, from the hash tables below) |
| `lists/*.tsv` | copy lists of the copy steps (destination, archive, entry, size, sha256); `levels-*.txt` name lists |
| `steps/ORDER.txt`, `steps/NNN-<id>.json` | the step registry (see `ADDING-A-FIX.md`); `make_steps.py` regenerates the initial set |
| `gather_tools.py` | tool collector (the driver and the verifier are C++: `../importer`, `u3import --recipe` / `--verify-output`) |
| `GAPS.md` | what cannot be regenerated and why |
| `retail-ps4-hashes.tsv`, `retail-ps4-psarc-entries.tsv`, `retail-ps4-u2data-sound.tsv`, `ps3-hashes/*.tsv`, `backup-hashes-*.tsv`, `transfer-hashes.tsv`, `stage-assets-hashes.tsv` | hash tables used for the provenance (names and hashes only, no data; `recipe_tools hash_tree`, `recipe_tools psarc_hash`) |
| `transcript-mining/` | how the session transcripts were mined for every overlay write (`SUMMARY.md`, `overlay-writes.tsv`, `inline-writes/`) |

## Families and provenance (reference overlays, 2026-11-03)

| family | files | MB | produced by | clean rebuild |
|---|---|---|---|---|
| overlay-mp `vtex1/ps4` | 882 | 124 | byte copies of PS3 UI textures: 710 loose `build/main/vtex1`, 134 `dlc-patch13`, 11 `dlc-patch18`, 25 `goty-patch`, 2 `lab-trench-v1-7` | 882 match |
| overlay-r3 `sound1/streams` | 11 980 | 379 | byte copies: 11 637 `english-mp.psarc`, 79 `goty-speech-english.psarc`, 65 `goty-dlc.psarc`, 199 PS4 `u2data` streams | 11 980 match |
| overlay-r3 `sound1/banks` | 128 | 167 | 4 retail copies; 124 PS3 banks converted by `sound-banks/convert_banks.py` | 128 match |
| overlay-r3 `pak23/ps4` | 328 | 3 864 | stage pipeline conversions (cloud) + 10 session fixes; rebuilt by `pak23-levels` (plan.tsv) | 1 + 200 match, 36 base (= recorded pre-batch / pre-session state; step cloud-batches-r3 replays the 10-30 cloud batches), 81 equivalent |
| overlay-r3 `actor33/ps4` | 538 | 284 | ps4actor conversions (cloud) + 5 session rebuild batches | 0 |
| overlay-r3 `dc1/ps4` | 281 | 6 | DC conversions (cloud) + 9 session edits; `skel-retargets.bin` from retail | 1 match + 72 by `convert-dc1` (tools/dcconv); the dctools edit steps reproduce every checkpoint exactly once the converted net.bin / menu.bin / modules.bin base exists (that base, the cloud "netfix" merge, is still missing) |
| overlay-r3 `text1/ps4` | 66 | 12 | PS4 text banks + goty-patch MP strings, `text1-merge/merge_text1.py` | 66 match |
| overlay-r3 `vtex1`, `dc2` | 10 | 10 | EULA renders, emblem, particle modules | 0 (2026-11-03; since then `eula-pages` 7, and `dc-recipes` / `convert-dc2-part-modules` the 3 dc2 part modules) |
| overlay-r2 (`pak23` 427, `actor33` 33, `dc1` 16) | 476 | 2 277 | second conversion pass (cloud) + shade-npc copies; pak23 by `pak23-levels` | pak23: 295 match, 131 equivalent (all shadowed by r3) |
| overlay-port (`pak23` 160, `actor33` 680, `dc1` 3) | 843 | 1 096 | first conversion pass (cloud) + shade-npc copies; pak23 by `pak23-levels` | pak23: 138 match, 1 base, 21 equivalent |
| overlay-mp `actor33`, `pak23` | 5 | 13 | `convert_net.py` + 3 actor conversions; `net-ingame12.pak` retail copy | 1 match |
| `pak23_ps4.txt` x4 | 4 | 3 | `mkregistry.py` + lab_reg / apply_maps / air_emblem / shade_npc; final state by `registry-final` (line provenance) | 4 match |
| **total** | **15 541** | **8 234** | | **12 869 match = 82.8 % of files, 495 MB = 6.0 % of bytes; 4 differ, 2 668 missing** |

Everything in the "cloud" column was converted between 2026-10-25 and 10-30 in a Claude cloud sandbox
with `u3mp/paktools`; the command lines never reached this PC (details and remedies in `GAPS.md`).
The session fixes of 2026-10-31 .. 11-03 are all shipped as steps; those that only patch an existing
converted pak run once the conversion exists.

## Step order (steps/ORDER.txt)

1. `copy-ps3-vtex1`, `copy-ps3-speech`, `copy-ps3-sfx`, `copy-ps4-retail` (byte copies, sha256-checked)
2. `convert-levels-port`, `convert-levels-r2`, `convert-levels-r3`, `convert-actors-r3`, `convert-dc1`,
   (recipe 1.17.0: the stage rows convert with the level fixes the old in-place batches made, see
   `tools/fixes/pak23-levels/README.md`; the replay steps `lost-batches-r3` and `cloud-batches-r3` are retired;
   1.18.0: a Game of the Year disc without the DLC map packs gives `gompa-multi-shade-npc-ingame12` from goty-dlc.psarc,
   whose build plan.tsv accepts as `goty_sha256` in the row's note: before, a fresh GOTY-only import failed
   `convert-levels-port` on it; 1.19.0: every stage and sky row gets the map-colors2 pass as it is built, so PS3
   normal-map blends, gloss and stripes reach every level that needs them, not only the 8 paks the old `map-colors2`
   step was locked to; that step is retired; the Airstrip steps `orange-wall` and `excess-wall`, which edited
   air-multi-strip.pak by byte offset in an older converter's output and fail on the latest one, are retired too: the
   Airstrip strip level (the take-off cutscene scenery) is to be fixed in the converter;
   1.30.0: the level, character and net.pak fix-up steps are converter rules, so each pak is written once, already
   fixed: `dctools/ps4stage.cpp` writes shadow-only flags on every shadow blocker, leaves the own-lightmap-UV flag off
   instance submeshes with zero-lightmap triangles, collapses Facility's far shell (Prototype360), swaps Fort's
   stone-steps layers, gives the London train levels the retail sun and gives a PS3 blend from a normal map's blue
   channel its grey blend map (`dctools/normal_blend.cpp`: the former in-step map-colors2 pass, which rebuilt the
   finished pak; its vertex-colour and stripe cases matched no level and are not kept); `plan.tsv` builds every Shade Arena spawner pak
   from the shared 43-spawner source; `dctools/ps4mats.cpp` keeps the HUD mod icons' two largest mips; jobs.tsv's
   `am` rows build the character parts on retail material templates (the former actor-materials / hat-colour /
   airport-igc2 rebuilds). Steps removed: facility-collapse, skin-textures, borneo-water-jitter, map-colors-lightmap,
   borneo-grass-leaf, actor-materials, hat-colour, airport-igc2, shade-npc-paks, london-fade, map-lighting, vram-gap,
   hud-mod-mips; the water jitter, grass leaf, fade records and VRAM gap were already the converter's own output)
   `convert-dc2-part-modules` (runnable since 1.10.0: `tools/fixes/part-emitters`, the recovered batch45/batch48
   particle converter); `convert-banks`, `convert-text1` (runnable since 1.1.0)
3. `registry-pak23` (mkregistry)
4. session fixes of the DC / bin data in application order: `lab-registration`*, `elim-pic`*,
   `classic-netgames`*, `skins-net-names`*, `maps-batch-dc`*, `eula-menu-box`*, `hair-key`*,
   `eula-pages`, `coop-desc-fix`, `enemy-stall-option-defaults`, `coop-audit-option-defaults`, `coop-voice-all` (since 1.34.10 with the Fort co-op vox-mp.bin entries of the removed `coop-voice-fort`),
   `airport-igc3` (* = dctools steps: restored 2026-11-05, verified sha256-identical from their backups with `tools/dcconv/verify_dctools_chain.py`; maps-batch is now `maps-batch-dc` + `maps-batch-files`, and `eula-menu-box` follows `rpcn-menu-page`). No step patches a converted level or actor pak any more (recipe 1.30.0)
5. `registry-final` (pak23_ps4.txt of the four overlays, line provenance), `remove-rpcn-page` (1.16.0: no RPCN page
   in the game's menus; the launcher has the RPCN section), then `netgame-order-119` (recipe 1.14.0,
   `tools/fixes/netgame-order/netgame_order.cpp`, with_jobs dctools): the overlay net.bin netgame table and playlists
   rebuilt in the order of the player's DATA2 `net18.bin` (exactly PS3's netgames: count, order, names, maps, types;
   PS3 scalar values; PC-only netgames dropped; a PS3 map the PC lacks added with +0x94 = 1 when its main level is not
   registered), modules.bin net size word by module name. Maps kept off (1.35.0): a map whose levels the level step
   left out (`scratch/dlc-left-out-*.txt`) and that needs no map pack gets +0x94 = 1 and its netgames leave the
   playlists (indices kept); map-pack maps are kept off by the helper's content gates. Last, after every other net.bin
   step; those steps exit 0 on a table in this order (`net_is_ps3_order` in `dctools/net_edits.cpp`).
   The Lab maps (recipe 1.35.0, the owner's call): back in the import as on PS3 1.19 (listed, their netgames in PS3's
   playlists). From 1.15.0 to 1.34.x they were left out (no Lab maps on PC, from any source): a `remove-lab` step
   deleted the Lab level / actor paks and pictures and stripped the Lab registry blocks, and netgame-order hid every Lab
   map. That step is gone; the Lab level paks (`convert-levels-r3` 'labsrc' rows), the 48 Lab art groups
   (`convert-actors-r3`) and the 3 Lab map pictures (`copy-ps3-vtex1`) are made again. Their sources are the DATA2
   Lab packs (`build/main/lab-multi-01-7.psarc`, `lab-trench-v1-7.psarc`, optional: without them the rows they feed
   are left out and those maps stay off), `actor-parts-7.psarc` and dlc-patch13; the server download fetches the Lab
   packs again, and each server set keeps the Lab files (importer `recipe.cpp` DATA2_READS / server_part).
   In the game's own sync (Play Online, `u3import --server-only`) the steps that read a Lab pack run again only when
   those packs change: `convert-levels-r3` (the 55 'labsrc' / 'copy' Lab level paks), `convert-actors-r3` (the 48 Lab
   art groups), `copy-ps3-vtex1` (the Lab map pictures), `registry-final` (overlay-r3's Lab registry blocks, from
   `lab-trench-v1-7.psarc`) and `netgame-order-119` (the maps kept off). The Lab paks and pictures are new files (the
   game adds them to its index); the registry overlay-r3 `pak23_ps4.txt` (and net.bin / modules.bin when the maps kept
   off change) are files the game read at start, so the first sync that brings the Lab packs asks for a restart.
   Server text (recipe 1.36.0): `convert-text1` also merges the server's networking text banks of the game data
   (DATA2 `build/main/text1/<lang>.networking`, which PS3 reads instead of its own once online: Lab map names,
   playlists, store notes) into overlay-r3 `text1/ps4/<lang>.networking`: strings the bank lacks are added, "_"
   placeholders replaced, the game's own strings kept. The import has no server text (banks as before); the game's
   sync runs the step again, so the merged banks belong to that server's set.
   Server packs (recipe 1.36.0): the level steps (`convert-levels-port/-r2/-r3`) and `convert-actors-r3` read every
   pack the server's net18.bin lists (its level list: `<dir>/<name>-7.psarc`, the files under `<dir>`; its actor list:
   the flagged `actor33/<name>.pak`; `dctools/serverdata.cpp`). PS3 reads these before its own archives once online,
   so a plan or jobs row whose PS3 source the server gives with other bytes is built from the server's pak, every time
   the step runs with that game data; a pak equal to the game's own changes nothing. The Lab rows take their paks from
   the same list (no fixed pack names). The steps print what the server gives (given / Lab / other / same / no row);
   the outputs built from it belong to that server's set.
   Since 2026-11-12 these three steps are C++: `u3fix.exe <step>` (sources `tools/fixes/dctools/u3fix.cpp`, `dc.cpp`
   and the `.cpp` in each step's job folder), built into `u3mp/bin` by `tools/package_windows.sh`; the importer puts
   `u3mp/bin` on PATH. Their output is byte-identical to the Python versions they replaced (recipe version unchanged: no player needs a rerun).
   Since 2026-11-13 these steps are C++ too, each `u3fix.exe <name>` with its .cpp in the step's job folder: emblem-cap3,
   eula-menu-box (eula-box), orange-wall, excess-wall, enemy-stall-option-defaults (enemy-stall), coop-desc-fix
   (coop-desc), vram-gap, airport-igc3 (igc3-retargets + igc3-install), convert-text1 (text1-merge),
   coop-audit-option-defaults (coop-audit), registry-pak23 (registry-levels), registry-final, hair-key. Shared code:
   `dctools/psarc.cpp` (PSARC archives, the PS3 DC index) and `launcher-qt/native/json.h` / `inflate.h`. Each was run
   against its Python on copies of a saved import: the same printed lines and byte-identical files. Differences, all
   on error or rerun paths: a step that finds a problem stops before writing anything (the scripts had sometimes
   written part); orange-wall and excess-wall count as applied on a rerun when their own backup is the plan's input
   (later steps rebuild the pak, so the scripts failed there); an LZMA block in a PSARC stops with a message (the
   scripts tried lzma; Uncharted 3 archives use zlib).

Per-file order where several fixes touch one file (from the transcripts): `net.bin`: netfix -> lab_reg ->
elim_pic -> classic -> skins -> apply_maps -> hair_key -> coop_desc_fix -> coop_vox -> netgame_order (rerun
`classic` after any net.bin rebuild; netgame_order last). `modules.bin`: lab_reg -> elim_pic -> skins size table ->
apply_maps -> mk_rpcn -> apply_vo -> coop_vox -> netgame_order (net size word). `ss-multiplayer/*.bin`: ssfix ->
option_defaults -> option_defaults_2. `vox*.bin`: apply_vo -> coop_vox. Level, actor and net.pak files have one
writer each, their converter step.

## Timing (this PC, Python 3.15, NVMe)

* **Fresh import 1.8.0 (2026-11-06, through u3mp_import.py like a player, 12 threads, 10 workers): 56 min** for the
  recipe (3 337 s), about 99.3 % of the 14 801 files the game loads byte-identical (verify_output; 740 hidden files
  not built). Per step: convert-levels-r3 2 120 s (before the level fast paths: 247 paks), convert-banks 280 s (old
  encoder, removed in 0.10.113), convert-actors-r3 153 s, convert-dc1 120 s, london-fade 111 s, hat-colour
  ~105 s, map-colors2 79 s, levels-lab 69 s, cloud-batches 42 s, port 27 s and r2 20 s (were 529 s and 6 146 s in
  the 1.7.0 full build, which built the hidden paks), every other step under 30 s.
* Level fast paths: 11 large/medium r3 paks in 43 s instead of 90 s (same machine, 10 workers), all identical.
* Faster import (PR #54, 2026-11-28, GOTY, 12 threads): **482 s instead of about 760 s**, every file identical.
  The file hashes are remembered between the checks of one run and between runs (`_recipe/hashes.tsv`: size,
  modification time, SHA-256), so a step no longer hashes the same 3.9 GB again (coop-voice-fort 13 s instead of
  about 350 s); SHA-256 uses the CPU's SHA instructions when it has them (5x faster); the copy steps run on 8
  threads; zlib inflate is about 8 % faster. The level builder keeps its workers busy across batches (the next
  batch's rows start while the last long rows of a batch finish; the writes stay in row order).

* Clean rebuild of everything that can run: **96 s** (copy steps 13 s for 12 868 files / 495 MB; the rest is
  script steps failing fast for lack of converted bases). A second run on the same output: 37 s (copies
  verified by hash and skipped).
* Update-mode run on a copy of the reference overlays (8.2 GB): 56 s the first time (the manifest-state check
  hashes the files a step owns, up to 3.9 GB for the pak23 steps), 21 s the second time. Result: 15 537 of
  15 541 files untouched and identical; every script step reported "already applied" / "already at the
  reference state"; the 4 `pak23_ps4.txt` differ only because `registry-pak23` ran once before the
  reference-state check existed (it drops the lab34 lines that `lab-registration`/`maps-batch` add; on a
  complete overlay the step is now skipped). Test outputs were on `D:/1. PC Games/Uncharted-windows/u3-recipe-test*`
  and were deleted; the verify reports are in `test-results/`.
* Not measured (not runnable here): the conversion pipelines. From the batch timestamps the cloud passes took
  about a day each; `batch_hats.py` and `actor-materials/build.py` run for hours.

## Dependencies (recipe 1.1.0, verified 2026-11-05)

| what | version used | steps |
|---|---|---|
| Python | 3.15.1 (driver default `C:\Python315`), 3.14.10, 3.13.18 all work | all |
| numpy | 2.5.4 | `map-colors-lightmap` (verified: 14/14 paks = recorded md5_after), `map-colors2`, `wall-emblem`, `actor-materials`, `excess-wall`, `hat-colour`, `london-fade`; paktools `ps4actor`/`texcodec`/`bggeom` |
| Pillow | 13.0.0 | `eula-pages` (JPEG flip + q95 re-save is part of the reference bytes) |
| ffmpeg | 8.1.1 (msys2 clang64) | `eula-pages` (lanczos mips; 7/7 identical), `convert-banks` (MP3 decode for 95 banks; 8.1.1 and the original 6.1.1 give identical banks) |

A step whose `python:` need is missing in the driver's interpreter is skipped with a message; run the driver with a
Python that has numpy + Pillow (the patcher should bundle one). ffmpeg is looked up in `RECIPE_FFMPEG`, PATH and
`C:/msys64/clang64/bin/ffmpeg.exe`; without it `eula-pages` writes equivalent pages and `convert-banks` skips the MP3 banks.
`gather_tools.py` no longer re-gathers `map-colors`, `eula-batch`, `sound-banks`, `text1-merge` (maintained in `tools/fixes`).


## DC tools (2026-11-05)

* `tools/fixes/dctools/common.py`, `dcedit.py`, `dcsyms.py`: the original DC reader / append-only editor / symbol inserter (the project's own u3mp/dctools; the originals are kept in `tools/dctools-recovered/` with the other 20 scripts of that folder). Steps that import them name `with_jobs: ["dctools"]` (the driver renders that job too and puts it on PYTHONPATH).
* `tools/dcconv/dcconv.py`: PS3 -> PS4 DC converter. `learn` aligns PS3/PS4 pairs object by object and keeps a layout per object key; `convert` lays a PS3 module out from the learned schemas; `test` compares with reference files. `schema-oldconv.json` (shipped) holds the layouts of the 2026-10-27 cloud conversions; the retail schema is learned on the user's PC from the PS3 disc and PS4 Collection DC modules (about 10 minutes, cached in `work/_dcconv/`).
* `tools/dcconv/verify_dctools_chain.py --project <P> --test <dir on D:>`: reruns every dctools step from its backup and compares with the next checkpoint (29 checks). `make_convert_list.py` regenerates `fixes/dcconv/dc1-convert.tsv`.
* `dc-recipes` (step 085, `tools/fixes/dcconv/apply_recipes.py`): rebuilds every DC file `convert-dc1` does not reproduce - the merged modules (net.bin, menu.bin, modules.bin, medals, looks, scenes, vox*, weapon-*, net-always-loaded(.dci), ss-coop-adv-fort, dc2 part modules, overlay-r2 / overlay-port DC) and 80 ss / ai / render-settings conversions - from `tools/dcconv/dc-recipes.json.gz` (`dcrecipe.py`: copy ops over the user's PS4 retail and PS3 1.19 files, pointer slots, 5947 literal bytes in all). `make_recipes.py` regenerates the recipes from the reference overlays. With convert-dc1 and the option-default fixes this gives 302/303 dc1+dc2 files sha256-identical (+ skel-retargets.bin from airport-igc3).
