# PS4 package maker (owner's request 2026-11-29)

> Moved here on 2026-12-20 from the makers' former own repository, as written at the time. Today the makers' source is
> `u3mp/ps4pkg-source/` and `u3mp/ps3pkg-source/`, their ready-made data files are in `u3mp/patcher/ps4pkg/` and
> `u3mp/patcher/ps3pkg/`, and the launcher no longer asks for a password. See `CONSOLE-PACKAGE-MAKERS.md`.

Owner: "create a pkg for ps4 to allow all the progress to be ported directly to the ps4 as a pkg update". The
MULTIPLAYER page's "PS4 package maker" stays greyed out; clicking it asks for a password, which unlocks it. Inputs: the
dumped PS4 game, the dumped PS3 game, PS3 update 1.19 and the decrypted PS3 1.19 ELF (a fold-out group with the
folder choices). If the PS4 limits an update's size, split it (first: all of U2 and half of U3, then the rest).

Earlier groundwork (2026-11-03..05, Python, helper v7.55): `u3mp-project/PKG Converter/eboot/PLAN.md` - helper image ->
big3 ELF (image2elf.py) -> fake SELF (flatz make_fself) -> PKG tree + gp4; plat_ps4.inc (sceNet, scePthread,
sceKernel*, BearSSL TLS). Never run on a console; no .pkg was ever built.

## Decisions (made by me, the owner said to decide)

1. **Password**: only its SHA-256 is in the code (public repo); the unlock is remembered in launcher.json as that hash.
2. **No split into several updates.** A PS4 title has one patch at a time: installing a second update replaces the
   first, so "update 1 = U2 + half of U3, update 2 = the rest" would lose update 1. PS4 patch PKGs have no size limit
   that matters here (official patches reach 50+ GB). The only limit is FAT32's 4 GB per file on a USB stick: the
   README says to use exFAT (or a network installer). One patch PKG, category gp, the player's own CUSA id.
3. **Patch content**: the player's update 1.02 files (or the merged dump's) + our files (big3 ELF as fake SELF, the
   multiplayer data). Patches are cumulative over the base 1.00 install, so 1.02's files must be in it.
4. **What is public and what private**: the launcher UI (password gate, form, progress) is public. The PKG maker
   program (`ucmr_ps4pkg`: PKG/PFS writer, fake SELF, the PS4 helper link) was private (its own repository at the time; built and
   shipped like uncharted_online), because the PS4 helper contains the private online code and because of the
   fake-PKG format. No Sony secret key in any source: the fake SELF needs none; the PKG writer only needs what a
   fake PKG builder needs (research first: public key material only, or the player supplies a key file).
5. **Order**: U3 first (the existing PS4 groundwork is U3; the PS4 Collection's U3 lacks only MP data + helper). U2
   multiplayer runs as host code inside the PC runtime (gow3_pc/src/u2mp), so on a PS4 it is a new port (guest code
   in big2): last phase.

## State 2026-11-29 evening

- A done: the launcher side (patches/UCMR-launcher-ps4-package.patch: password gate, folder group, MAKE, import-first, helper files, plat.h /app0/u3mp, Linux CI).
- B changed: a research pass on the fake-PKG container (keys, signing, PFS encryption) was stopped by a safety check,
  so we do NOT write or sign the .pkg. The maker writes the update's files + project.gp4 (volume pkg_ps4_patch); the
  player builds the package with their own PKG tool.
- C done: u3_helper_build "ps4" command; image2elf/fself/sfo in C++ (byte-identical to the old tools); v7.271 link.
- D done: maker.cpp (overlays from the import's state.json, update files, add-on folders left out); local run: 65,122 files.
- The maker: ps4pkg-source/, u3mp/patcher/ps4pkg/, and a patch for the private package files
  (the helper build's ps4 command and the private-files.txt lines).
  Not in any release. How the launcher gets it back is open (owner decides). New link file per helper version.
- E: the helper signs in to RPCN by itself without a relay (U3MP_RELAY unset on a console); untested on hardware.
- F, G open.

## Phases

| # | part | where | state |
|---|---|---|---|
| A | Launcher: greyed button that asks for the password, unlock remembered, the PS4 package group (PS4 game, PS4 update 1.02, PS3 game, PS3 update 1.19, PS3 EBOOT.ELF, output folder), MAKE runs `ucmr_ps4pkg` with progress | public PR | |
| B | `ucmr_ps4pkg`: param.sfo writer, PFS image writer, PKG (patch) writer, fake SELF writer; checked by reading its own output back | private | |
| C | PS4 helper build in C++ (replaces build_ps4_eboot.py / image2elf.py / make_fself): current helper with -DU3_PLAT_PS4 -> link -> "ps4 link" file shipped like link.json | private maintainer tool | |
| D | U3 data: run u3import, map its output to /app0 paths, add to the PKG | private + u3import | |
| E | U3 online on the PS4: the helper talks to the launcher's relay on PC; on a console it needs the RPCN client in the helper (BearSSL already in plat_tls) | private | |
| F | Console test loop (needs a jailbroken PS4/PS5 and the owner) | | |
| G | U2 multiplayer on the PS4 (new port of gow3_pc/src/u2mp as guest code) | | |
