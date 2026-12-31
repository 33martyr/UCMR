# ps3pkg-source

The PS3 package maker `ucmr_ps3pkg` and the PS3 network layer ("ps3net") it puts into the game. Design and decisions:
`../docs/PS3-PACKAGE-PLAN.md`. Host code is plain standard C++17 (std::filesystem only; Windows, Linux, macOS); it reuses
`sfo.h/.cpp` and `json.h` from `../ps4pkg-source`. It writes the .pkg itself, of the unsigned kind (no keys, no signature). The package's EBOOT.BIN is signed when the
request names RPCS3's key files and the player's loader curve table (`selfsign.h`); no key is part of this source.

## Files

| File | What it does |
|---|---|
| `ps3elf.h/.cpp` | The decrypted EBOOT (ELF64 big-endian PPC): program headers, imports (PRX parameter block 0x60000002 -> library stub entries -> NID table + stub-table slots), stub code per slot, the SELF / ELF comparison with the installed `USRDIR/EBOOT.BIN`, the layer image (`Layer`), and `inject`. |
| `pkgfile.h/.cpp` | The PS3 package file of the unsigned ("debug") kind: header, five metadata records, the item table, names and file bytes, the data area scrambled with a SHA-1 key stream seeded by the package's own digest. `write_pkg` writes one, `read_pkg` reads one back for the checks. No keys: the retail kind (AES, signatures) is not handled. |
| `fakeself.h/.cpp` | The package's EBOOT.BIN: the patched ELF inside a SELF of the unsigned ("fake signed", debug attribute 0x8000) kind, because a console starts only SELF files (a bare ELF ends in error 80010017). Nothing is encrypted or signed and no key is used. The identity record, the version record and the control records (with the NPDRM record) are copied at make time from the installed update's own EBOOT.BIN, where they are plain; none of them is in the source. The NPDRM record's three check values are written in the keyless form a fake SELF carries (digest, its complement, and that XORed with 0xAA and the licence key of unsigned programs); the signed form in a fake SELF ends in error 80029534. |
| `selfsign.h/.cpp` | The package's EBOOT.BIN as a signed NPDRM SELF, which PS3HEN, custom firmware and RPCS3 start: the NPDRM keys of firmware 3.55 (key revision 0x000A, the newest whose private key is public), free licence, the NPD record naming the package's content id and `EBOOT.BIN`, metadata and sections encrypted, every section hashed, the header signed (ECDSA on the loader's curve), and the NP signature after the data. The app info, control flags and NPD app type are taken at make time from the installed update's own EBOOT.BIN. The keys are read from RPCS3's `key_vault.h` / `key_vault.cpp` (request `rpcs3_keys`, the folder the launcher keeps them in) and the curve from the loader's curve table, the file scetool reads as `data/ldr_curves` (request `ldr_curves`; RPCS3 has no loader curves, so the launcher fetches the file at one fixed commit of webMAN MOD's repository and checks its SHA-256, or uses the player's own `ps3/ldr_curves`). `check_signed_self` checks the result before it is written. Without the two inputs the maker writes the fake SELF. |
| `selfcrypto.h/.cpp` | AES (ECB, CBC, CTR), AES-CMAC, HMAC-SHA1 and ECDSA on the PS3's 160-bit curves, written from the standards, for `selfsign`. |
| `sha1.h/.cpp` | SHA-1 (FIPS 180-4) for the package file. |
| `maker.cpp` | `ucmr_ps3pkg --request request.json`: checks the inputs, injects the layer, writes the package folder; `@PS3PKG {json}` progress lines (step, note, error, pkg), exit code 1 with an `error` line on failure. |
| `ps3pkg_tool.cpp` | `imports <elf>`, `layer <ps3net.bin>`, `inject <elf> <layer> <out> [u2/u3/tlou] [title] [build] [version]`, `verify <elf> <patched> <layer>` (round trip), `eboot <elf> <EBOOT.BIN>`, `sfo <PARAM.SFO>`. |
| `glue_test.cpp` | Host test: runs the hook path of an injected EBOOT on a small 64-bit PowerPC interpreter (see Verification). |
| `build.sh` | `sh build.sh` builds `ucmr_ps3pkg`, `ps3pkg_tool` and `glue_test` (`clang++ -std=c++17 -O2 -Wall -Wextra`, no warnings); `--install` copies `ucmr_ps3pkg` and `out/ps3net.bin` into `../../patcher/ps3pkg/`. |
| `ppu/build_ppu.sh` | Builds the layer: `out/ps3net.elf` (symbols) + `out/ps3net.bin` (what the maker reads). `--smoke`: `out/ps3net-smoke.*` from rt + glue + crt + smoke.cpp only. Fails if r13 is ever written or an instruction the Cell PPU lacks appears. |
| `ppu/rt.h` | The runtime interface the layer codes against (also implemented on the PC by `rt_host.cpp` for tests). |
| `ppu/rt_hook.h` | `UCMR_HOOK(nid, fn)`: hook record, typed thunk, entry stub (see "Hooks" below). |
| `ppu/glue.cpp` | Assembly inside C++: the layer header, `ucmr_hook_common` (game -> hook), `ucmr_call8` (-> game / system function via its 8-byte descriptor), `ucmr_sc8` (lv2 system call), `ucmr_thread_code` (new PPU thread); `ps3net_start` once; the stack walk `rt::orig` uses. |
| `ppu/rt.cpp` | rt.h on the PS3: strings, printf subset, log (TTY syscall 403 + `USRDIR/ucmr/ps3net.log`), 512 KiB first-fit heap, time, `Lock` (lwarx / stwcx.), threads, sys_net sockets, cellFs files, imports / orig / syscalls, `on_frame` + the cellSysutilCheckCallback hook. |
| `ppu/crt.cpp` | memcpy / memmove / memset / memcmp / strlen, new / delete on our heap, `__cxa_pure_virtual`. |
| `ppu/link.ld` | Fixed address 0x01800000: RX segment (header first, code, rodata), RW segment 64 KiB aligned (data, hook records, import table, config, TOC, bss). |
| `ppu/menu.cpp` | The "\|R2\| RPCN" prompt in the main menu's prompt bar: swaps four methods of its source (last index, text, button, event; `rt::Config::prompt_table`, found by the maker's `find_prompt_table`) through pseudo-NID hook records, and reads the R2 press in a cellPadGetData (0x8b72cda1) hook (R2 + SELECT where the game has no known prompt bar). |
| `ppu/rpcn_menu.cpp` | The RPCN settings: the on-screen keyboard for a field of the RPCN page, saving and signing in; and, where the game has no RPCN page, the whole menu as a message dialog with DNS, RPCN Server, Account, Password, Token and Status, then the on-screen keyboard per field; saves `rpcn.cfg` and restarts the RPCN client. Hooks cellSysutilRegisterCallback (0x9d98afa0) so the keyboard's events reach us and not the game. |
| `ppu/page.cpp` | Uncharted 3: the RPCN page R2 opens, a page of its own in the game's menu. It is built once by the game's own page builder functions from a copy of the Options page's record (the box) and of the Profile list's widget record (rows with the value on the right), with a title object of its own that reads "RPCN"; the Options and Profile pages are not changed. Rows: Community DNS Server, RPCN Server, RPCN Username, RPCN Password, RPCN Token, Login, Server/Account Status (OK or ERROR for each). Its list asks our source function through one entry of the game's list source table; the game's addresses come from the maker (`find_menu_page`, `rt::Config::page`). Without them (Uncharted 2) R2 opens the system dialogs of `rpcn_menu.cpp`. |
| `ppu/dns.cpp` | gethostbyname (0x71f4c717): the game's lookups go to the DNS server set in the R2 RPCN menu (one A query over UDP 53), else the console's resolver. |
| `ppu/tlou.h`, `tlou_net.cpp`, `tlou_rooms.cpp` | The Last of Us: the game's own connections (names, web server, small services) and its session server, all answered inside the layer (see "The Last of Us" below). |
| `ppu/m2_wire.h` | The RPCN room messages' building blocks, shared by `np_matching2.cpp` and `tlou_rooms.cpp`. |
| `ppu/smoke.cpp` | Smoke layer: hooks sceNpManagerGetStatus (0xa7bff757) and logs the first three calls, logs the config at start and the first frame. |
| `out/` | Build and test output (not in git). |

The network layer itself (`ppu/rpcn.*`, `ppu/np_*.cpp`, `ppu/p2p.*`, `ppu/sig*.*`, `ppu/tls/`, `ppu/rt_host.cpp`) is
documented with its code.

## Why 64-bit code (and not ppc32)

The PPU always runs in 64-bit mode. 32-bit PowerPC code is not safe there: `addc`/`adde` take the carry from bit 63, so
every `uint64_t` add / subtract of the ppc32 code is wrong (clang emits `addc 4,6,4; adde 3,5,3` for `a + b`); record
forms compare 64-bit results; `lwz` zero-extends, so `p[i]` with a negative `int i` read from memory gives an effective
address above 4 GiB (`lwz 4,0(4); lbzx 3,3,4`); `divwu` leaves the upper half undefined. So the layer is built as native
64-bit code: `--target=powerpc64-unknown-none-elf -mabi=elfv2 -mcpu=ppc64 -mno-altivec -fno-pic`, freestanding. Pointers
and `size_t` are 64-bit in our code (as in the PC test build); every address is below 4 GiB, and game / system
structures keep 32-bit addresses (`uint32_t`, `rt::ptr`, `rt::addr`). ELFv2 rather than the PS3's own ELFv1 flavour
because ld.lld does not route `bl` through ELFv1 function descriptors (every call landed in `.opd`); register use is the
same (r1 stack, r2 TOC, r13 thread pointer never written, r14..r31 / f14..f31 / cr2..cr4 callee-saved, LR at 16(r1) of
the caller's frame), and the glue speaks the game's convention at the edges.

## The layer image (`out/ps3net.bin`)

`llvm-objcopy -O binary` of `ps3net.elf`: the bytes from the image base to the end of the RW segment's file data (the
gap between the segments is zeros; bss is not in the file). The maker also accepts `ps3net.elf`. It starts with the
header (`ppu/glue.cpp`, all u32 big-endian):

| Offset | Field |
|---|---|
| 0x00 | `UCMRNET1` |
| 0x08 | format version (1) |
| 0x0c / 0x10 | image base (0x01800000) / RX end |
| 0x14 / 0x18 / 0x1c | RW start (64 KiB aligned) / RW end in the file / RW end in memory (with bss) |
| 0x20 / 0x24 / 0x28 | hook records start / end / record size (24) |
| 0x2c / 0x30 | import table / its capacity (1024) |
| 0x34 / 0x38 | `rt::Config` / its size (48) |
| 0x3c | our TOC base (r2) |

- Hook record (section `.ucmr_hooks`): `u32 nid, u32 entry, u32 slot, u32 flags, u64 thunk`. The maker fills `slot`
  (the game's stub-table slot of that NID, 0 = not imported) and `flags` (1 = stub patched).
- Import table: `u32 count, u32 0`, then `{u32 nid, u32 slot}` x count, sorted by NID: the game's whole import list
  (455 for U3 1.19, 465 for U2). `rt::import` / `rt::has_import` / `rt::orig` binary-search it and call the function
  descriptor the game's loader wrote into the slot.
- `rt::Config`: `u32 game` (2 / 3, 4 = The Last of Us), `char title_id[10]` at 4, `char build[16]` at 14 (YYYYMMDDHHMM), `char
  layer_version[16]` at 30.

## Injection (`ps3elf.cpp`)

The retail executables (U3 1.19 and U2 GOTY alike) end in three empty PT_LOAD entries with flags 0x4, 0x6 and
0x06600006, all at offset = end of the last segment's file data; the section header table ends the file. Every
injected ELF must keep these layout rules (`layout_problems()`, checked on input and output; the maker refuses to
write a file that breaks one):
1. PT_LOAD file offsets never decrease in table order;
2. non-empty PT_LOADs come first, ascending in memory, not overlapping;
3. every empty PT_LOAD's offset is the end of the last non-empty PT_LOAD's file data;
4. all segment data lies before the section header table, which ends the file;
5. non-empty PT_LOADs carry the PS3 access bit 0x400000, like the game's own 0x400005 / 0x600006;
6. p_offset and p_vaddr agree modulo p_align;
7. TLS and the parameter segments lie inside a non-empty PT_LOAD.

The first version broke rules 1, 3, 4 and 5 (flags 5 / 6, the third empty entry left at the old end, our data after
the section headers), and RPCS3's loader printed "Unexpected segments state" right after the process parameters
("ppc seg" is a field of sys_process_param). The changes to the player's decrypted ELF, nothing else is touched:
1. the first two empty PT_LOADs (flags 4 and 6) become `LOAD` (base, RX size) and `LOAD` (RW start, file size,
   memory size incl. bss), align 0x10000, with the game's own segment flags (0x400005 / 0x600006); the third empty
   entry keeps its flags (0x06600006) and gets the new end-of-data offset;
2. the RX and RW bytes are appended at 64 KiB aligned file offsets, then a copy of the section header table (8-aligned);
   e_shoff points at the copy, the old table's bytes stay where they were (unreferenced);
3. each hooked import's stub (`li r12,0 / oris r12,r12,hi / lwz r12,lo(r12) / std r2,40(r1) / lwz r0,0(r12) /
   lwz r2,4(r12) / mtctr r0 / bctr`, slot = hi<<16 + signed lo) gets `b <entry>` as its first instruction. Beyond
   +-32 MiB the first four become `lis r12 / ori r12 / mtctr r12 / bctr` (only r12 and ctr, volatile at a call).
Imports the game lacks are skipped (reported); a hooked import whose stub is not found is an error; several stubs for
one import are all patched (reported). Errors also for: not an ELF64 BE PPC, no PRX block, fewer than two empty
PT_LOADs (an already patched ELF), the layer overlapping a game segment (memory size), more imports than the table holds.

## The game's memory plan (`ps3elf.cpp`, `find_memory_plans`)

Both games plan all of the console's user memory in named budgets ("ALLOCATION_..."). At start they take the memory in
use as "code and data" and stop (a trap: a real console returns to the XMB, with nothing on screen) when that is above
the "code and data" budget. Sony's builds leave only a few 64 KiB pages spare there, and the layer's two segments
(960 KiB) are in use at start too. So the maker moves the layer's size, rounded up to whole MiB, into "code and data"
and takes it from another budget. Everything is found by name in the player's executable; no address or size is in
the source.

- **Uncharted 3** fills its table in code. The maker changes the `lis` that sets each size: "code and data" up; the
  hidden loading heap, the I/O memory that holds it and the user memory that holds that, down. This is what the game's
  own code does for a development console whose system software takes more. The game also checks that every group of
  budgets adds up. The hidden loading heap's `lis` sets three budgets of the debug memory as well, so the debug
  memory's free budget grows by what those give up.
- **Uncharted 2** keeps the plan as data: tables of {id, size, name} records (the top byte of an id is the category).
  The maker changes three size words per table: "code and data" up; the I/O loading heap and the I/O memory that holds
  it, down. The game checks every table at start, and compares the two top-level categories with totals held in code,
  so the `lis` of those two totals move by the same amount (the check for all categories together stays as it is).
  The table's "free" I/O budget cannot give the room: the game uses most of that part while it starts, and with 1 MiB
  less there its I/O allocator runs out of memory before the main menu (seen in RPCS3).
- A build stops with an error when the plan is not found, or when a budget is smaller than the layer.
- `ps3pkg_tool inject` prints what it found and moved; `ps3pkg_tool verify` allows exactly these words and checks
  that they moved by the same whole number of MiB in the right directions.

RPCS3 runs the games' own checks (a budget group that does not add up stops there too), so every change here is
booted in RPCS3 first. It counts the memory in use lower than a console does (about 1 MiB lower for Uncharted 3), so
it cannot show that the "code and data" check passes on a console. For that the layer writes two early lines to
`ps3net.log`, from a hook on the game's first module load that runs without starting the layer (`UCMR_HOOK_EARLY`):
the layer's version and `free memory <free> KiB of <total> KiB`. The second number repeats whenever free memory
reaches a new low.

## The friend list: 250 friends, and Players Met kept (`find_friend_list`, `ppu/np_basic.cpp`)

PSN allowed 100 friends, and both games are built for that: at start they make one friend list object with room for
100 friends and 50 players met, and cut a longer list from the console down to that room. RPCN has no such limit (the
PC games already take 250), so the package raises both sides to 250:

- **The layer** keeps up to 250 friends from RPCN's sign-in reply (`MAX_FRIENDS`). The list is part of the state the
  layer takes once at start from its own 512 KiB heap: 150 more friends of 420 bytes are 62 KiB more, about 122 KiB in
  use in all after start. The layer's two segments
  stay at 960 KiB, so the memory plan still moves 1 MiB. With 250 friends that each carry the longest presence, the
  state and the sign-in reply together take under half of the heap (host test `250 friends`).
- **The maker** changes two instructions in the game, both found by pattern in the player's file and reported by
  `ps3pkg_tool inject`; `verify` allows exactly these two immediates and wants both changed or neither:
  - the size the list object is made with: `li r4,100` becomes `li r4,250`. The game takes the room once, at start,
    from its own allocator: 150 more entries are about 110 KiB in Uncharted 3 (752 bytes a friend) and 90 KiB in
    Uncharted 2 (612 bytes a friend);
  - the routine that picks one friend at random among those that pass its test collects their numbers into room for
    100, but stops only after the 101st. A list of 100 cannot reach that; a list of 250 can. Its compare with 100
    becomes a compare with 99, so it stops after the 100th.
  When a place is not found (another version of the game), nothing is changed, the game keeps its 100 and the maker
  says so in a note.

**Players Met.** Both games have a Players Met list beside the friend list and send a friend request for a player
chosen there (`sceNpBasicAddFriend`); the layer passes that to RPCN as a friend request from the signed-in account.
The console kept the list of players met; the layer keeps it in `USRDIR/ucmr/players.txt` (one name a line, the
newest 50, written a moment after the last change), so the list is there again after a restart. RPCN makes two
players friends when each has sent the other a request, so a request that came in is accepted by sending one back
from Players Met. A request from somebody who is not in Players Met has no screen in the game.

## Hooks: the contract for layer code

```cpp
extern "C" int32_t np_manager_get_status(uint32_t status_ptr) { ...; return rt::orig(0xa7bff757, status_ptr); }
UCMR_HOOK(0xa7bff757, np_manager_get_status)
```

- `fn` is a plain identifier, up to 8 parameters of integral or pointer type (pointers get `rt::ptr(low 32 bits)`),
  integral or void result; a result of 4 bytes or less is sign-extended into r3 (s32 error codes). The NID is a plain
  hex literal (it is pasted into assembly: no `u` suffix).
- Path: game `bl stub` -> `b ucmr_hookentry_<fn>`: `std r2,40(r1)` (the game reloads its r2 from there after the
  call), r12 = record -> `ucmr_hook_common`: `stdu r1,-192(r1)`, the game's r3..r10 stored 64-bit at 128..191, marker
  "UCMRHOOK" at 112, record at 120, r2 = our TOC -> `ucmr_hook_dispatch` (`ps3net_start` once) -> `ucmr_thunk_<fn>`
  (registers -> typed arguments) -> `fn`. Return: frame popped, LR and the game's r2 restored, `blr`.
- **Original registers**: `rt::orig(nid, args...)` called in `fn` (or anything it calls on that thread) walks the
  stack back chain to the innermost hook frame of that NID (marker + record), so it needs no thread-local storage and
  works with any number of threads and nested hooks. Each of r3..r10 starts as the game's full 64-bit value; an
  argument the hook passes replaces it only if it differs from the low 32 bits the game passed. Passing the parameters
  through unchanged therefore keeps the exact registers (upper halves included), `rt::orig(nid)` with no arguments
  forwards all eight untouched, and a changed argument is passed as given (zero-extended unless given as `uint64_t` or a
  negative `int64_t`). Called outside a hook (another thread), the arguments are used as given. More than 8 register
  arguments (stack arguments) are not supported.
- `rt::import(nid, ...)` always reaches the real function (slot -> descriptor), never a hook. Missing import:
  0x8001000E.
- Hooks run on the game's thread and stack: keep them short, no big stack buffers (the game's threads have small
  stacks), no blocking. `rt::on_frame` functions run from the cellSysutilCheckCallback hook (0x189a74da, rt.cpp)
  before the original, on the game's main thread.
- `ps3net_start()` runs once, from the first hook call (normally the first frame), on that thread; other threads that
  enter a hook meanwhile wait for it; the same thread re-entering (a game callback) does not.
- New threads: `rt::thread_start` creates them through the game's sys_ppu_thread_create with an 8-byte descriptor
  {`ucmr_thread_code`, our TOC}; the thread exits through sys_ppu_thread_exit when `fn` returns.

## Matching2 and the other U2-only hooks (`ppu/np_matching2.*`, 2026-12-01)

Uncharted 2 GOTY runs its rooms on sceNpMatching2; Uncharted 3 imports only GetEventData / ClearEventData, which pass
through until a game calls Init2. Behaviour from our notes (online-source/RPCN-MATCHING2.md), our PC client
(u2_online.cpp) and U2's use of the API (u2mp/docs/PORT-MATCHMAKING.md); SDK layouts are offset constants in
`np_matching2.h`. All callbacks fire from the frame hook (cellSysutilCheckCallback) on the game's main thread.

| NID | Import | Behaviour |
|---|---|---|
| f4babd3f / 23009d07 | Init2 / Term2 | our state; Term2 leaves every room and forgets all contexts |
| 9cbce3f2 / 01379fd7 | CreateContext / DestroyContext | com id from the SceNpCommunicationId (`NPWR00462_00`), option kept (online name / avatar in user infos); destroy leaves its rooms |
| 6ba4c668 | ContextStartAsync | waits for the RPCN session, GetServerList (12), then Start (0x6F02); TIMEDOUT (0x8002233c) at the game's timeout (U2 retries) |
| f43c647a / 430ce063 | ContextStop / AbortContextStart | Stop event, rooms left / Start with ABORTED |
| 748029a2, dcb6b27d, fee11e72, db87b088 | Register* callbacks, SetDefaultRequestOptParam | stored per context |
| 8e5cfe9f | GetServerIdListLocal | the list from the start (returns the count) |
| 3457c0db, 16b3e5a4, c6b63b7e | GetServerInfo, Create/DeleteServerContext | local (status AVAILABLE for a listed server) |
| 05bf2fbd | GetWorldInfoList | GetWorldList (13); only for a listed server (RPCN closes the session on an unknown one) |
| e7a3bc7a, 5721e711, 1f372697, 0d22867f | CreateJoinRoom, JoinRoom, LeaveRoom, SearchRoom | 14, 15, 16, 17; responses become SDK event data |
| 215b0d75, 817d1090, b851aacf | SetRoomDataExternal / Internal / MemberDataInternal | 19, 21, 23; a room we are not in gets ROOM_NOT_FOUND (0x80022335, which U2 ignores) without asking RPCN |
| 8d3f8d49, 2c5b7fc9 | SignalingGetPingInfo, GetRoomMemberDataExternalList | 25, 62 |
| 9344d41f, 66f19527 | GrantRoomOwner, KickoutRoomMember | RPCN has no command: answered locally (success, no data); the server keeps its owner / member |
| 3c00c9d4 / aa6c2c43 | GetEventData / ClearEventData | copies the event data into the game's buffer (pointers become addresses inside it) and frees it |
| 36d0c2c5 | sceNpManagerGetAvatarUrl | the RPCN account's avatar URL (Login reply) |
| a8afa7d4 | sceNpBasicGetCustomInvitationEntryCount | 0 |
| 75eb50cb / d0958814 | sceNpSignalingGetPeerNetInfo / Result | finishes at once: NETINFO_RESULT to the handler, NAT type 2, the peer's known address |
| 860b1756 / 7508112e | sceNpLookupTitleSmallStorageAsync / PollAsync | refused (TOO_MANY_OBJECTS) / "finished" |
| b9f93bbb / 7caf58ee | sceNpScoreCreateTitleCtx / sceNpTusCreateTitleCtx | refused (TOO_MANY_OBJECTS): no leaderboards / TUS; their requests take more than 8 register arguments, so they are never hooked |

Room events: notifications 0..4 -> MemberJoined / MemberLeft / RoomDestroyed / UpdatedRoomDataInternal /
UpdatedRoomMemberDataInternal, 9 -> room message. RPCN moves the ownership silently when the owner leaves, so the
owner's MemberLeft is followed by GetRoomDataInternal (20) and a RoomOwnerChanged (0x1105) from its owner id (as our
PC client does). U2 makes rooms with signaling type NONE and connects members itself through sceNpSignaling, so no
Matching2 signaling is needed. `rpcn::request` is the generic request (body + cookie; raw reply to
`np::m2_on_reply`, nullptr when the session ended).

## The Last of Us (`ppu/tlou*`, 2026-12-31; untested on a PS3 and in RPCS3)

Update 1.11 only (`maker.cpp`); it plays with the Remaster's 1.11 on the PC. The game does not use sceNpMatching2: it
talks to servers of its publisher. With an RPCN account set, the layer takes over every socket that is not a P2P one, and the servers are
answered inside it; nothing of the game leaves the console except to RPCN and to the other players.

- **Names** (`dns.cpp`): every name is 10.78.0.1. The game's own lookups (UDP port 53) get the same answer.
- **Web server** (port 80): the player's profile is a file in `USRDIR/ucmr`; the online settings (`net10.bin`) come
  from the package and are copied to where the game keeps them, `/dev_hdd0/game/<disc id>DATA2/USRDIR`; other files are
  not found. No HTTPS: port 443 is refused.
- **Small services**: sign-in is accepted, reports are swallowed, lists are empty. Their messages are enciphered with a
  key the layer looks for in the player's own program; no key is in the source.
- **Session server** (`tlou_rooms.cpp`): the game's rooms are RPCN rooms under NPWR06418_00. The PC version
  (`gow3_pc/src/runtime_tlou_rooms.cpp`) makes the same ones: `gow3_pc/src/tlou/session.h` holds what both must agree
  on, the member data's PS3 and PS4 forms and the room's kind among it. What RPCN lets only the room's creator do
  goes to that player as a small packet on virtual port 2.
- **Players** connect as in Uncharted: `sceNpSignaling` and P2P sockets.
- 100 of the layer's hooks bind. There is no RPCN prompt in the game's menu; R2 opens the settings as system dialogs.
- The two `tlou_*` files are built for size: with them the layer still takes no more memory pages in Uncharted.

Checked: `host_test --tlou` (`ppu/test/build_host.sh`) plays the game's side of all of this against a fake RPCN;
`inject` and `verify` pass on the update of BCUS98174. The other releases' updates were not run through the maker.
Not known: everything a console decides, the voice chat's format against the PC's, and whether both games' playlists
and data are the same.

## Runtime notes

- U2 imports neither `getsockname` nor `socketpoll`: rt uses lv2 system calls 704 / 715 there (negative errno ->
  -1 and the thread's sys_net errno). Not verified on hardware.
- `log` writes to TTY (syscall 403, RPCS3's TTY.log) and appends to `/dev_hdd0/game/<title>/USRDIR/ucmr/ps3net.log`
  (open / write / close per line, under a lock).
- `unix_time_us`: syscall 145; `now_us`: the sys_time_get_system_time import (syscall 147 if missing); `sleep_us`:
  syscall 141.

## Package output (`ucmr_ps3pkg`)

request.json: `game` (u2 / u3 / tlou), `elf`, `update`, `layer` (or `root` = the launcher folder holding
`u3mp/patcher/ps3pkg/ps3net.bin`), `out`, optional `time` (YYYYMMDDHHMM, default now, local time), `layer_version`,
`unpacked`. No RPCN data: the player sets the account, the RPCN server and the community DNS in the game (R2 RPCN menu,
`ppu/rpcn_menu.cpp`); older launchers' `rpcn_*` keys are ignored.

Checks: PARAM.SFO has a title id and APP_VER, CATEGORY GD (an installed disc-game update) or HG (a PSN game folder,
whose PARAM.SFO the patch keeps: U2 NPUA80698); a folder named like a title id must match TITLE_ID; the ELF's entry
point and non-empty program headers must equal those inside the update's `USRDIR/EBOOT.BIN` (SELF headers are plain
text; an ELF from an earlier package compares too).

The maker writes one file, straight into `out`: `<CONTENT ID>.pkg` (`EP9000-BCES01670_00-V119YYYYMMDDHHMM`: prefix
from the title's region letter (E -> EP9000, U -> UP9000, J -> JP9000, A/H -> HP9000, K -> KP9000), label V + version
digits + time, 16 characters), an unsigned package (`pkgfile.h`; licence kind free, content kind game data, package
flags 0x1E = a game's patch, version = APP_VER; RPCS3's File > Install Packages puts it into `dev_hdd0/game/<TITLE>`;
the maker's `pkg` line names this file). It holds `PARAM.SFO` (copied unchanged), `USRDIR/EBOOT.BIN` (patched ELF as a
signed NPDRM SELF, `selfsign.h`, or without the keys in a fake SELF, `fakeself.h`; with `rt::Config::prompt_table` =
`find_prompt_table`'s answer) and `USRDIR/ucmr/build.txt`. With `"unpacked": true` in the request the same three files
also go, not packed, into `<out>/<CONTENT ID>/<TITLE>/` (for `launcher-test/rpcs3-install-package.ps1`); the launcher
never asks for that.

The package file was checked on 2026-12-19 with RPCS3 0.0.44 (`rpcs3 --headless --installpkg <file.pkg>`, a copy of the
program with only the stock 1.19 `PARAM.SFO` and `EBOOT.BIN` in `dev_hdd0/game/BCES01670`): "Successfully installed",
and the installed `PARAM.SFO`, `USRDIR/EBOOT.BIN` and `USRDIR/ucmr/build.txt` were byte-identical to the maker's. Not
installed on a real PS3. `ps3pkg_tool selftest` (run by this repository's CI on every system) checks SHA-1 and a written package read back.

The fake SELF was checked the same day with the same RPCS3: `rpcs3 --decrypt` on the package's `EBOOT.BIN` gives an ELF
byte-identical to the patched one, and the package with it installs. Not booted there, and not run on a console:
whether a given custom firmware or HEN takes a fake SELF as a game update's EBOOT is the open point.

PS3HEN does not: a tester on HEN 4.93 got error 80010017 (the loader's authentication failed) with the fake SELF, so
the EBOOT is now signed (`selfsign.h`). Checked on 2026-12-20: AES, CMAC and HMAC-SHA1 against their published test
vectors; RPCS3's private NPDRM key 0x000A times the base point of loader curve 0x27 gives RPCS3's public key; RPCS3's
NP keys reproduce the NPD check values of Sony's own 1.19 EBOOT; the signed EBOOT's header signature, section hashes,
NPD record and digest check out; the launcher's own SELF decrypter (which follows RPCS3) turns it back into the
byte-identical ELF; and RPCS3 boots the installed package to the main menu (with RPCS3's Uncharted 3 patches listed
under the new executable hash, as RPCS3 matches its patches by that hash). Run on a real console since: see "Verification of the memory plan".

## Verification done (2026-12-01; nothing run on RPCS3 or a PS3)

- `sh ppu/build_ppu.sh --smoke`: no warnings. Disassembly: r13 only read (`mr 4,13` in the start guard), never
  written; r2 written only by ELFv2 global-entry prologues (`addis 2,12 / addi 2,2`), TOC restores and the glue; no
  isel / popcntd / ldbrx / cmpb / VSX. Every `bl` lands on a function's local entry (before the ELFv2 switch, lld sent
  them into `.opd` data).
- Smoke-injected U3 1.19 (`out/smoke-u3/EBOOT.BIN`, `ps3pkg_tool inject` + `verify`): 455 imports; program headers
  `2: flags 0x400005 off 0x11f0000 va 0x1800000 0x1ef8`, `3: flags 0x600006 off 0x1200000 va 0x1810000 0x2090 /
  0x82140`, `4: flags 0x06600006 off 0x1202090 (empty)`, section headers moved 0x11e81b8 -> 0x1202090 (copied
  unchanged); all 7 layout rules kept. Stubs 0xd94494 (cellSysutilCheckCallback) and 0xd955b4 (sceNpManagerGetStatus)
  changed from `li 12,0` to `b 0x180019c` / `b 0x18001ac`, which are `std 2,40(1); lis 12,..; addi 12,..; b
  ucmr_hook_common`; the game's caller is `bl 0xd955b4; ld 2,40(1)`. Round trip: 40 bytes differ inside the original
  file, all inside the filled program headers, the moved empty entry's offset, e_shoff and the two stub words; the
  appended segments equal the layer except the maker-filled table / config / slot words. The ELF's headers match the
  installed BCES01670 EBOOT.BIN (SELF). Lead's RPCS3 boot of the first (flags 5 / 6) version: start + first-frame log
  lines appeared, the game booted like stock.
- Same for U2 (NPUA80698, CATEGORY HG, APP_VER 01.10): stubs 0xae0d84 / 0xae1f84, round trip and layout clean.
- `glue_test <patched EBOOT> <layer> [u2|u3]` (host, `glue_test.cpp`): a small 64-bit PowerPC interpreter runs the
  real injected EBOOT's hook path for both games: game-side calls into the patched stubs with r2 = a game TOC,
  r13 = a thread pointer, r14..r31 / cr2..cr4 set, r3..r10 with upper halves set and a patterned caller frame; every
  import slot points at a fake descriptor whose "function" checks r2 = its TOC, a 16-aligned stack and the exact
  r3..r10, writes the parameter save area and clobbers everything a callee may (r0, r2, r4..r12, ctr, cr0/1/5-7, CA);
  `sc` clobbers likewise (LR too) and collects TTY. Checked after each call: r1, r2 and 40(r1) = the game's TOC, r13,
  r14..r31, cr2..cr4, the caller's frame outside its save slots, the s32 result sign-extended
  (0x80010001 -> 0xffffffff80010001), no effective address above 4 GiB. Result: PASS for U3 and U2; TTY shows the
  start, first frame and three GetStatus lines. Mutating the glue (no r2 restore, r4 not saved, no marker, LR not
  saved) makes it FAIL each time.
- Maker errors checked: U2 ELF with the U3 update (entry point differs), an already patched ELF, a non-ELF, a
  non-layer, a missing update folder.
- Matching2 step: `ppu/test/build_host.sh` 271 checks pass (request bodies byte by byte against an independent
  proto3 writer, reply / notification parsers, every event-data structure placed into game memory and read back
  field by field, the whole flow through the hooks with a fake RPCN incl. time-outs, late replies, owner change,
  session loss and no heap left behind). U2 maker run: 99 of 107 hooks bound (the 8 others are U3-only imports), all
  36 new hooks bound; `ps3pkg_tool verify` clean; `glue_test` checks 1-4 pass with the full layer (its TTY check
  expects the smoke layer).

## Verification of the memory plan (2026-12-20)

- Builds without warnings; `ps3pkg_tool selftest` passes.
- Uncharted 3 1.19: `inject` finds the four `lis` and the debug free budget and moves 1024 KiB; `verify`: 351 bytes
  differ inside the original, 0 outside the allowed places, 78 hooked stubs.
- Uncharted 2 GOTY 1.10: `inject` finds two tables, each with its two totals, and moves 1024 KiB in both; `verify`:
  484 bytes differ, 0 outside the allowed places, 110 hooked stubs.
- Real PS3 (a tester's console, Uncharted 3): a build without the plan change returned to the XMB with an empty log.
  With it the game starts, the log's first number is `free memory 194432 KiB of 218112 KiB` (the value predicted from
  the earlier probe build), RPCN signs in from the R2 menu and an online match against the PC version was played.
  Lowest free memory logged on the console: 912 KiB.
- RPCS3, Uncharted 3: start-up checks pass, a campaign chapter loads from "Continue", Play Online reaches the
  multiplayer menu and a custom game loads its map.
- RPCS3, Uncharted 2: start-up checks pass (the game maps 1 MiB less I/O memory), main menu with R2 RPCN,
  RPCN sign-in, the multiplayer menu, and the first campaign chapter loads from "New Game".

## Verification of Uncharted 2's rooms (2026-12-20)

The first room made with the layer (RPCS3, a custom game) stopped the game with a read of address 0: the layer wrote
`SceNpMatching2RoomMemberDataInternal` with the join date before the user info, and the game read the member's online
name and avatar URL from the wrong place. Corrected against the format, and checked against the game's own reads:

- `SceNpMatching2RoomMemberDataInternal` (80 bytes): next, user info, join date, member id, team id, room group,
  NAT type, flags, bin attributes.
- `SceNpMatching2RoomMessageInfo` (20 bytes): `dst` is a pointer to a destination of its own, not a field in place.
- `SceNpMatching2SignalingGetPingInfoResponse` is 40 bytes (20 reserved at the end).
- A context made with the online-name / avatar-URL options gives both for every user, as PSN does: the game copies
  them without a check. RPCN leaves an empty one out; then the name is the account name and the URL an empty string.

After that: a custom game (Deathmatch, The Sanctuary) is made on RPCN, the map loads and the round runs, alone in the
room. The host tests (`sh ppu/test/build_host.sh`) pass, 273 of 273; two of them were out of date (title user
storage, ping info size). Not run yet: a room with a second player, and a real console.

## Verification of the friend list (2026-12-21)

- Host tests (`sh ppu/test/build_host.sh`), 347 of 347: 300 friends in a sign-in reply give 250 through the hooks
  with the last one's presence intact; Players Met is read from the file, holds 50, is written once after a burst
  of changes, and a friend request for an entry reaches the RPCN client.
- `ps3pkg_tool inject` and `verify` on Uncharted 3 1.19 and Uncharted 2 1.10: both places found, exactly those words
  changed, the memory plan unchanged (1 MiB moved, the layer takes 960 KiB).
- RPCS3, each game started twice without input, once with the layer and maker as they were and once with a scratch
  layer (not committed) that fills the list to 250 made-up friends, most of them online in the game. The `free
  memory` lows in `ps3net.log` are the same at the same points: Uncharted 2 7584 and 6828 KiB in both runs,
  Uncharted 3 9152 and 8180 KiB in both. So up to the main menu neither the layer's longer list nor the games' larger one takes from
  the console's free memory; no out-of-memory message in either game's log.
  - Uncharted 2, a third run with input: RPCN sign-in, the Party Up screen lists the made-up friends (seen
    scrolled to about the 70th online one) and the three names put into `players.txt` under Players Met, and a
    custom game room is made.
  - Uncharted 3: RPCN refused the sign-in in its runs (error 6), so its friend screen was not opened.
- The maker itself (`ucmr_ps3pkg --request`) makes both packages and says `friend list: the game's own list holds
  250 friends instead of 100`.
- **Not seen yet in either game: an entry past the 100th on screen.** Also not run: a friend request sent from
  Players Met to a real account, a full match with 250 friends, Uncharted 2 1.09, and a real console.

## Open (needs the lead's boot test)

- RPCS3 boot of the fixed layout (the "Unexpected segments state" message should be gone); a real PS3. Whether sys_net, cellFs
  and sys_ppu_thread_create accept pointers into our segments (they are ordinary process memory).
- Hooks run on the game's stacks; the layer must stay frugal there.
- The lv2 system-call fallbacks (704 / 715) for U2 are untested.
- Uncharted 2 has not run on a real console. The plan change follows the same reasoning as Uncharted 3's, but a console
  counts more memory in use than RPCS3, and how much room Uncharted 2 leaves for the layer's own allocations there is
  not known. The log's `free memory` lines give the numbers.
- The friend list at 250: how much room the games' own allocators have left for the larger list during a full match is
  not measured (RPCS3 runs to a custom game room show no out-of-memory message). A console's `free memory` lines and
  the game's messages in its log would show it.
