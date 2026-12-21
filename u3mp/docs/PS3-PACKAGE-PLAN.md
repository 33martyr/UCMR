# PS3 package maker (owner's request 2026-12-01)

> Moved here on 2026-12-20 from the makers' former own repository, as written at the time. Today the makers' source is
> `u3mp/ps4pkg-source/` and `u3mp/ps3pkg-source/`, their ready-made data files are in `u3mp/patcher/ps4pkg/` and
> `u3mp/patcher/ps3pkg/`, and the launcher no longer asks for a password. See `CONSOLE-PACKAGE-MAKERS.md`.

Owner: "the ps3 pkg will ... replace all the code that tells the game that it's using PSN for matchmaking and all of
online, so it can use RPCN instead, for us to have crossplay". A package made today carries today's launcher progress;
one made after a launcher update carries the newer code. Separate rows for Uncharted 2 and Uncharted 3. Not in any
release yet. Nothing goes to the public UCMR repository: launcher changes live here as a patch.

## What the PS3 games use PSN for (from the 1.19 / GOTY import tables, `maintainer-tools/research/ps3pkg`)

- **U3 1.19** (BCES01670 / BCUS98233 / ...): rooms and parties run on the community session server (TCP, messages
  301..326, reached by DNS), not on NP Matching2 (only sceNp2Init/Term and Matching2 Get/ClearEventData are imported).
  PSN is used for: sign-in state and NP ID (sceNpManager*), the login ticket (RequestTicket2 / GetTicket), friends,
  presence and messages (sceNpBasic*), peer-to-peer signaling (sceNpSignaling*), NP ID lookup (sceNpLookup*), the
  bandwidth test (sceNpUtilBandwidthTest*), and P2P sockets (sys_net SOCK_DGRAM_P2P, game traffic on vport 3233).
- **U2 GOTY** (NPUA80698): the same set plus the whole NP Matching2 room API (27 functions: contexts, servers, worlds,
  create/join/leave/search rooms, room and member data, kick, owner, room messages, ping info), sceNpScore, sceNpTus.

On RPCS3 these calls already reach RPCN (RPCS3 emulates PSN with RPCN). On a real PS3 they reach Sony's PSN, where
PC players are not. So the package carries **our own RPCN client inside the game** and points those imports at it.

## How (decisions)

1. **One PPU network layer for both games** (`u3mp/ps3pkg-source/ppu/`, "ps3net"): C++ built with clang as 64-bit
   big-endian PowerPC ELFv2 (`--target=powerpc64-unknown-none-elf -mabi=elfv2 -mcpu=ppc64 -mno-altivec -fno-pic`,
   freestanding, no exceptions / RTTI), linked by ld.lld at a fixed address (0x01800000; both games' images end below
   0x01500000). 32-bit PowerPC code was tried first and dropped: on the Cell in 64-bit mode its carry, `lwz`
   zero-extension and record-form compares give wrong results. BearSSL (third-party C, kept as is) gives TLS to RPCN.
   The blob is a prebuilt file shipped in the launcher's private package files, rebuilt with every launcher update, so
   a package made later carries the newer layer.
2. **Glue between the game and the layer**: PS3 games are 64-bit PPU code with 32-bit pointers. A few lines of
   assembly inside C++ (`glue.cpp`) do the rest: a hooked stub branches to a per-hook entry that keeps the stub
   contract (r2 saved at 40(r1)), builds a frame holding r3..r10 and a marker, then dispatches (the layer starts on
   the first call). `rt::orig` passes the exact 64-bit registers on to the original import, and a ninth argument
   the game passed on its stack (112(r1)) as well; calls out to game / system code load r2 from the target's OPD
   {u32 code, u32 toc}. The cellSysutilCheckCallback hook gives the layer
   its per-frame tick.
3. **Injection** (host side, `ucmr_ps3pkg`): the decrypted 1.19 ELF has three empty PT_LOAD entries. The maker fills
   two: our code + read-only data (R E) and our data + bss (RW). It fills the blob's import table (NID -> the
   game's stub-table slot address, found through the ELF's PRX parameter block / library stub entries) and points
   each hooked import's stub code at our glue entry (`b entry`). Imports the game does not have are skipped. No
   game code is copied: we only change stub entry instructions and add our segments.
4. **What the layer replaces** (only while the layer is active; see 6):
   - sceNpManager*: status (online once RPCN login succeeds), NP ID / online name, account region, languages, rating /
     chat flags, network time, callbacks, tickets (RPCN RequestTicket), sub sign-in refused.
   - sceNpBasic*: friend list and presence from RPCN, messages (send / receive / attachments) through RPCN messages,
     events, handler; GUI calls (SendMessageGui, ProfileCallGui, AbortGui) answer "cancelled" (no system UI).
   - sceNpSignaling*: contexts, handlers, ActivateConnection by NP ID, connection status / info / peer net info,
     terminate - implemented like RPCS3's signaling on the wire (RPCN RequestSignalingInfos, notification 12, the
     CONNECT / CONNECT_ACK / PING / PONG / FINISHED / INFO packets that our PC helper's pl01 already speaks).
   - sys_net P2P sockets (SOCK_DGRAM_P2P; STREAM_P2P is refused for now): virtual sockets (descriptors 992..1007) over
     one plain UDP socket on port 3658 (3659.. if taken), framed like RPCS3: a **little-endian** header {u16 dst vport,
     u16 src vport, u16 flags (1 datagram)} + data, as RPCS3 (x86) writes it and our helper reads it; the game's
     `sockaddr_in_p2p` stays big-endian {u8 len, u8 family, u16 port, u32 addr, u16 vport, u8 zero[6]}. Signaling
     rides the same socket ({u16 LE 0, u8 1} + the 72-byte "SIGN" packet), and so does the RPCN address ping to UDP
     3657. So a real PS3 with the package looks like an RPCS3 peer to PCs and to RPCS3. Every other socket call passes
     through.
   - sceNpLookup*: lookups answered locally from the online name. sceNpUtilBandwidthTest*: a finished test with
     fixed good numbers. sceNpMatching2* (U2, `np_matching2.cpp`): the room API over RPCN's Matching2 commands
     (12..17, 19..21, 23, 25, 62; notifications 0..4 and 9), callbacks and event data as the SDK gives them;
     GrantRoomOwner / KickoutRoomMember answered locally (RPCN has no such command); the silent owner change after
     the owner leaves becomes a RoomOwnerChanged event. Rooms use signaling type NONE: U2 connects members through
     sceNpSignaling itself.
   - sceNpTus* (U2, `np_tus.cpp`): title user storage over RPCN's TusSetData / TusGetData (commands 45 / 46, the
     same storage RPCS3's own client uses), so U2 syncs its multiplayer player data: title and transaction contexts,
     SetTimeout (at least 10 s, on either), blocking SetData (data in several parts is sent once complete) and GetData
     (SceNpTusDataStatus filled as the SDK gives it; data beyond recvSize comes with the next GetData). RPCN errors
     become the SDK's server errors as in RPCS3. SetData's ninth argument (an "only if unchanged" condition, on the
     stack) is not passed on to RPCN.
   - U2's other extras: avatar URL from RPCN, no custom invitations, peer NAT info answered at once (type 2);
     leaderboards (sceNpScore) and title small storage are refused at the title context / request ("not
     available").
   - Not replaced: sceNpInit / sceNp2Init / Term, trophies, DRM / entitlements (DLC licences), commerce, cellNetCtl.
5. **RPCN settings, in the game** (owner, 2026-12-19): the maker takes no RPCN data. The game's main menu gets an
   "|R2| RPCN" prompt next to Options / Credits (U3: `menu.cpp` swaps four methods of the prompt bar's source, whose
   method table the maker finds with `find_prompt_table` and writes into `rt::Config::prompt_table`. U2 has no such
   bar: its main menu panel's one-entry help bar ("|T| Credits", bottom left) gets the "|R2| RPCN" entry instead, by
   four swapped slots of the panel's method table, `find_help_bar`, `rt::Config::help_bar`; a game where neither is
   found opens the menu with R2 + SELECT). R2 opens the RPCN page (U3 `page.cpp`, U2 `page_u2.cpp`): a page of its
   own in the game's menu, in the Options page's box, built by the game's own page builder functions (the maker finds
   them, `find_menu_page`, `rt::Config::page`), titled RPCN, with the rows Community DNS Server, RPCN Server, RPCN
   Username, RPCN Password, RPCN Token, Login and Server/Account Status (value on the right, like the Profile page's
   Clan Tag). U2's page copies the Options page record and the Stats page's list (sized to the seven rows, all in
   the normal row colour, no left badges) and answers the list through its own source methods; the game objects are
   allocated from a memory pool of the layer's own, pushed onto the game's pool stack while the page is built (the
   menu's pool is full after start-up). A press on a field opens the on-screen keyboard, Login saves and signs in.
   Where the page is not found R2 opens the same settings as the system's message dialog and on-screen keyboard
   (`rpcn_menu.cpp`): Yes walks
   through the fields (prefilled; cancel keeps a value). The layer saves `USRDIR/ucmr/rpcn.cfg` (`user`,
   `password` only in RPCS3's derived 64-hex form, `token`, `host`, `port`, `dns`) and signs in at once
   (`rpcn::restart`). The prompt shows the status: the account name once signed in, else "not signed in", "signing
   in", "wrong password"...
   **DNS**: the "DNS" field is the community server's DNS address. The game's own lookups (`gethostbyname`, `dns.cpp`)
   go to it, as a console with that DNS server in its network settings would resolve them; with none set, or no
   answer, the console's resolver answers. The layer's own RPCN lookup keeps the console's resolver (a dotted-quad
   RPCN host is used as is; `ip=` from older packages is still read as the fallback).
6. **PSN is never used**: the layer owns NP from the start, with or without an account. Without one the game sees a
   console that is not signed in, until the R2 RPCN menu adds an account. For an RPCS3 test of the layer itself: set
   RPCS3's "PSN status" to Disconnected for the game, so only the layer talks to RPCN.
7. **Output and version names** (owner): the PS3 package is named `1.19YYYYMMDDHHMM` and the PS4 one
   `1.03YYYYMMDDHHMM` (local time of the MAKE), so several packages a day never share a name. The PS3 maker writes one
   file, straight into the folder the player chose (no folder of its own, nothing next to it):
   `<CONTENT ID>.pkg` (Content ID `<prefix>-<TITLE ID>_00-V119YYYYMMDDHHMM`; U2: `...-V110...`, the GOTY update's
   APP_VER 01.10), a PS3 package of the unsigned kind, which needs no key (its data is scrambled with a SHA-1 stream
   seeded by its own digest). PS3HEN, custom firmware and RPCS3 (File > Install Packages) install it over
   `dev_hdd0/game/<TITLE ID>`. It holds:
   - `PARAM.SFO` (the player's installed update's, category GD, APP_VER kept);
   - `USRDIR/EBOOT.BIN` (the patched ELF as a signed NPDRM SELF, `u3mp/ps3pkg-source/selfsign.h`: key revision 0x000A, free licence, keys read from RPCS3's key files and the loader's curve table `ldr_curves`, both fetched by the launcher at fixed commits and checked by SHA-256, none in the source; PS3HEN, custom firmware and RPCS3 start it. Without those inputs: in a fake SELF, unsigned, which only RPCS3 and some custom firmware start);
   - `USRDIR/ucmr/build.txt` (no rpcn.cfg: installing a package keeps the one the game wrote).

   The maker's log is the launcher's own `ps3pkg-<game>.log` (in its user folder), not a file in the chosen folder.
8. **Launcher** (UCMR `launcher-qt/native` core.cpp / pages.cpp; UCMR builds the maker from this repository with `tools/console_makers.sh`): the MULTIPLAYER page's Crossplay card gets two PS3 rows,
   "PS3 package maker - Uncharted 2" and "... - Uncharted 3", next to the PS4 row; same password gate as the PS4 row;
   a fold-out with the output folder only (no RPCN fields: see 5). The package is made from the player's own PS3 copy,
   the one the multiplayer import uses: its installed update (newest version, never another title's) and that
   update's decrypted EBOOT. With no copy known, MAKE asks for it as the import's setup takes it (a folder, or a package
   with its RAP licence) and stores it there. The rest is the import's own preparation: the title's newest update is
   downloaded from Sony when no install of it is there, and its EBOOT is decrypted with the keys from RPCS3's key files.

## Files

| Path | What |
|---|---|
| `u3mp/ps3pkg-source/` | host maker `ucmr_ps3pkg` (request.json in, `@PS3PKG` progress lines out) and `ps3pkg_tool` (imports, inject, sfo) |
| `u3mp/ps3pkg-source/ppu/` | the network layer: `rt.*` runtime + glue, `tls/` BearSSL bridge, `rpcn.*` client, `np_*.cpp` replacements, `p2p.cpp` |
| `u3mp/patcher/ps3pkg/` | shipped files: `ucmr_ps3pkg.exe`, `ps3net.bin` (the layer) |
| `patches/UCMR-launcher-ps3-package.patch` | the launcher side (applies after the PS4 patch) |
| `u3mp/ps3pkg-source/launcher-test/rpcs3-install-package.ps1`, `rpcs3-restore-package.ps1` | put a made package into RPCS3 for a test (backs up the EBOOT and the game's custom config, sets PSN status Disconnected) and undo it |

## Not verified on hardware

Nothing here has run on a real PS3. The RPCS3 test (PSN status Disconnected) checks the layer, RPCN and P2P framing;
real-PS3 differences (lv2 sys_net, memory headroom, whether UDP 3658 is free) can only be found on a console.
