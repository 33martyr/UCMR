# G30. What happens when a multiplayer match ends

The code: `../reimpl2/G30/redone.cpp`, written from this text only. Section 10 describes the functions of the group
that stayed as they were. The play time (6.2) came to the code after its test.

Behaviour description: what the code must achieve, not how. Numbers with
`0x` are hexadecimal. "Image X" means the address `base + X`. All values are little-endian. All additions to counters
and record fields are 32-bit additions that wrap.

## 1. Purpose

When a multiplayer match ends, the game hands control to one end-of-match routine. The helper supplies it so that the
PC game behaves like the PS3 version 1.19: the profile leaves its "in a match" state, menus and timers are put back,
the menu level is requested, the session backend and the party are told whether this console leaves or stays, each
local user's multiplayer record gets the match counted (co-op, competitive or not counted at all), and the page stack
is set to where the player goes next (lobby, matchmaking, a fresh search, or out of multiplayer).

The group also holds three small tools other code uses: the "do this match's results count" test, the page-stack push
and the menu reset; and the weapon-statistics block a session lead fills for the match.

Network-visible parts: the backend calls (leave the room, room flags, two attributes), party message 0x117, game
message 0x105, the order in which these go out, and the leaderboard submits made by an existing function this group
calls. Everything else is local state.

## 2. What the new code must provide

All of it goes into the helper's C++ part (appended to `u3x_fixes.cpp`) under `reimpl2/CONVENTIONS.h`.

| Name | Signature | Linkage |
|---|---|---|
| `u3x_pm_ranked` | `int u3x_pm_ranked(uintptr_t base, void *s)` | `extern "C"`, `U3X_FN` |
| `u3x_pm_pg_push` | `void u3x_pm_pg_push(uintptr_t base, uint32_t id)` | `extern "C"`, `U3X_FN` |
| `u3x_pm_menu_reset` | `void u3x_pm_menu_reset(uintptr_t base, uintptr_t menu)` | `extern "C"`, `U3X_FN` |
| `u3x_pm_user` | `void u3x_pm_user(uintptr_t base, void *s, uint32_t u)` | `extern "C"`, `U3X_FN` |
| `u3x_pm_weapon_stats` | `void u3x_pm_weapon_stats(uintptr_t base)` | `extern "C"`, `U3X_FN` |
| `u3x_pm119` | `void u3x_pm119(uintptr_t base, void *s, uint8_t *param)` | `extern "C"`, `U3X_FN` |

These names are declared elsewhere in `u3x_fixes.cpp` and in the C part and are called from there, so each keeps
exactly this name and signature. Everything else (internal helpers, namespaces, constant names) is free.

Callers, for context: `u3x_pm119` is called once per match end by a C wrapper on the game thread (nothing here runs
on another thread, nothing is locked). `u3x_pm_ranked` is also called by a C wrapper and by `u3x_pm_lb_submits`.
`u3x_pm_pg_push` is also called by the C part and by `u3x_n13_rearm`. `u3x_pm_user` and `u3x_pm_weapon_stats` are
called only by this group; `u3x_pm_menu_reset` only by `u3x_pm119`.

Parameters: `base` = load address of the game image; `s` = the helper's state object (opaque, only handed on);
`id` = a page id; `menu` = the image offset of a menu object (5.4); `u` = local user index (the handler passes 0 and
1); `param` = the object the game passes to its end-of-match routine (5.8).

## 3. Build constraints

- Flags as in CONVENTIONS.h: freestanding, `-mno-sse`, no library, no exceptions, no RTTI, no jump tables.
- Every function `U3X_FN`; constant byte arrays (the text `_weapon-stats`) `U3X_RO`; no string literals elsewhere;
  no static tables of game values. No float or double passed or returned by value between non-inlined functions.
- Float arithmetic only through the CONVENTIONS.h helpers (`f_from_int`, `f_div`, `f_add`, ...) or a few lines of
  inline assembly of your own (for example a signed 64-bit integer to float conversion, which CONVENTIONS.h lacks).
- Reading the processor's time-stamp counter (6.6, matchmaking outcome) needs the x86 `rdtsc` instruction as inline assembly.
- Game functions: `game_call<Result>(base + offset, args...)` with exactly the argument types given in 5.9 (the
  callee's calling convention depends on them); a function whose address is stored in game memory is called the same
  way with that address. Game data `at<T>(base + offset)`, fields `rd<T>(pointer, offset)`.
- Diagnostic words: `ext_ea()[n]` of CONVENTIONS.h.

## 4. Existing project functions the new code may call

Declare them `extern "C"` exactly as written.

| Declaration | What it does |
|---|---|
| `uint8_t *u3h_lg_profile(uintptr_t base, uint32_t user);` | Profile object of local user `user` (an address; never tested for null here). |
| `uint8_t *u3h_lg_rec(uintptr_t base, void *s, uint8_t *profile);` | Multiplayer record of a profile. NOT a plain query: the first call for a profile in one particular load state resets the whole record (see 6.0). |
| `int u3h_publish(uintptr_t base, void *s, uint8_t *profile);` | Saves the profile's multiplayer record (file, and upload when online). Result unused. |
| `int u3h_party_send(uintptr_t base, uint32_t msg, const void *data, uint32_t len);` | Sends a party message to the PC party members. Result unused. |
| `void u3x_pmsg_ps3(uintptr_t base, uint32_t type, const void *d, uint32_t n);` | Relays a party message to the PS3 members of the party. |
| `int u3x_session_host(const uint8_t *session);` | Non-zero when the session leads (no room, or own member id equals the host's). Pure. |
| `uint32_t u3x_net_player_id(const uint8_t *np);` | Id of a net player. Pure. |
| `int u3x_match_stats_shown(uintptr_t base, uint32_t mode, int flag);` | 1 when the match-statistics page belongs on the stack for this ended match (`mode` = the ended match's mode word, `flag` = the session-abort byte). Pure. |
| `int u3x_lg_beta(uintptr_t base);` | Non-zero when the running title is a demo / beta title. Pure. |
| `void u3x_menu_set_state(uintptr_t base, uint8_t *menu, uint32_t state);` | Announces a menu state change to the menu's listeners and writes the state. |
| `void u3x_pm_challenge(uintptr_t base, void *s, uint32_t u, uint32_t id, int32_t v, int bit);` | Adds to one challenge counter of user `u`. It does nothing for a non-co-op match while the search word (image 0x17d5c98) is 0. |
| `void u3x_pm_365c5c(uintptr_t base, void *s, uint32_t u, int32_t mine, int32_t theirs);` | Win challenges of the game type (through `u3x_pm_challenge`). |
| `void u3x_pm_365da8(uintptr_t base, void *s, uint32_t u, uint32_t map, int32_t a3);` | Co-op map counters and difficulty challenges. |
| `uint8_t *u3x_pm_ngentry(uintptr_t base, void *s);` | Pointer to the record describing the running net game; null if none. Treat as pure. |
| `int32_t u3x_pm_type(uintptr_t base, void *s);` | Game type of that record (s32 at record + 0xc), 0 without a record. Treat as pure. |
| `int u3x_pm_coop(uintptr_t base, void *s);` | 1 when a record exists and its type is one of 4, 8, 9, 11, 13, 16, 17, 18; else 0. Treat as pure. |
| `uint32_t u3x_pm_map(uintptr_t base, void *s);` | The playlist key (fixed key, or the one in user 0's record). Makes no game call. |
| `int u3x_pm_map_is(uintptr_t base, void *s, uint32_t id);` | Non-zero when looking up the active key's playlist entry (game 0x73f7d0) finds one whose key is `id`. |
| `void u3x_pm_party_vcall(uintptr_t base, uint32_t off, int arg, int three);` | Calls entry `off` of the match session's backend function table, with (backend, match session, `arg`) when `three` is non-zero, else (backend, match session); nothing without a backend or entry. |
| `void u3x_pm_pg_clear(uintptr_t base);` | Depth of MENU's page stack = 0. |
| `int u3x_n13_on(void);` | Non-zero when the re-arm feature is switched on. Pure. |
| `void u3x_n13_rearm(uintptr_t base, void *s);` | Puts the page stack on FIND (STATS on top when due), resets the votes, arms a new search of the helper's matchmaking stand-in, net state 20. |
| `void u3x_pm_lb_submits(uintptr_t base, void *s, uint32_t u);` | Sends user `u`'s leaderboard scores (reads the record) and counts ea[60]. |

Backend entries used (through `u3x_pm_party_vcall`): Leave = `(base, 0x38, 0, 0)`; RoomFlags = `(base, 0x58, 0, 1)`;
SetAttr4 = `(base, 0x68, 0, 1)`; SetAttr = `(base, 0x40, 0, 1)`.

## 5. Records and globals

### 5.1 Game objects (image offsets)

| Short name | Image | What |
|---|---|---|
| NGM | 0x17cb060 | net game manager |
| NET | 0x17d5c58 | net state |
| MS | 0x17d6420 | match session |
| PS | 0x17dc298 | party session (same layout as MS) |
| SM | 0x17dd778 | match score object |
| WS | 0x17d3630 | weapon statistics object |
| MENU, MENU2 | 0x17bd080, 0x17bfa10 | menus of screen 0 and screen 1 |
| CLOCK | 0x17b4ba4 | s32 game clock |
| ABORT | 0x16e7170 | u8 "this console leaves the match" byte |
| SEARCH | 0x17d5c98 (NET + 0x40) | u32, non-zero = matchmade match (a search is running) |
| ROOMID | 0x17d5cd0 (NET + 0x78) | u64 id of the match room |

### 5.2 Object fields

| Field | Type | Meaning |
|---|---|---|
| NGM + 0x34d, + 0x34e | u8 | marks choosing the two-team win/loss pair (6.2) |
| NGM + 0x370 + 8·u | pointer | net player of local user u, null = none |
| NGM + 0x380 | pointer | net player that message 0x105 goes to; its u32 at +0x5b4 is a connection id |
| NGM + 0x390 + 0x9c0·i, i = 0..9 | record | player slot i: u8 at +0xe1 non-zero = joined; u32 at +0x21c = team |
| NGM + 0x6808 | u32 | match state |
| NGM + 0x680c | u32 | mode word of the ended match |
| NGM + 0x6a24 | u8 | replay byte (non-zero while a recorded film plays) |
| NGM + 0x6a48 | u32 | co-op difficulty step |
| MS / PS + 0x08 | pointer | backend object |
| MS / PS + 0x18 | u64 | room id, 0 = none |
| MS + 0xc8 | u8 | non-zero while in a room |
| PS + 0x1334 | u8 | 1 = the game's party code leaves the party room |
| MS + 0x1339 | u8 | session-abort byte (non-zero: every console of the session dropped this match) |
| SM + 0x08 | u32 | number of member records |
| SM + 0xe8 | u32 | number of weapon entries |
| SM + 0xec + 0x28·i | record | weapon entry i: u16 at +2 and u16 at +4 (an entry counts only when both are non-zero); u8 at +0xc = weapon index |
| SM + 0x50ec + 0xa4·i | record | member record i: u32 at +0 = net player id; u8 at +7 = team; s32 at +0x14 = M14 |
| SM + 0x5c14 + 0x130·t | record | team block t: s16 at +0 = place (1 = winning place); s16 at +2 = score |
| SM + 0x60d4 + 0x130·i | record | stat block of member i (5.3) |
| WS + 0x1118 + 0xa0·i | record | output block i: 14-byte name at +0, u32 at +0x14, u64 at +0x18 |
| WS + 0x24a0 | u32 | number of weapons in WS |
| WS + 0x24a4 + 4·i | u8 | per-weapon number (one byte; the next three bytes are not part of it) |
| WS + 0x2528 + 8·i | u64 | per-weapon value |

### 5.3 Stat block and member record values

Stat block: PTS = s16 at +2; S8 = u16 at +8; SA = u16 at +0xa; SC = u16 at +0xc; TOT = s32 at +0x24; S48 = u16 at
+0x48. Member record: M14 = s32 at +0x14, team = u8 at +7. u16 values are zero-extended, PTS is sign-extended to 32
bits. A default member record lives at image 0x1b7f070 and a default stat block at image 0x1b7f114.

### 5.4 Menus and the page stack

Menu: u32 state at +8. Page stack of MENU: s32 depth at MENU + 0xef8; page id k (u32) at MENU + 0xefc + 4·k, k taken
as a signed number. The ids of a stack built here sit at k = 1 .. depth; the top is k = depth.

Page ids: ROOT 0x37656388, MP 0x53cbb5f2, LOBBY 0xb99a3235, FIND 0xe35f0f1a (matchmaking), STATS 0x0c3a3716 (match
statistics), EXIT 0xb808d03c (the page for leaving). Show-page call: game 0x751aa0(page, 0x5ef96af1).

Every page stack the handler builds (6.6) replaces the whole stack: the given ids at k = 1, 2, ... and the depth =
their number, whatever the depth was before; the word at k = 0 and the words above the new depth are left as they
are. One exception, from the push rule of 6.3: when the word at k = 0 already holds ROOT, ROOT is missing from the
built stack and the remaining ids sit one position lower (example: lobby route -> depth 2, MP at k = 1, LOBBY at
k = 2; STATS, when due, at k = 3).

### 5.5 The multiplayer record REC(u)

REC(u) = `u3h_lg_rec(base, s, u3h_lg_profile(base, u))`. Fields (offsets from the record, s32 or u32):

| Offset | Meaning |
|---|---|
| 0x52c | playlist key (read by `u3x_pm_map`, user 0 only) |
| 0x558 | "in a match" word |
| 0x5a4, 0x5a8 | competitive totals of S8, SC |
| 0x5ac | wins |
| 0x5b0 | losses |
| 0x5b4, 0x5b8 | competitive totals of S48, TIME (6.2) |
| 0x5bc, 0x5c0 | co-op totals of TOT, TIME |
| 0x60c | ties |
| 0x614, 0x618 | two-team wins, losses while NGM + 0x34d is set and + 0x34e is not |
| 0x61c, 0x620 | two-team wins, losses while NGM + 0x34e is set |
| 0x654, 0x658 | PTS totals of game type 2, of game type 0xf |
| 0x65c | SA total |
| 0x660, 0x664, 0x668, 0x66c | co-op games at difficulty step 1, 2, 3, 4 |
| 0x13fc + 4·r | uses of booster r, for the ids the game gives (r >= -1; r = -1 gives 0x13f8); other r not judged |
| 0x14fc + 4·r | uses of kickback r, for r >= -1 (r = -1 gives 0x14f8); other r not judged |
| 0x15fc | co-op games |
| 0x1600 | co-op games ended with mode word 4 |
| 0x1604 | competitive games |
| 0x1c54, 0x1c58 | leaderboard totals of S8, SC |
| 0x1f24 | weekly losses |
| 0x1f28, 0x1f2c | weekly co-op totals of TIME, TOT |
| 0x1f30 | weekly competitive total of TIME |
| 0x1f34 | weekly wins |

### 5.6 Other game data

| Image | Type | Meaning |
|---|---|---|
| 0x13a6170 + 4·b, b = 0..18 | u32 | the game's weapon id of weapon index b |
| 0x1443b34, 0x1443b38, 0x1443b3c | float | game constants K0, K2, KT |
| 0x145e7f2 | text | the game's NUL-terminated name of the menu level (handed over by address, never copied) |
| 0x16e7171, 0x16e7172 | u8 | two bytes set to 1 on the way back to the lobby |
| 0x16e7918 | u64 | time-stamp-counter ticks per second (F) |
| 0x1702720 | pointer | a game function (int, const char *, int) -> u32: the id of a name |
| 0x17b9d18 | float | game setting K1 |
| 0x17bb860 | block | u8 state at +0, floats at +4 and +8 (6.6) |
| 0x17c3b40 | object | booster manager; its u32 words at +0, +4 and +0x14 are cleared by the handler |
| 0x17c3ba8 | object | film stream of the match |
| 0x17d603c | s32 | net menu mode |
| 0x17d5c60 | u8 | LAN byte |
| 0x17d5c61 | u8 | multiplayer-active byte |
| 0x17d6065 | u8 | LAN co-op byte |
| 0x17d79e0 | float | matchmaking time (6.6, matchmaking outcome) |
| 0x17d79f0 + 0xc·u | block | argument of the kickback call for user u |
| 0x17d7b27 | u8 | debug option byte |
| 0x17fa983 | u8 | player-custom mark, cleared by the handler |
| 0x1afcf10 | object | level manager |
| 0x1b68810, 0x1b68814 | u32, u32 | net state word and the clock value at which it was last set ("net state X" below sets both: state X, clock CLOCK) |
| 0x1b68a18 + 4·u | u32 | results-written flag of user u |
| 0x1b68a20 | u8 | left-match byte |

Script symbol 0x9e354807 (value through game 0x11f2e30): u32 count at +0, pointer at +8 to u32 weapon ids of the
weapon indexes 19 and up.

### 5.7 Diagnostic words (ea[n] = `ext_ea()[n]`)

ea[59] handler runs; ea[61] runs that reached a page route (6.6 route rows 2-4); ea[91] leaving runs with the re-arm mark;
ea[92] re-arms; ea[93] routing word of the last run; ea[94] re-arm mark (set elsewhere when the helper's matchmaking
stand-in started the match).

### 5.8 The handler's parameter

`param`: pointer at +8 to an object Q; u32 at +0x18; u32 at +0x1c. Q: u8 at +0x198; floats at +0x19c and +0x1a0.
Neither `param` nor Q is tested for null.

### 5.9 Game calls and their argument types

| Image | Arguments (C++ types to pass) | Result | Kind |
|---|---|---|---|
| 0x688160 | (`uintptr_t` image 0x17c3b40, `uint64_t` user, `int` slot, `int` -1) | s32 booster id | see 6.0 |
| 0x74e6d0 | (`uintptr_t` image 0x17d79f0 + 0xc·u, `int` -1, `int` co-op flag) | s32 kickback id | see 6.0 |
| 0x729b10 | (`uintptr_t` image NGM) | int | test, see 6.0 |
| 0x7210a0 | (`uintptr_t` image NGM) | s32 number of teams | test, see 6.0 |
| 0x11f2e30 | (`uint32_t` 0x9e354807) | pointer or null | test, see 6.0 |
| 0x748ef0 | (`uint8_t *` WS, `uint32_t` weapon id) | none | effect: appends a weapon to WS |
| 0x10e95b0 | (`const char *` name) | u64 name hash | test |
| [image 0x1702720] | (`int` 0, `const char *` name, `int` 0) | u32 name id | test |
| 0x10eb990 | (`uint8_t *` image 0x1afcf10, pointer to the 0x18-byte request) | none | effect |
| 0x74b290 | () | none | effect: drops pending player-state sends |
| 0x6a3130 | (`uint8_t *` image 0x17c3ba8) | none | effect: ends the film stream |
| 0x74d1f0 | (`uint64_t` room id) | none | effect: hands the room id of the match to matchmaking |
| 0x6b85a0 | (`uint32_t` connection id, `int` 0x105, pointer to the 16 bytes, `int` 0x10) | none | effect: sends a game message |
| 0x751aa0 | (`uint32_t` page, `uint32_t` 0x5ef96af1) | none | effect: shows a page |

## 6. Rules

### 6.0 Effects, tests and the record fetch

- Pure (count and order free; arguments as stated when made): `u3x_session_host`, `u3x_net_player_id`,
  `u3x_match_stats_shown`, `u3x_lg_beta`, `u3x_n13_on`, `u3x_pm_ngentry`, `u3x_pm_type`, `u3x_pm_coop`,
  `u3x_pm_map`, `u3x_pm_ranked`, `u3h_lg_profile`, game 0x11f2e30 (script symbol value). Where a rule says at which
  point a value is taken (the read timing of 6.2 for type, coopflag and key; W and Z of the route in 6.6), a value
  used there must be the one as it is at that point.
- Game tests of unknown purity: each is made exactly once in the situation this spec names and never otherwise;
  its position among the other calls is free. These are 0x688160 (once per slot 0 and 1 of each user processed),
  0x74e6d0 (once per user processed), 0x729b10, 0x7210a0, `u3x_pm_map_is` (with its 0x73f7d0), 0x10e95b0 and the
  name-id function (once each per handler run).
- Record fetch: the first `u3h_lg_rec` call for a profile comes before the first read or write of that record; how
  often it is fetched after that is free. `u3x_pm_user` itself fetches nothing for a user whose net player is null
  (the handler's own work on REC(0), 6.6, is separate from this).
- Everything else named in this section is an effect: its count, arguments and the orders stated are required.

### 6.1 `u3x_pm_ranked`: is this match scored

"Reason present" = at least one of: the debug option byte (image 0x17d7b27) is non-zero; `u3x_lg_beta(base)` is
non-zero; the net menu mode (image 0x17d603c) is 1; the current game type (`u3x_pm_type`) is one of 4, 8, 9, 11, 13,
16, 17 (a co-op type other than 18).

| Row | Replay byte (NGM + 0x6a24) | Reason present | LAN byte | LAN co-op byte | Result |
|---|---|---|---|---|---|
| 1 | non-zero | any | any | any | 0 |
| 2 | 0 | no | any | any | 0 |
| 3 | 0 | yes | 0 | any | 1 |
| 4 | 0 | yes | non-zero | 0 | 0 |
| 5 | 0 | yes | non-zero | non-zero | 1 |

No game call, no store.

### 6.2 `u3x_pm_user(base, s, u)`: scoring for local user u

P = the pointer at NGM + 0x370 + 8·u. **P null: nothing at all happens** (no call, no fetch, no store).

Match values (all read from game memory). The table defines each symbol; it implies no reading order. When each
value is read is fixed only by the read-timing rule after it.

| Symbol | Value |
|---|---|
| Z, W, X | Z = the session-abort byte (MS + 0x1339); W = the mode word (NGM + 0x680c); X = the u32 at NGM + 0x6a48 |
| key, NR | key = `u3x_pm_map`; NR = 0x5242014b (a special playlist key, see the competitive table and Result) |
| type, coopflag | type = `u3x_pm_type`; coopflag = `u3x_pm_coop` (types 4, 8, 9, 11, 13, 16, 17, 18) |
| J0, J1 | number of player slots 0..9 that are joined with team word 0, with team word 1; both 0 when the multiplayer-active byte is 0 |
| Score[t], Place[t] | the s16 at +2 and +0 of team block t (any t 0..255; no range limit) |
| team | u8 at M + 7 |
| M, S | the first i in 0 .. (u32 at SM + 8) - 1 whose member record id equals `u3x_net_player_id(P)` gives M = member record i and S = stat block i; when there is none (or the count is 0), M and S are the defaults (5.3) |
| TIME | the seconds the player was in the match: M14, or the match clock's time ("Play time" below) |
| A | the value of ABORT |
| N | the team count 0x7210a0(NGM); asked only where Result says (its position among the calls: 6.0) |

Read timing (the booster and kickback calls below can change game memory, so this is part of the contract):

| Value | Taken |
|---|---|
| Z, W, key | after the booster and kickback calls |
| X; the stat block values of S (PTS, S8, SA, SC, TOT, S48), M14 and TIME | after the booster and kickback calls |
| Place[t] (every t); Score[t] for t above 2 | after the booster and kickback calls |
| Score[0], Score[1], Score[2] | a snapshot taken before the booster and kickback calls decides the outcome (win, tie, loss); the two score arguments passed to `u3x_pm_365c5c` are the scores as they are at that call (after the booster and kickback calls) |
| type and coopflag; J0 and J1 | before the booster and kickback calls (coopflag is also an argument of the kickback call) |
| M and S (which member record and stat block), team | before the booster and kickback calls |
| A | when the function is entered, before any of its game calls |

**Play time.** The game works M14 out with a wall clock that this version always reads as 0, so M14 stays near 0. TIME
uses the match clock instead where that is the case:

- TIME = M14 when the u32 at SM + 0xd4 is not 0, or when the u32 at image 0x17d5c64 is 0. (The second one is the match
  clock at the start of the first round; 0 = no round has begun.)
- Otherwise TIME = the whole seconds from that start to now on the match clock, which counts 300 a second. Now = the u32
  at +0xc of the object the pointer at image 0x17c3580 names, or the u32 at image 0x17b4ca4 when that pointer is null.
- A difference of 0 or less (as a signed 32-bit number) or of 86400 seconds or more is not believed: TIME = M14.

**Every kind (P not null):** for slot 0 and slot 1: r = 0x688160(image 0x17c3b40, u, slot, -1); add 1 to the
booster-r uses field of REC(u). r = 0x74e6d0(image 0x17d79f0 + 0xc·u, -1, coopflag); add 1 to the kickback-r uses
field. (Two slots returning the same r add 2 to one field.)

**Kind:**

| Row | Condition | Kind |
|---|---|---|
| 1 | type is 4, 8, 9, 11, 13, 16 or 17 | co-op |
| 2 | row 1 does not hold, `u3x_pm_ranked` non-zero | competitive |
| 3 | rows 1 and 2 do not hold | not counted |

**Co-op kind.**

| Field / effect | Change | When |
|---|---|---|
| image 0x1b68a18 + 4·u | = 1 | always |
| 0x5bc | + TOT | always |
| 0x5c0 | + TIME | always |
| 0x65c | + SA | Z = 0 |
| 0x65c + 4·X | + 1 | Z = 0, W = 4 and X is 1, 2, 3 or 4 |
| 0x15fc | + 1 | Z = 0 |
| 0x1600 | + 1 | Z = 0 and W = 4 |
| 0x1f28 | + TIME | always |
| 0x1f2c | + TOT | always |
| `u3x_pm_365da8(base, s, u, u32 at E + 0xb8, SC)` | call | Z = 0, W = 4 and E = `u3x_pm_ngentry` is not null |

**Competitive kind.** "Result" is defined below. "AL" (abort loss) holds when coopflag is 0 and at least one of A,
Z is non-zero. "LT" (leaderboard totals) is given by the LT table below.

| Field / effect | Change | When |
|---|---|---|
| image 0x1b68a18 + 4·u | = 1 | always |
| 0x5a4 | + S8 | type is none of 2, 0xf, 0x12 |
| 0x5a8 | + SC | type is none of 2, 0xf, 0x12 |
| 0x5ac | + 1 | Result = win |
| 0x5b0 | + 1 for AL, + 1 for Result = loss (both can apply: + 2) | |
| 0x5b4 | + S48 | always |
| 0x5b8 | + TIME | always |
| 0x60c | + 1 | Result = tie |
| 0x614 / 0x618 | + 1 | teams N = 2, NGM + 0x34e = 0, NGM + 0x34d non-zero, Result win / loss |
| 0x61c / 0x620 | + 1 | teams N = 2, NGM + 0x34e non-zero, Result win / loss |
| 0x654 | + PTS | type 2 |
| 0x658 | + PTS | type 0xf |
| 0x65c | + SA | always |
| 0x1604 | + 1 | always |
| 0x1c54, 0x1c58 | + S8, + SC | LT holds |
| 0x1f24 | + 1 for AL, + 1 for Result = loss | |
| 0x1f30 | + TIME | always |
| 0x1f34 | + 1 | Result = win |
| `u3x_pm_weapon_stats(base)` | call | `u3x_session_host(MS)` non-zero and u = 0 |
| `u3x_pm_challenge(base, s, u, 0x78b, 1, 0)` | call | A = 0 and `u3x_pm_map_is(base, s, NR)` non-zero |
| `u3x_pm_challenge(base, s, u, 0x765, PTS, 0)` | call | type 0xf |
| `u3x_pm_365c5c(base, s, u, Score[team], Score[o])`, o = 1 when team = 0, else o = 0 | call | Result = win |

LT table (rows disjoint):

| Row | type | key | LT |
|---|---|---|---|
| 1 | 2 or 0xf | any | no |
| 2 | 10 or 0xe | NR | no |
| 3 | 10 or 0xe | not NR | yes |
| 4 | any other | NR | no |
| 5 | any other | not NR | yes when 0x729b10(NGM) is non-zero |

0x729b10 is asked (once) exactly when the kind is competitive and key is not NR, whatever the type;
`u3x_pm_map_is` exactly when the kind is competitive and A = 0.

**Result** (competitive kind only). There is no result when key is NR or W is not 2, 6 or 9; otherwise N is asked
(once) and:

| Row | Condition | Result |
|---|---|---|
| 1 | N is neither 2 nor 3 | none |
| 2 | N = 3, team > 2 | none |
| 3 | N = 3, team <= 2, Place[team] = 1, every t in 0..2 other than team has Score[t] != Score[team] | win |
| 4 | N = 3, team <= 2, Place[team] = 1, some t in 0..2 other than team has Score[t] = Score[team] | tie |
| 5 | N = 3, team <= 2, Place[team] != 1 | loss |
| 6 | N = 2, J0 and J1 non-zero, Score[0] != Score[1], Place[team] != 1 | loss |
| 7 | N = 2, J0 and J1 non-zero, Score[0] != Score[1], Place[team] = 1 | win |
| 8 | N = 2, J0 and J1 non-zero, Score[0] = Score[1] | tie |
| 9 | N = 2, J0 = 0 or J1 = 0 (a team with no joined slot) | win |

**Not counted kind:** no change beyond the booster and kickback uses.

**Save and submit.** When the kind is co-op or not counted: `u3h_publish(base, s, u3h_lg_profile(base, u))`, made
after every record change of this run for user u (the challenge and co-op-map calls included). Then, for every kind:
`u3x_pm_lb_submits(base, s, u)`, made after all of user u's record changes and after the save. The record changes and
the calls of the tables above may happen in any order among themselves.

### 6.3 `u3x_pm_pg_push(base, id)`

d = depth (s32 at MENU + 0xef8); top = the u32 at MENU + 0xefc + 4·d (d signed; d = -1 is the depth word itself).

| Row | Condition | Effect |
|---|---|---|
| 1 | d > 0x9f | none |
| 2 | d <= 0x9f, top = id | none |
| 3 | d <= 0x9f, top != id | depth = d + 1; u32 at MENU + 0xefc + 4·(d + 1) = id |

### 6.4 `u3x_pm_menu_reset(base, menu)`

M = image `menu`. State (u32 at M + 8) 0, 5 or 6: nothing. Any other state: `u3x_menu_set_state(base, M, 5)`.

### 6.5 `u3x_pm_weapon_stats(base)`

- The weapon count (WS + 0x24a0) is 0 before the first add-weapon call.
- Then the counting entries (u16 at +2 and +4 both non-zero) among weapon entries 0 .. n - 1, n = the u32 at SM +
  0xe8 as it is at the start, each add one call 0x748ef0(WS, id), in increasing entry order (the game appends, so
  the order is the order of the list):
  - weapon index b < 19: id = u32 at image 0x13a6170 + 4·b;
  - b >= 19: X = 0x11f2e30(0x9e354807); when X is not null and b - 19 < u32 at X + 0 (unsigned), id = the u32
    number b - 19 of the array the pointer at X + 8 points to; otherwise the entry adds nothing.
- Afterwards, for every weapon i below the count the calls left: output block i gets the 14 bytes `_weapon-stats`
  plus NUL at +0 (the 6 bytes after them untouched), u32 at +0x14 = (u8 at WS + 0x24a4 + 4·i) + 100, u64 at +0x18 =
  u64 at WS + 0x2528 + 8·i.

### 6.6 `u3x_pm119(base, s, param)`: the handler

**Values at entry.** R (re-arm) = `u3x_n13_on()` non-zero and ea[94] non-zero. A0 = ABORT, S0 = SEARCH, both at entry.

**Diagnostics.** ea[59] + 1; ea[94] = 0; ea[93] = ((S0 · 0x100) mod 2^32) OR (R ? 0x10 : 0) OR A0.

**Stores of the reset (end state; all made before the leave/stay actions):**

| Store | Value |
|---|---|
| REC(0) + 0x558 | 0 (before the profile-0 save) |
| `param` + 0x18 | CLOCK |
| `param` + 0x1c | 0 |
| Q + 0x19c, Q + 0x1a0 (Q = pointer at `param` + 8) | 0x3f800000 (1.0) |
| image 0x17fa983 | 0 |
| NGM + 0x6808 | 0 |
| image 0x17c3b40, 0x17c3b44, 0x17c3b54 | 0 (before any booster call of 6.2) |
| left-match byte (image 0x1b68a20) | 0 (becomes 1 in the leaving row, after its Leave call) |
| timer block (image 0x17bb860) | when its u8 at +0 is not 1: u8 at +0 = 1, float at +4 = CLOCK / K0 + K1, float at +8 = CLOCK / K0 + K2 (CLOCK as a number; K0, K1, K2 of 5.6; tolerance in 7). When it is 1: untouched |
| session-abort rule | when the session-abort byte is non-zero: ABORT = 1, and PS + 0x1334 = 1 if the u64 at PS + 0x18 is not 0 |

**Reset calls:** `u3h_publish(base, s, u3h_lg_profile(base, 0))` (the profile-0 save); 0x74b290(); 0x6a3130(image
0x17c3ba8); `u3x_pm_menu_reset(base, 0x17bd080)`; `u3x_pm_menu_reset(base, 0x17bfa10)`; the level request: a 0x18-byte
block, all zero except u64 at +0 = 0x10e95b0(name), u32 at +8 = name-id function (0, name, 0), u8 at +0xe = 0x0a,
with name = image 0x145e7f2, handed to 0x10eb990(image 0x1afcf10, block).

**Leave or stay**, chosen by ABORT as it is after the session-abort rule:

*Leaving (ABORT non-zero):*

| Item | Outcome |
|---|---|
| Page stack, R or SEARCH non-zero | depth 3: ROOT, MP, EXIT. No show-page call. |
| Page stack, neither R nor SEARCH | depth 4: ROOT, MP, LOBBY, EXIT. No show-page call. |

The page stack is built from SEARCH as it is after the reset calls (read when the stack is built; the entry value S0
is not used), so it is built after the reset calls and before the SEARCH = 0 of the end state.

Party action ("PS leads" = `u3x_session_host(PS)` non-zero; Q' = the pointer at `param` + 8 at this moment). The rows
are disjoint:

| Outcome | Condition |
|---|---|
| nothing | PS does not lead, u8 at Q' + 0x198 non-zero |
| PS + 0x1334 = 1 | PS does not lead and u8 at Q' + 0x198 = 0; or PS leads and SEARCH != 0 |
| party message 0x117 with the 8 bytes of ROOMID: `u3h_party_send(base, 0x117, image ROOMID, 8)` and `u3x_pmsg_ps3(base, 0x117, image ROOMID, 8)` | PS leads and SEARCH = 0 |

| Item | Outcome |
|---|---|
| Room note | 0x74d1f0(the u64 at MS + 0x18 when the u8 at MS + 0xc8 is non-zero, else 0) |
| Leave | backend Leave |
| End state | after Leave, in any order among themselves: net state 0x26 with its clock word, SEARCH = 0, left-match byte = 1 |
| ea[91] | + 1 when R; it may be written at any point of the handler run |

*Staying (ABORT = 0):* backend RoomFlags; then, when L = pointer at NGM + 0x370 and H = pointer at NGM + 0x380 are
both non-null, game message 0x105 to the connection id (u32 at H + 0x5b4): 16 bytes = u32 `u3x_net_player_id(L)`,
u32 0, u64 ROOMID. Message bytes example: id 0x1001, room 0x0102030405060708 ->
`01 10 00 00 00 00 00 00 08 07 06 05 04 03 02 01`.

**Users:** `u3x_pm_user(base, s, 0)`, then `u3x_pm_user(base, s, 1)`.

**Route**, chosen after both users by ABORT and SEARCH as they are then:

| Row | ABORT | R | SEARCH | Outcome |
|---|---|---|---|---|
| 1 | non-zero | any | any | nothing more (ea[61] unchanged) |
| 2 | 0 | yes | any | `u3x_n13_rearm(base, s)`; ea[92] + 1; ea[61] + 1 |
| 3 | 0 | no | 0 | Lobby outcome; ea[61] + 1 |
| 4 | 0 | no | non-zero | Matchmaking outcome; ea[61] + 1 |

ea[61] may be incremented before or after the route's other effects (nothing reads it during the route).

In both outcomes below, W = the mode word and Z = the session-abort byte, both read after the show-page call has
returned (their values once that call is over), not earlier in the route.

Lobby outcome. Required chain: backend Leave; then show page LOBBY, called while the stack is already depth 3: ROOT,
MP, LOBBY; then, with W and Z as they are after that call, STATS is added at k = 4 (depth 4) when both
`u3x_match_stats_shown(base, W, Z)` and `u3x_pm_ranked` are non-zero, else the stack stays at depth 3. Free stores,
at any time during the route: net state 0x12 when `u3x_session_host(MS)` is 0, else net state 3; image 0x16e7172 = 1
and image 0x16e7171 = 1.

Matchmaking outcome. Required chain: show page FIND, called while the stack is already depth 3: ROOT, MP, FIND; then,
with W and Z as they are after that call, STATS is added at k = 4 when `u3x_match_stats_shown(base, W, Z)` is
non-zero. When `u3x_session_host(MS)` is non-zero: backend SetAttr4, then backend SetAttr. The net state is not
changed. Free store, at any time during the route: the float at image 0x17d79e0 = t / F + KT, where t = the
processor's time-stamp counter (64-bit `rdtsc`) read during this run, F = the u64 at image 0x16e7918 (ticks per
second) and KT the constant of 5.6 (tolerance and special cases in 7).

### 6.7 Required order of the handler's effects

Each order below is required for the reason given with it: network effects are seen by peers and servers in the
order they are made, and a game call of unknown internals may read game state that an earlier effect leaves.

1. The profile-0 save, 0x74b290, 0x6a3130, menu reset of MENU, menu reset of MENU2, the level request, in this order:
   each is a game call of unknown internals that may read game state the earlier ones leave.
2. The leave or stay actions, after item 1 (they are network calls that may read the state the reset leaves).
   Leaving = party message(s) 0x117 (PC and PS3, their mutual order free), then the room note, then Leave: peers and
   servers see them in this order. Then, after Leave and in any order among themselves: net state 0x26 with its clock
   word, SEARCH = 0, left-match byte = 1 (Leave and the calls before it may read the state these stores change).
   Staying = RoomFlags, then message 0x105: peers see them in this order.
3. User 0, then user 1, after item 2: their saves and submits reach the servers in this order. In the leaving case
   SEARCH is already 0 here, so `u3x_pm_challenge` adds nothing for a non-co-op match (observable in the records).
4. The route, after both users (it is chosen by ABORT and SEARCH as the users leave them). Network order inside it:
   lobby = Leave before the show-page call; matchmaking = SetAttr4 before SetAttr.

Stores not tied to a point above (the reset stores, the diagnostics, the two lobby bytes, the net-state words of the
route, the matchmaking time) may be made at any time that satisfies the "before" notes in 6.6.

## 7. Exactness and tolerance

- Integers, ids, offsets, record additions, page ids and message bytes: exact.
- Timer block (6.6): each float v = a + k with a = CLOCK / K0 must satisfy |v - (a + k)| <= 2^-22 · (|a| + |k|) for
  finite inputs; the u8 state and the "only once" rule are exact.
- Matchmaking time (6.6), 0 < F < 2^63 and t < 2^63: |v - (t / F + KT)| <= 2^-22 · (t / F + |KT|). F = 0 and t in 1 ..
  2^63 - 1: v is exactly +infinity (0x7f800000). F = 0 with t = 0, and any t >= 2^63 (centuries of uptime) are not
  judged, and so is F >= 2^63. Because t is live, tests inject t or allow the elapsed time as extra slack.
- No other float arithmetic: 1.0 is the pattern 0x3f800000.

## 8. Edge cases

| Input | Result |
|---|---|
| `u3x_pm_user`, user without net player | Nothing at all, not even the submits or a record fetch. |
| `u3x_pm_user`, net player not among the members (or member count 0) | Default member record and stat block are used. |
| Two booster slots both return 5 | Field 0x1410 + 2. |
| Kickback returns -1 | Field 0x14f8 + 1. |
| N = 2, member team 3 | Place / score of team block 3 are used (no range limit); other = block 0. |
| N = 3, team 3; or N = 4 | No result (no win/loss/tie fields, no win challenge). |
| Competitive, type 0x12 (counted through the debug byte, say), session-abort byte set | No abort loss (coopflag = 1); S8/SC not added to 0x5a4/0x5a8. |
| Competitive, A set and Result loss | 0x5b0 and 0x1f24 each + 2. |
| Key = NR | No 0x729b10 call, no leaderboard totals, no result, no 0x7210a0 call; challenge 0x78b when A = 0 and the playlist test holds. |
| Mode word 5 (not 2, 6, 9) | 0x729b10 still asked (key not NR); no 0x7210a0 call, no result. |
| `u3x_pm_pg_push`, depth 0, word at k = 0 equals the id | No push. |
| `u3x_pm_pg_push`, depth 0x9f | Pushes: depth 0xa0, id at MENU + 0xefc + 0x280. |
| `u3x_pm_pg_push`, depth 0xa0 | Nothing. |
| `u3x_pm_pg_push`, depth -1 | top = the depth word (0xffffffff): id 0xffffffff is not pushed; any other id: depth 0, id at k = 0. |
| `u3x_pm_menu_reset`, state 7 or 1 | Reset to 5 through `u3x_menu_set_state`. |
| Weapon stats, index 0x15 with 2 extra ids | Entry adds nothing. |
| Weapon stats, more than 31 weapons in WS after the adds | Not judged (the output blocks would reach the count word). |
| Handler, ABORT set by the game during user 0's processing | User 0 counts A = 0 (no abort loss); user 1 counts A = 1; route row 1 (nothing more). |
| Handler, session-abort byte set, ABORT 0 at entry | ABORT = 1, leaving row; ea[93] shows the entry ABORT (0). |
| Handler, H (NGM + 0x380) null when staying | RoomFlags only, no message 0x105. |
| Handler, timer block state already 1 | Block unchanged. |
| Handler, word at MENU + 0xefc (k = 0) already ROOT | Every stack built lacks ROOT: e.g. lobby route ends depth 3: MP, LOBBY, STATS; leaving from a Custom Game ends depth 3: MP, LOBBY, EXIT. |
| `param` + 8 null, null profile, backend with a null table | Fault (not judged). |

## 9. Examples (with stand-in game functions)

Common setup unless stated: user 0, net player id 0x1001 found at member 0; booster calls answer 3 (slot 0) and -1
(slot 1); kickback answers 2; so every processed user 0 also gets 0x13f8 + 1, 0x1408 + 1, 0x1504 + 1 (left out of the
tables below). Stats S8 = 11, SA = 12, SC = 13, S48 = 14, PTS = 4, TOT = 400, M14 = 9 = TIME (no start time); key 0 (not NR); the net menu
mode 1 (so a non-co-op match counts); MS leads (no room); no joined player slots (J0 = J1 = 0) and all team blocks 0
unless a row says otherwise ("a v b" = J0 = a, J1 = b). "Flag" = image 0x1b68a18 + 4·u = 1.

### 9.1 `u3x_pm_ranked`

| Type | Menu mode 1 | Debug | Beta | Replay | LAN | LAN co-op | Result |
|---|---|---|---|---|---|---|---|
| 1 | no | no | no | 0 | 0 | 0 | 0 |
| 18 | no | no | no | 0 | 0 | 0 | 0 |
| 17 | no | no | no | 0 | 0 | 0 | 1 |
| 1 | no | no | yes | 0 | 0 | 0 | 1 |
| 1 | yes | no | no | 1 | 0 | 0 | 0 |
| 4 | no | no | no | 0 | 1 | 0 | 0 |
| 4 | no | yes | no | 0 | 1 | 1 | 1 |
| no record | no | yes | no | 0 | 0 | 0 | 1 |

### 9.2 `u3x_pm_user`, record changes

| Case | Changes (besides boosters / kickback) | Calls (effects) | Save |
|---|---|---|---|
| Co-op type 0xb, mode word 4, step 2, TOT 500, M14 7, SA 3, SC 1, map index 5 | flag; 0x5bc + 500; 0x5c0 + 7; 0x65c + 3; 0x664 + 1; 0x15fc + 1; 0x1600 + 1; 0x1f28 + 7; 0x1f2c + 500 | 365da8(u 0, map 5, 1); kickback coopflag 1 | yes |
| Same, session-abort byte set | flag; 0x5bc + 500; 0x5c0 + 7; 0x1f28 + 7; 0x1f2c + 500 | none | yes |
| Co-op type 0xb, mode word 3, step 5 | flag; 0x5bc, 0x5c0, 0x1f28, 0x1f2c as above; 0x65c + 3; 0x15fc + 1 | none | yes |
| Type 1, menu mode 2 (not counted) | none | none (`u3x_pm_lb_submits` is still called; it sends nothing for this kind) | yes |
| Type 1, mode word 2, 2 teams 2 v 2, team 0 place 1, 30 : 20, NGM + 0x34d set | flag; 0x5a4 + 11; 0x5a8 + 13; 0x5ac + 1; 0x5b4 + 14; 0x5b8 + 9; 0x614 + 1; 0x65c + 12; 0x1604 + 1; 0x1f30 + 9; 0x1f34 + 1 | 365c5c(0, 30, 20) | no |
| Same but team 1 (place 2), both marks set | flag; 0x5a4, 0x5a8, 0x5b4, 0x5b8, 0x65c, 0x1604, 0x1f30 as above; 0x5b0 + 1; 0x620 + 1; 0x1f24 + 1 | none | no |
| 2 teams 2 v 2, 30 : 30 | common totals; 0x60c + 1 | none | no |
| 2 teams 2 v 0, team 1 place 2 (team 1 has no joined slot) | common totals; 0x5ac + 1; 0x1f34 + 1 | 365c5c(0, 20, 30) | no |
| 2 teams 2 v 2, team 1 place 2, ABORT set | common totals; 0x5b0 + 2; 0x1f24 + 2 | none | no |
| 3 teams (type 3, mode 6), 1 v 1, team 2 place 1 score 10, team 0 score 10 | common totals; 0x60c + 1 | none | no |
| 3 teams, team 2 place 1 score 10, team 0 score 8 | common totals; 0x5ac + 1; 0x1f34 + 1 | 365c5c(0, 10, 8) | no |
| 2 teams 2 v 2, member team 3, block 3 place 1 score 44, block 0 score 30, block 1 score 20 | common totals; 0x5ac + 1; 0x1f34 + 1 | 365c5c(0, 44, 30) | no |
| Type 0xf, mode 9, 1 v 1, PTS -3, 0x729b10 answers 1, team 0 place 1, 30 : 20 | flag; 0x5ac + 1; 0x5b4 + 14; 0x5b8 + 9; 0x658 + 0xfffffffd; 0x65c + 12; 0x1604 + 1; 0x1f30 + 9; 0x1f34 + 1 | challenge(0, 0x765, -3, 0); 365c5c(0, 30, 20) | no |
| Type 2, mode 9, 1 v 1, PTS -3, team 0 place 1, 5 : 0 | flag; 0x5ac, 0x5b4, 0x5b8, 0x65c, 0x1604, 0x1f30, 0x1f34 as above; 0x654 + 0xfffffffd | 365c5c(0, 5, 0) | no |
| Type 10, mode 2, 0x729b10 answers 0 (no joined slots: win) | common totals incl. 0x5a4 + 11, 0x5a8 + 13; 0x1c54 + 11; 0x1c58 + 13; win | 365c5c | no |
| Type 1, mode 6, 2 v 2, team 0 place 1, 30 : 20, 0x729b10 answers 1 | common totals; 0x1c54 + 11; 0x1c58 + 13; win | 365c5c(0, 30, 20) | no |
| Type 1, key NR, the playlist test true, A 0 | flag; 0x5a4 + 11; 0x5a8 + 13; 0x5b4 + 14; 0x5b8 + 9; 0x65c + 12; 0x1604 + 1; 0x1f30 + 9 | challenge(0, 0x78b, 1, 0); no 0x729b10, no 0x7210a0 | no |
| Type 0x12, debug byte, session-abort byte set, team 0 "wins" 0 : 0 with no joined slots | flag; 0x5ac + 1; 0x5b4 + 14; 0x5b8 + 9; 0x65c + 12; 0x1604 + 1; 0x1f30 + 9; 0x1f34 + 1 | 365c5c(0, 0, 0); kickback coopflag 1 | no |
| User 1 (not lead; no joined slots, so a win), not among members; default stat block TOT 77, SA 6, all else 0; boosters 0 and 7 | REC(1): flag (0x1b68a1c); 0x5ac + 1; 0x65c + 6; 0x1604 + 1; 0x1f34 + 1; 0x13fc + 1; 0x1418 + 1; 0x1504 + 1 | 365c5c(1, 0, 0); kickback argument image 0x17d79fc | no |

"Common totals" = 0x5a4 + 11, 0x5a8 + 13, 0x5b4 + 14, 0x5b8 + 9, 0x65c + 12, 0x1604 + 1, 0x1f30 + 9 and the flag.

### 9.3 `u3x_pm_pg_push`

| Depth | Word k = 0 | Word k = 1 | id | After |
|---|---|---|---|---|
| 0 | 0 | 0 | 0x37656388 | depth 1, k = 1 = 0x37656388 |
| 0 | 0x37656388 | 0 | 0x37656388 | unchanged |
| 1 | 0 | 0x37656388 | 0x37656388 | unchanged |
| 1 | 0 | 0x37656388 | 0x53cbb5f2 | depth 2, k = 2 = 0x53cbb5f2 |
| 0x9f | | | 0x11 | depth 0xa0, word at MENU + 0x117c = 0x11 |
| 0xa0 | | | 0x11 | unchanged |
| -1 | | | 0x22 | depth 0, k = 0 = 0x22 |
| -1 | | | 0xffffffff | unchanged |

### 9.4 `u3x_pm_weapon_stats`

SM + 0xe8 = 5; entries (u16 +2, u16 +4, index): (1, 1, 0), (0, 1, 1), (2, 3, 0x12), (1, 1, 0x14), (1, 1, 0x15);
weapon ids at image 0x13a6170 = 0xa000 + index; script data count 2, ids 0xe0000001, 0xe0000002; WS count 9 before.
The test stand-in of 0x748ef0 appends id: number = low byte of the id, value = (id & 0xffff) · 1000.

Calls: add 0xa000, add 0xa012, add 0xe0000002 (entries 1 and 4 add nothing). Result: count 3; blocks 0, 1, 2 hold
`_weapon-stats` + NUL; u32 +0x14 = 100, 118, 102; u64 +0x18 = 40960000, 40978000, 2000. Bytes of block 0 from +0:
`5f 77 65 61 70 6f 6e 2d 73 74 61 74 73 00` then six untouched bytes, then `64 00 00 00`, then the u64.

### 9.5 Handler runs

Setup: competitive type 1, mode word 2, 1 v 1, user 0 (team 0, place 1) wins 30 : 20, user 1 absent unless stated; CLOCK = 90000;
K0 = 300.0, K1 = 0.75, K2 = 2.5, KT = 1.0, F = 3·10^9, t = 1000.5 s worth of ticks; ROOMID 0x0102030405060708; H's
connection id 0x55; MENU state 2, MENU2 state 5; stats page wanted; REC(0) + 0x558 was 1.

Common to every run: ea[59] + 1; ea[94] = 0; REC(0) + 0x558 = 0 and saved first; 0x74b290, 0x6a3130 called; MENU
reset to 5 (MENU2 not, state 5); level request block `88 77 66 55 44 33 22 11 | cd ab 00 00 | 00 00 0a 00 | 00 ..`
(name hash 0x1122334455667788, name id 0xabcd from the test stand-ins); timer block 1, 300.75 (0x43966000), 302.5
(0x43974000); match state, booster words, 0x17fa983 = 0; Q floats 1.0; `param` + 0x18 = 90000, + 0x1c = 0.

| Run | Network effects in order | Users | Final stack (k = 1 ..) | Net state | Other |
|---|---|---|---|---|---|
| Stay, SEARCH 0 | RoomFlags; msg 0x105 `0110000000000000 0807060504030201` to 0x55; Leave | user 0 competitive | ROOT MP LOBBY STATS (show LOBBY with ROOT MP LOBBY) | 3, 90000 | 0x16e7171 = 0x16e7172 = 1; ea[61] + 1; ea[93] = 0 |
| Stay, SEARCH 1, MS not lead | RoomFlags; msg 0x105 | user 0 | ROOT MP FIND STATS | unchanged | 0x17d79e0 = 0x447a6000 (1001.5); ea[93] = 0x100 |
| Stay, SEARCH 1, MS leads | RoomFlags; msg 0x105; SetAttr4; SetAttr | user 0 | ROOT MP FIND STATS | unchanged | time as above |
| Leave (ABORT 1), SEARCH 0, PS leads, MS in room 0x4242 | 0x117 to PC; 0x117 to PS3; room note 0x4242; Leave | user 0 with A = 1 | ROOT MP LOBBY EXIT | 0x26, 90000 | ea[93] = 1; ea[61] unchanged |
| Leave, SEARCH 1, PS leads | room note 0; Leave | user 0 | ROOT MP EXIT | 0x26 | PS + 0x1334 = 1; SEARCH = 0; ea[93] = 0x101 |
| Leave, PS does not lead, Q + 0x198 = 0 | room note 0; Leave | user 0 | ROOT MP LOBBY EXIT | 0x26 | PS + 0x1334 = 1 |
| Leave with re-arm mark, PS does not lead, Q + 0x198 = 1 | room note 0; Leave | user 0 | ROOT MP EXIT | 0x26 | ea[91] + 1; ea[93] = 0x11 |
| Session-abort byte set, ABORT 0, PS room 0x77 (leads by equal ids) | 0x117 PC; 0x117 PS3; room note 0; Leave | user 0 | ROOT MP LOBBY EXIT | 0x26 | ABORT = 1; PS + 0x1334 = 1 |
| Stay, re-arm mark, switch on, SEARCH 1 | RoomFlags; msg 0x105; then `u3x_n13_rearm` | user 0 | as `u3x_n13_rearm` leaves it | 20 (set by it) | ea[92] + 1; ea[61] + 1; ea[93] = 0x110 |
| Stay, re-arm mark, switch off | RoomFlags; msg 0x105; Leave | user 0 | ROOT MP LOBBY STATS | 3 | ea[93] = 0 (SEARCH 0, no re-arm) |
| Stay, H null, timer block already 1, MENU state 6 | RoomFlags; Leave | user 0 | ROOT MP LOBBY STATS | 3 | no menu reset; timer block unchanged |
| Stay, user 1 present (team 1, loses), MENU2 state 1, WS count 7 before, one weapon entry (index 4) | RoomFlags; msg 0x105; Leave | user 0 (weapon stats: count 1, add 0xa004), then user 1 | ROOT MP LOBBY STATS | 3 | both menus reset; ea[60] + 2 |
| Stay, ABORT set by the game during user 0's booster call, user 1 present and losing | RoomFlags; msg 0x105 | user 0 with A = 0 (no abort loss); user 1 with A = 1 (0x5b0 + 2) | unchanged | unchanged | route row 1 |
| Stay, SEARCH 3, key NR | RoomFlags; msg 0x105; SetAttr4; SetAttr | challenge 0x78b made while SEARCH = 3 | ROOT MP FIND STATS | unchanged | ea[93] = 0x300 |
| Leave, SEARCH 0x01000002, ABORT 0x13, re-arm mark | room note 0; Leave | user 0 | ROOT MP EXIT | 0x26 | ea[93] = 0x213; ea[91] + 1 |
| Stay, SEARCH 0, word k = 0 already ROOT | RoomFlags; msg 0x105; Leave | user 0 | MP LOBBY STATS (show LOBBY with MP LOBBY) | 3 | |
| Leave, SEARCH 0, PS leads, word k = 0 already ROOT | 0x117 PC; 0x117 PS3; room note 0; Leave | user 0 | MP LOBBY EXIT | 0x26 | |

### 9.6 Floats (any result inside the tolerance of section 7 is right)

Timer block, K0 = 300, K1 = 0.75, K2 = 2.5:

| CLOCK | +4 | +8 |
|---|---|---|
| 0 | 0x3f400000 (0.75) | 0x40200000 (2.5) |
| 1 | 0x3f40da74 | 0x4020369d |
| 299 | 0x3fdf92c6 (1.7466667) | 0x405fc963 (3.4966667) |
| 90000 | 0x43966000 (300.75) | 0x43974000 (302.5) |
| 123456789 | 0x48c8f06c (411523.375) | 0x48c8f0a4 (411525.125) |
| -300 | 0xbe800000 (-0.25) | 0x3fc00000 (1.5) |
| 0x7fffffff | 0x4ada7410 (7158280) | 0x4ada7413 (7158281.5) |

Matchmaking time:

| t | F | KT | Result |
|---|---|---|---|
| 3001500000000 (0x2bad7575f00) | 3·10^9 | 1.0 | 0x447a6000 (1001.5) |
| 0 | 3·10^9 | 1.0 | 0x3f800000 (1.0) |
| 123456789012345 | 2.4·10^9 | 0.0 | 0x4748f054 (51440.328) |
| 16777217 | 1 | 0.0 | 0x4b800000 (16777216) |
| 7 | 2 | -0.25 | 0x40500000 (3.25) |
| 5 | 0 | 1.0 | 0x7f800000 (+infinity, exact) |

## 10. Kept functions

These functions of the group stayed as they were (`../reimpl2/G30/part_a.cpp`, `part_b.cpp`, `part_c.cpp`). Section 4
says what the queries answer (net game record, type, co-op, playlist key, re-arm switch), and what
`u3x_pm_party_vcall` and `u3x_pm_pg_clear` do. The two larger ones:

**`u3x_pm_lb_submits(base, s, u)`**: the weekly scores of local user u go to the leaderboards. A block of 0x40 bytes goes
with each score, zero except: +0x00 u32 the answer of game function 0x781ea0 for the user's profile, +0x04 s32 the sum of
the record's weekly play times (0x1f30 + 0x1f28), +0x08, +0x0c, +0x10 u32 the record's fields 0x1c58, 0x1f24, 0x1eac.

| Match | Boards (board number: record field with the score) |
|---|---|
| co-op, type 18 (0x12) too | 0x517: 0x1f2c; 0x515: 0x1f38 |
| any other whose results count (`u3x_pm_ranked`) | 0x514: 0x1c54; 0x515: 0x1f38; 0x516: 0x1f34 |
| any other | none |

Nothing is sent while the leaderboards are switched off (`u3x_lb_off`). ea[60] counts every call. Sending is
`u3x_lb_submit`'s work, which is not part of this group.

**`u3x_n13_rearm(base, s)`**: after a match found by matchmaking the player goes back to the matchmaking page with a new
search armed. The page stack becomes root, multiplayer, matchmaking (0x37656388, 0x53cbb5f2, 0xe35f0f1a) and that page is
shown; the match statistics page (0x0c3a3716) goes on top when the match has statistics to show. The marks of the last
search are cleared (image 0x17d7760, 0x17d7761, 0x17d79e4, `u3h_n09_reset`), and the search state becomes the one the
"Starting in" popup leaves behind when the player confirms it: armed (`u3h_m03`, `u3h_n02_arm`), net state 20 with its
clock now. The helper's search tick then starts the search as soon as the page is up.
