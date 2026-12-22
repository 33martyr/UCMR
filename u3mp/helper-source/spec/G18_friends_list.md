# G18. Friends: list fetch, own presence data, match time, friend row actions

The code: `../reimpl2/G18/redone.cpp`, written from this text only. Section 9 describes the functions of the group
that stayed as they were.

Behaviour description of five entry points of the friends module in `u3x_fixes.cpp`.
Rules are outcomes. Any structure, order of work, helper split or names are free unless a rule below says an order
is required (each such rule says why the game or another player can see it).

Numbers with 0x are hexadecimal. "Image X" means the address `base + X`. All values are little-endian. 32-bit clock
additions and subtractions wrap (two's complement). "s16 / s32 / u8 / u32 / u64" are signed / unsigned integers of
that width.

## 1. Purpose

The PS4 game kept the menu pages of the friend list but lost the module that fills them; the helper supplies it.
This group covers:

- the one-time **fetch of the friend list** from the account service;
- the player's own **presence data**: a 0x60-byte record describing what the player is doing (menus, searching, in a
  match, score, time left, party, rank), rebuilt every 1500 game-clock ticks and published to the account service
  only when it changed. Other players' helpers read it to fill their friend rows and to decide whether "Join Party"
  is offered;
- the **time left** in the running match and the match **end time** used in that record;
- the **quick-action menu** that opens when a row of the friend list is clicked.

No function of this group writes a log line.

## 2. What the new code must provide

All five are `extern "C"`, marked `U3X_FN`, with exactly these names and signatures (the C part, other C++ groups
and the helper's relocation profile refer to them by name):

| Declaration | Called by (unchanged) | When |
|---|---|---|
| `void u3x_friend_list_thread(uintptr_t base);` | the C part's per-frame tick while the list is marked busy; `u3x_friend_shutdown`, `u3x_match_players`, `u3x_friend_events` (other C++ code) while busy | first tick after net start or after a rebuild request |
| `void u3x_presence_tick(uintptr_t base, void *s);` | the C part's helper tick, every frame while friends are on and the list is set up | every frame |
| `int32_t u3x_match_time_left(uintptr_t base, void *s);` | `u3x_match_end_time` (and the C export `u3h_match_end_time` through it) | presence data |
| `int u3x_match_end_time(uintptr_t base, void *s, int64_t *out);` | `u3x_presence_tick`; the C export `u3h_match_end_time` forwards its arguments unchanged | presence data |
| `void u3x_friend_click(uintptr_t base, const int32_t *ev);` | `u3x_friends_row_click` (other C++ code) when a friend-list row is clicked outside the Invites tab | row click |

Parameters: `base` = game image base. `s` = the helper's state object, opaque here, only passed on. `out` = where the
end time (s64 seconds) is stored. `ev` = the game's list request, an array of s32 words; word 1 is the clicked row
index (no other word is used).

Internal helpers are free (names, number, shape). Put them in a namespace of your own, not `g18` and not the global
namespace (the code that stays in the same part already uses `g18`).

## 3. Existing project functions the new code may call

These are already declared (extern "C") in scope where the new code is placed; `QuickActions` is an existing type at
file scope. Do not redefine them. For a stand-alone test build, a test header may repeat these declarations.

| Declaration | What it does |
|---|---|
| `struct QuickActions { uint32_t argument, page; int32_t count; uint32_t pairs[16]; };` | the game's quick-action list: argument, page id, number of pairs, then (text id, action id) pairs |
| `int u3x_quick_action_add(QuickActions *q, uint32_t text, uint32_t action);` | appends one pair, returns 1; returns 0 and does nothing when the list already holds 8 pairs |
| `void u3h_fr_qa_push(uintptr_t base, void *q);` | shows a quick-action list on the menu (it removes the "View Profile" pairs and counts each removal in ea[77]; it shows nothing when the list ends up empty) |
| `uint8_t *u3h_fr_ent(uintptr_t base, uint32_t i);` | address of friend entry i (entries pointer + i x 0x240); no checks |
| `uint8_t *u3h_fr_pdata(uintptr_t base, uint8_t *e);` | the friend's 0x60-byte presence data record (section 4.3) when the entry carries one of this game, else null; no side effects |
| `int u3x_friend_in_session(uintptr_t base, const uint8_t *e);` | 1 when the friend of entry `e` is a member of the player's own party session, else 0 |
| `void u3x_friend_add(uintptr_t base, const uint8_t *id, const uint8_t *presence);` | if a listed friend (among the first "count" entries) has this id: sets that entry's refresh flag to 1, nothing else. Otherwise, when count < capacity: appends an entry (count + 1) holding the 0x24 id bytes and, when `presence` is not null, the 0x190 details bytes with refresh flag 0 (refresh flag 1 when `presence` is null), and adds 1 to ea[65]. When the list is full: nothing |
| `int32_t u3h_friend_count(uintptr_t base);` | number of friends the account service reports; negative = not available |
| `int32_t u3h_friend_get(uintptr_t base, uint32_t i, uint8_t *id, uint8_t *presence);` | writes friend i's id (0x24 bytes) and presence details (0x190 bytes) into the caller's areas; negative on failure, in which case it may leave the areas untouched |
| `int32_t u3h_presence_set(uintptr_t base, const uint8_t *details, uint32_t options);` | publishes the player's own 0x190-byte presence details; negative = failed |
| `uint32_t u3h_fr_key(uintptr_t base);` | the 32-bit network version word that opens every presence data record (it also keeps the game's copy of that word current) |
| `const char *u3h_text(uintptr_t base, void *s, uint32_t id);` | the localized text of a text id (in practice never null; treat null as an empty text) |
| `uint8_t *u3h_lg_profile(uintptr_t base, uint32_t user);` | the profile object of local user `user`, or null |
| `uint8_t *u3h_lg_rec(uintptr_t base, void *s, uint8_t *profile);` | the statistics record of a non-null profile (never null then). **It can change the profile's state word** (profile +0x7ae8) |
| `uint8_t *u3x_sym_table(void *s, uint32_t id);` | the data of a script symbol, or null |

Shared tools from `CONVENTIONS.h`: `at<T>(address)`, `rd<T>(pointer, offset)`,
`game_call<R>(address, args...)`, `ext_ea()` (u32 diagnostic words ea[]), `ext_eb()` (u32 words eb[]), `U3X_FN`,
`U3X_RO`.

Game functions (call with `game_call<int>(base + offset, base + object)`; only the low byte of the result is used
where noted):

| Image offset | Argument | Result |
|---|---|---|
| 0x7a2b10 | image 0x17dc298 (the party session) | int: number of players in the own party. A pure query; how often it is called is free |
| 0x727290 | image 0x17cb060 (the net game manager) | int; its low byte is presence byte 0x06. Side effects unknown: call it only while building a record for a running (not over) match |

"Seconds now" function: a pointer stored as a u64 at byte offset 16 of the `ext_eb()` words (eb[4] and eb[5]). Type
`int64_t (*)(void *)`, called with a null argument, returns the current time in seconds. The pointer may be null;
then "now" is 0. Side effects unknown: call it only when an end time is actually produced (section 5.2).

## 4. Records and layouts

### 4.1 The friend object (image 0x17caeb0, "NF")

| Offset | Type | Meaning |
|---|---|---|
| 0x00 | u32 | count: number of listed friends |
| 0x04 | u32 | capacity of the friend list |
| 0x08 | pointer | friend entries (0x240 bytes each); null = list not set up |
| 0x60 | 0x60 bytes | the presence data last published (4.3); all zero = nothing published |
| 0xc0 | s32 | game-clock value at which the presence data is due to be built again ("due time") |
| 0xc8 | u64 | busy marker of the fetch: non-zero = the fetch still has to run and the list must not be used |

A friend entry: +0x00 u8 refresh flag; +0x01 the friend's id (NUL-terminated text, 0x24 bytes); +0x28 the friend's
0x190-byte presence details (4.2), so the friend's state word is at entry +0x1b0 (s32: 0 offline, 1 in this game,
2 online elsewhere).

### 4.2 Presence details block (0x190 bytes, handed to `u3h_presence_set`)

| Offset | Size | Content when this group publishes |
|---|---|---|
| 0x000 | 0x80 | title text: the text of id 0xfd2de693 (`u3h_text(base, s, 0xfd2de693)`), at most 0x7f characters, the rest of the 0x80 bytes zero (byte 0x7f is always 0). Null text = empty title |
| 0x080 | 0x80 | status text: all zero |
| 0x100 | 0x80 | the 0x60-byte presence data record (4.3), then 0x20 zero bytes |
| 0x180 | u64 | 0x60 (number of data bytes) |
| 0x188 | 8 | zero |

Options argument of `u3h_presence_set`: always 3.

### 4.3 Presence data record (0x60 bytes), bit-exact

Other players' helpers decode this record (friend rows, the Join test of section 7), so every byte must be exactly
as given. The columns "No match", "Match running" and "Match over" are defined at the end of 4.4.

| Offset | Type | No match | Match running | Match over |
|---|---|---|---|---|
| 0x00 | u32 | `u3h_fr_key(base)` | same | same |
| 0x04 | u8 activity | 1 when a search runs (s32 at NET +0x40 non-zero), else 0 | 2 | 3 |
| 0x05 | u8 | own party size: low byte of game function 0x7a2b10 | same | same |
| 0x06 | u8 | 0 | low byte of game function 0x727290 | 0 |
| 0x07 | u8 party locked | 1 when bit 0 of the u32 at SES +0x204 is set; otherwise the byte at image 0x17c3570, copied as it is (any value) | same | same |
| 0x08 | u8 | net menu mode: the byte at NET +0x3e4 | same | same |
| 0x09..0x0b | | 0 | 0 | 0 |
| 0x0c | s32 | 0 | first score: s16 at image 0x17e338e, sign-extended | 0 |
| 0x10 | s32 | 0 | second score: s16 at image 0x17e34be, sign-extended | 0 |
| 0x14 | s32 | -1 | net game index: s16 at NGM +0x661c, sign-extended | same as running |
| 0x18 | s32 | -1 | rules byte: u8 at NGM +0x6a48, zero-extended | same as running |
| 0x1c..0x1f | | 0 | 0 | 0 |
| 0x20 | s64 | 0 | the end time of 5.2 when there is one, else 0 | 0 |
| 0x28 | u64 | party id: u64 at SES +0x18 | same | same |
| 0x30 | u32 | rank (see below) | same | same |
| 0x34 | u32 | experience (see below) | same | same |
| 0x38 | 8 x u32 | statistics words (see below) | same | same |
| 0x58 | u64 | 0 | 0 | 0 |

Own statistics, from the profile P = `u3h_lg_profile(base, 0)` and its record R = `u3h_lg_rec(base, s, P)`:

- P null: 0x30..0x57 all zero (and R is not asked for).
- P not null: the eight statistics words at 0x38 are, in this order, the u32 at R +0x5a4, +0x5a8, +0x5ac, +0x5b0,
  +0x5b4, +0x5b8, **+0x5c0, +0x5bc** (the last two as listed). They are filled whether or not the profile is loaded.
- Rank (0x30) = u32 at R +0x4fc and experience (0x34) = u32 at R +0x504 only when the profile's state word (u32 at
  P +0x7ae8) is 3 **as it stands after R was obtained**; otherwise both 0. Required order: the state must be judged
  after the `u3h_lg_rec` call, because that call can change the state (3 -> 2 or 1 -> 3), and the result differs.

### 4.4 Other game data

| Name | Image offset | Fields used |
|---|---|---|
| game clock | 0x17b4ba4 | s32, 300 ticks per second |
| second clock | 0x17b4ca4 | s32, same unit (a clock of the same game object) |
| NET (net state) | 0x17d5c58 | +0x08 u8 non-zero = LAN / not online; +0x0c s32 the net clock (300 ticks per second); +0x40 s32 non-zero = a search / matchmaking runs; +0x3e4 u8 net menu mode; +0x408 s32, meaning not known (must be 0 for Join / Invite, 5.4) |
| SES (party session) | 0x17dc298 | +0x18 u64 party id; +0x204 u32, bit 0 = session locked |
| NGM (net game manager) | 0x17cb060 | +0x34d u8 and +0x34e u8 two phase flags; +0x661c s16 net game index; +0x6808 s32 non-zero = a match exists; +0x6a24 u8 non-zero = the match is over / between rounds; +0x6a3c 32-bit float: the time limit in seconds; +0x6a48 u8 rules byte; +0x6a80 s32 and +0x6a84 s32 two end times in net-clock ticks |
| lock setting | 0x17c3570 | u8 "party locked" setting |
| selected player id | 0x17c3871 | 0x24 bytes |
| selected player other id | 0x17c3898 | u64 (an id of a service the helper does not support) |

"No match": s32 at NGM +0x6808 is 0. "Match running": that word is non-zero and the u8 at NGM +0x6a24 is 0.
"Match over": both non-zero.

Net game table: script symbol 0x3b9a067d (`u3x_sym_table(s, 0x3b9a067d)`): s32 entry count at +0, pointer to the
entries at +8; an entry is 0xd0 bytes; its s32 at +0xc is the game type.

### 4.5 Diagnostic counters (u32 words `ext_ea()[k]`, each +1 per event, wrapping)

| Word | Event |
|---|---|
| ea[65] | a friend appended (done inside `u3x_friend_add`) |
| ea[68] | the fetch found the service count negative |
| ea[70] | a changed presence record is about to be published (counted whether or not the publish succeeds) |
| ea[71] | a presence publish failed |
| ea[78] | a friend row click was accepted (valid row) |

No other ea / eb word is written by this group.

## 5. Rules

### 5.1 Friend list fetch: `u3x_friend_list_thread(base)`

- When the list is empty (count 0): the service count is asked once (`u3h_friend_count`). A negative answer counts
  ea[68] and is treated as 0. The number fetched is the smaller of that count and the capacity (NF +0x04).
- Friends 0 .. n-1 are fetched with `u3h_friend_get` and each one is handed to `u3x_friend_add` with its id and its
  details (never a null details pointer). The id area (0x24 bytes) and the details area (0x190 bytes) handed to the
  service must be all zero before each fetch, so a failed or partial fetch adds what the service wrote over zeros
  (a failed fetch that writes nothing adds a friend with an empty id and empty details). The result of
  `u3h_friend_get` does not stop the fetch.
- Required order: friends are fetched and added in index order 0, 1, 2, ... The list shows them in that order until
  the next sort, and when two fetched friends have the same id the first one keeps its entry and details while the
  later one only sets that entry's refresh flag (rule of `u3x_friend_add`).
- When the list is not empty: nothing is fetched and the service count is not asked.
- In every case the busy marker (u64 at NF +0xc8) is 0 when the function returns. Nothing else of NF is written
  directly (entries change only through `u3x_friend_add`).

### 5.2 Match time left and end time

**Time left** `u3x_match_time_left(base, s)`: the time left in the running match, in net-clock ticks; 0 means
"no time limit or unknown". Result 0 when any of the following holds (an unordered set; a test may rely only on
what it reads existing, e.g. the game type is read only from an entry that exists):

- the net game table is missing;
- the net game index (s16 at NGM +0x661c) is negative or not below the table's entry count;
- the table's entries pointer is null;
- the game type of that entry is 4, 9, 11, 13, 16 or 18 (game types without a time limit; every other value, 8 and
  17 included, has one).

Otherwise the result comes from the first source that applies:

1. phase flag NGM +0x34e non-zero: d = (s32 at NGM +0x6a80) - (net clock), a wrapping 32-bit difference read as s32;
2. else phase flag NGM +0x34d non-zero: the same with the s32 at NGM +0x6a84;
3. else the time limit f (the 32-bit float at NGM +0x6a3c, seconds).

Required exact value (it ends up in the presence record that other players read):

- sources 1 and 2: result = trunc(d x 300 x 7158279 / 2^31), computed exactly (no intermediate rounding);
- source 3: result = trunc(f x 300), the exact product of the float's value and 300;
- trunc = toward zero. A value outside the s32 range, an infinite f or a NaN f gives 0x80000000 (INT32_MIN).

7158279 / 2^31 is the value of the float pattern 0x3b5a740e (one tick in seconds, slightly above 1/300). For |d| up
to 41297762 the result of sources 1 and 2 equals d. The results are exact values: the `f_*` tools of CONVENTIONS.h
round every product to single precision and do not meet them (example 7158278.0 -> 2147483400).

**End time** `u3x_match_end_time(base, s, out)`: tl = the time left above. When tl is 0: result 0 and `*out` is not
written. Otherwise: result 1 and `*out` = now - trunc(e x 7158279 / 2^31), where

- now = the "seconds now" function's result (0 when its pointer is null);
- e = (second clock, image 0x17b4ca4) - ((net clock) + tl), with 32-bit wrapping arithmetic, read as s32;
- trunc toward zero, exact (the value always fits; it equals e / 300 truncated for |e| up to 41297762).

A tl of 0x80000000 is not 0: an end time is produced from it.

### 5.3 Presence tick: `u3x_presence_tick(base, s)`

- Nothing at all (no call, no write) when the LAN byte (NET +0x08) is non-zero, or when the game clock is below the
  due time (signed s32 comparison of clock < NF +0xc0).
- Otherwise the due time becomes (game clock) + 1500, whether or not anything is published afterwards. This sets the
  rhythm of later publishes, so it must hold even when the record turns out unchanged.
- A new record is built as in 4.3 (`u3h_fr_key` is asked once per built record).
- When the new record equals the published copy (NF +0x60, all 0x60 bytes): nothing more (no publish, no counter).
- Otherwise: the published copy becomes the new record, ea[70] counts, and the details block of 4.2 holding the new
  record is published once with `u3h_presence_set(base, details, 3)`.
- When that publish returns a negative value: the published copy becomes all zero (so the next build publishes
  again), the due time becomes (game clock) + 3000, and ea[71] counts. The game clock does not move during the
  publish call, so reading it before or after that call is free.
- After net start the due time is 0 and the published copy is zero, so the first tick at a non-negative clock
  publishes at once.

### 5.4 Friend row click: `u3x_friend_click(base, ev)`

- In every case, the u64 at image 0x17c3898 becomes 0.
- The click is ignored (nothing else happens) when the list is busy (NF +0xc8 non-zero), when the row (ev word 1) is
  negative or not below count (NF +0x00), or when the entries pointer is null.
- Otherwise: the friend's 0x24 id bytes (entry +0x01) are copied to image 0x17c3871 and ea[78] counts. Then a
  quick-action list with argument 0 and page 0xecc3219d is handed once to `u3h_fr_qa_push`. Required order: the
  selected id is in place before the list is handed over: the friend-actions page header, the mute row and the
  actions all read the player from that id, and whether the game reads it already while the list is handed over is
  not known.
- Pairs (text id / action id), in this order. Required order: the player sees the menu rows in this order.

| Row | Text id | Action id | Present when |
|---|---|---|---|
| Join Party | 0xb1600ce3 | 0x0ace8463 | "free to party" (below) and "joinable" (below) |
| Invite to Party | 0x4a555973 | 0x45a9c65b | "free to party" |
| View Profile | 0x4040b706 | 0x3fe6f70e | always (`u3h_fr_qa_push` removes it and counts it; it must be in the list handed over) |
| Statistics | 0x2962edc6 | 0x089143ea | always |
| Report Player | 0xc5790997 | 0x0ecbd5bd | LAN byte (NET +0x08) is 0 |

"Free to party": the friend is not in the own party session (`u3x_friend_in_session` gives 0), no search runs (s32
at NET +0x40 is 0) and the s32 at NET +0x408 is 0.

"Joinable": D = the friend's presence data record (`u3h_fr_pdata`). Joinable when D is not null and every row of
this table holds (an unordered set, sorted by field):

| Field | Holds when |
|---|---|
| entry +0x1b0 (the friend's state word) | it is 1 (in this game) |
| D byte 0x04, with the own party size (signed, from game function 0x7a2b10) | not (own party size >= 2 and D byte 0x04 = 2): a party of two or more cannot join a friend whose match is running |
| D byte 0x07 | it is 0 (the friend's party is not locked) |
| D byte 0x08 | it is neither 1 nor 4 |

How often `u3h_fr_pdata`, `u3h_fr_ent`, `u3x_friend_in_session` and game function 0x7a2b10 are called, and in which
order these conditions are tested, is free (all are side-effect-free queries).

## 6. Edge cases

| Function | Input | Outcome |
|---|---|---|
| list fetch | count 3 already | no service call; busy marker 0; list unchanged |
| list fetch | count 0, service -1 | ea[68] +1; no fetch; count 0; busy 0 |
| list fetch | count 0, capacity 0, entries null (not set up / torn down) | service count asked; no fetch; busy 0 |
| list fetch | busy marker already 0, count 0 | the fetch still runs (the marker is not a precondition) |
| time left | game type 8 or 17 | has a time limit (not 0) |
| time left | both phase flags set | source 1 (+0x6a80) |
| time left | end time equals net clock | 0 (and so the end time reports "none") |
| time left | end time already past | negative result (e.g. -600) |
| end time | seconds-now pointer null | now = 0, result still 1 |
| end time | tl = 0x80000000 | result 1, computed from it |
| presence tick | clock negative and due 0 | nothing |
| presence tick | `u3h_lg_rec` changes state 3 -> 2 | rank / experience 0, statistics words still filled |
| presence tick | title text longer than 0x7f | first 0x7f characters, byte 0x7f zero |
| presence tick | title text null | published anyway with an empty title |
| presence tick | match running, `u3x_match_end_time` gives 0 | byte 0x20..0x27 zero, other match fields set |
| friend click | busy / row -1 / row = count / entries null | only image 0x17c3898 = 0; no id copy, no counter, no push |
| friend click | same id in a party member slot whose "in use" byte is 0 | not in session (Join / Invite offered) |

## 7. Examples

### 7.1 Time left, sources 1 and 2 (d = end - net clock)

| d | result |
|---|---|
| 0 / 1 / -1 | 0 / 1 / -1 |
| 299 / 300 / 9000 | 299 / 300 / 9000 |
| 16777217 | 16777217 |
| 41297762 | 41297762 |
| 41297763 | 41297764 |
| -41297763 | -41297764 |
| 100000000 / -100000000 | 100000002 / -100000002 |
| 2147483596 | 2147483647 |
| -2147483596 | -2147483647 (0x80000001) |
| 2147483597, 2147483647, -2147483597, -2147483648 | 0x80000000 |
| end 0x80000000, net clock 1001 (d = 2147482647) | 2147482698 |

### 7.2 Time left, source 3 (time limit float)

| f (pattern) | result |
|---|---|
| 600.0 | 180000 |
| 480.0 / 1800.0 | 144000 / 540000 |
| 0.5 / 2.5 / -2.5 | 150 / 750 / -750 |
| -1.0 | -300 |
| 0x3b5a740e (0.0033333334) | 1 |
| 0x3b5a740d | 0 |
| 0x3dcccccd (0.100000001) | 30 |
| 0x3dcccccc (0.099999994) | 29 |
| 0x3c23d70a (0.01) | 2 |
| -0.001 / 0.0 / -0.0 / 0x00000001 / 1e-40 | 0 |
| 5592405.0 | 1677721500 |
| 7158278.0 / -7158278.0 | 2147483400 / -2147483400 |
| 7158279.0, -7158279.0, 1e30, +inf, -inf, NaN | 0x80000000 |

### 7.3 Time left, table cases

| Situation | result |
|---|---|
| table count 0, index 0 | 0 |
| index -1 / index = count / entries pointer null | 0 |
| type 4 (also 9, 11, 13, 16, 18) | 0 |
| types 0..20 other than those | time from the sources |

### 7.4 End time (now = 1000000 from the seconds-now function)

e = second clock - (net clock + tl); listed is now - `*out`:

| e | now - out |
|---|---|
| -6000 | -20 |
| -301 / -300 / -299 | -1 / -1 / 0 |
| 0 / 299 / 300 / 301 | 0 / 0 / 1 / 1 |
| 16777499 | 55924 |
| 41297762 / 41297763 | 137659 / 137659 |
| 1258291169 | 4194303 |
| 2147483647 | 7158278 |
| -2147483648 | -7158279 |

Whole-function cases (net clock = second clock = 1000 unless given, now 1000000):

| Situation | time left | end time result, `*out` |
|---|---|---|
| limit 600.0 s, no phase flag | 180000 | 1, 1000600 |
| flag +0x34e, end 10000 | 9000 | 1, 1000030 |
| flag +0x34d, end 5000 | 4000 | 1, 1000013 |
| flag +0x34e, end 1000 | 0 | 0, untouched |
| flag +0x34e, end 400 | -600 | 1, 999998 |
| limit 7158279.0 (tl 0x80000000), clocks 5000 | 0x80000000 | 1, now + 7158279 |
| seconds-now pointer null, e = -600 | (3000) | 1, 2 |

### 7.5 Presence tick

Base situation: online (LAN byte 0), game clock 100, due 0, published copy zero, `u3h_fr_key` = 0x01190001, party
size 1, profile state 3, record words R +k = 0x1000 + k, publish succeeds. Unlisted fields are as in 4.3.

| Situation | publishes | due after | record (selected fields) |
|---|---|---|---|
| LAN byte 1 | 0 | 0 (unchanged) | published copy untouched |
| clock 100, due 101 | 0 | 101 | - |
| clock -5, due 0 | 0 | 0 | - |
| menus, clock = due = 100 | 1 (ea[70] 1) | 1600 | act 0, size 1, idx -1, rules -1, rank 0x14fc, exp 0x1504, stats 15a4,15a8,15ac,15b0,15b4,15b8,15c0,15bc |
| same again at clock 100 | none more | 1600 | - |
| then clock 1600, nothing changed | none more | 3100 | - |
| search word 7, party 3, party id 0xabcdef12345, menu byte 0x34 | 1 | 1600 | act 1, size 3, menu 0x34, party id 0xabcdef12345 |
| lock setting 5, session bit clear | 1 | 1600 | byte 7 = 5 |
| session bit 0 set (setting 0 or 5) | 1 | 1600 | byte 7 = 1 |
| profile null | 1 | 1600 | 0x30..0x57 zero |
| profile state 2 | 1 | 1600 | rank 0, exp 0, stats filled |
| `u3h_lg_rec` turns state 3 into 2 | 1 | 1600 | rank 0, exp 0, stats filled |
| `u3h_lg_rec` turns state 1 into 3 | 1 | 1600 | rank 0x14fc, exp 0x1504 |
| match running: index 2 (type with limit 600 s), rules 0xfe, function 0x727290 gives 0x1ff, scores -3 / 25, net clock = second clock = 50 (game clock 100) | 1 | 1600 | act 2, byte 6 0xff, first -3, second 25, idx 2, rules 254, end 1000600 |
| match running, type 4, scores 7 / -32768 | 1 | 1600 | act 2, first 7, second -32768, idx 2, end 0 |
| match running, index -1 | 1 | 1600 | act 2, idx -1, rules 0, end 0 |
| match over: index 2, rules 3, search word 1, scores 7 | 1 | 1600 | act 3, byte 6 0, scores 0, idx 2, rules 3, end 0 |
| publish fails | 1 (ea[70] 1, ea[71] 1) | 3100 | published copy all zero |
| ... then clock 3100, publish succeeds | 1 more (ea[70] 2) | 4600 | published copy = new record |

Published details in the base case: title "UNCHARTED 3" (from `u3h_text`), status zero, record at +0x100, u64 0x60 at
+0x180, state field zero, options 3.

### 7.6 Friend list fetch (capacity 100 unless given; service names f000, f001, ...)

| Situation | service gets | count after | entries |
|---|---|---|---|
| count already 3 | 0 | 3 | unchanged |
| service -1 | 0 | 0 | ea[68] 1 |
| service 5 | 5 | 5 | f000..f004, flags 0, details from the service, ea[65] 5 |
| service 120 | 100 | 100 | f000..f099 |
| capacity 0, entries null | 0 | 0 | - |
| service 3, get 1 fails writing nothing | 3 | 3 | f000, "" (empty id, zero details, flag 0), f002 |
| service 3, friend 2 has the same id as friend 0 | 3 | 2 | f000 (flag 1, details of friend 0), f001 |
| service 4: f000, failed get, f000, "" | 4 | 2 | f000 (flag 1), "" (flag 1) |

The busy marker is 0 after every row.

### 7.7 Friend click (row 1 of 3, friend "fr1", state 1, record D present and all zero, own party 1, online,
no search, not in session unless given)

| Situation | pairs handed over (by row name) |
|---|---|
| base | Join, Invite, View Profile, Statistics, Report |
| no presence record | Invite, View Profile, Statistics, Report |
| friend state 2 | Invite, View Profile, Statistics, Report |
| D byte 7 = 1 | Invite, View Profile, Statistics, Report |
| own party 2, D byte 4 = 2 | Invite, View Profile, Statistics, Report |
| own party 1 (or 0), D byte 4 = 2 | Join, Invite, View Profile, Statistics, Report |
| own party 2, D byte 4 = 3 | Join, Invite, View Profile, Statistics, Report |
| D byte 8 = 1 or 4 | Invite, View Profile, Statistics, Report |
| D byte 8 = 2, 3 or 5 | Join, Invite, View Profile, Statistics, Report |
| search word (NET +0x40) set | View Profile, Statistics, Report |
| NET +0x408 set | View Profile, Statistics, Report |
| friend in the own party session | View Profile, Statistics, Report |
| LAN byte 1 | Join, Invite, View Profile, Statistics |

In every accepted row: argument 0, page 0xecc3219d, image 0x17c3871 = "fr1" (0x24 bytes), image 0x17c3898 = 0,
ea[78] +1, exactly one `u3h_fr_qa_push`.

## 8. Helper build constraints

- The code is compiled with: `--target=x86_64-unknown-elf -std=c++20 -O2 -ffreestanding -fno-builtin -fPIC
  -fvisibility=hidden -mno-red-zone -mno-sse -fno-stack-protector -fno-exceptions -fno-rtti -fno-jump-tables
  -nostdlibinc`. No library at all: only `<stdint.h>`.
- Every function carries `U3X_FN`; entry points are `extern "C"`.
- No `float` / `double` values anywhere (the part is built without SSE). 64-bit integer multiply and divide are
  fine; 128-bit division is not (it needs a library routine).
- No string literals; constants that must live in memory go into `U3X_RO` arrays. No static tables of game values
  (write ids, offsets and game types as immediates in code).
- There is no `memset` / `memcpy` in the helper. Do not zero or copy the 0x190-byte details block or the 0x60-byte
  record with aggregate initialisation (`= {}`), struct assignment or anything else the compiler may turn into such a
  call; use explicit byte or word loops and check that the object file has no undefined `memset` / `memcpy`.
- Large local buffers (0x190 + 0x60 + 0x24 bytes) on the stack are fine.

## 9. Kept functions

These functions of the group stayed as they were (`../reimpl2/G18/part.cpp`). NF, the entry and the details block are
those of section 4; "the id" of an entry is its text at +0x01. While the list is busy (NF +0xc8 non-zero) nobody may
use it.

Fields of NF that only these functions and G19 use: +0x10 u32 number of players met, +0x14 u32 their capacity, +0x18
pointer to the players-met entries (0x28 bytes each: id, then a u32), +0x20 u8 "the history changed", +0x48 and +0x50
pointers to two details blocks, +0xe0 u64 busy marker of the history upload, +0xe8 u32 capacity, +0xec u32 number and
+0xf0 pointer of the new-players list (0x24 bytes per id).

| Function | What it does |
|---|---|
| `int u3x_strcasecmp(const char *a, const char *b)` | Compares two texts with the letters A to Z counted as a to z, bytes unsigned. 0 = equal, -1 = `a` comes first, 1 = `b` comes first; a text that is the start of the other comes first. |
| `int u3x_friend_in_session(uintptr_t base, const uint8_t *e)` | 1 when the friend of entry `e` is one of the members in use of the player's own party session (10 records), else 0. |
| `uint8_t *u3x_friend_find(uintptr_t base, const void *id)` | The first friend entry with that id; null when there is none or while the list is busy. |
| `void u3x_friend_add(uintptr_t base, const uint8_t *id, const uint8_t *presence)` | A friend already listed only gets its refresh flag set to 1. A new one becomes the last entry while there is room (ea[65] counts): with details given they are copied and the refresh flag is 0, without them the flag is 1. |
| `void u3x_friend_refresh_one(uintptr_t base, uint8_t *e)` | Reads the friend's presence details again (`u3h_presence`); a failed read leaves them empty and counts in ea[66]. The refresh flag becomes 0. |
| `void u3x_friend_refresh(uintptr_t base)` | Unless the list is busy: reads every entry again whose refresh flag is set, sorts the list (`u3h_fr_sort`, always) and counts in ea[67]. |
| `void u3x_friend_init(uintptr_t base)` | Unless friends are off (ea[1] bit 0x20): sets NF up with the helper's storage (`u3h_friend_storage`): 100 friends, 50 players met, 16 new players, all lists empty, the history mark 1, the published presence record zero, the due time 0 and the busy marker 1, so that the fetch runs at the next tick. ea[64] counts. |
| `void u3x_friend_shutdown(uintptr_t base, void *s)` | Unless friends are off or the list is not set up: lets a waiting fetch run first, publishes a presence with the title only, then empties NF (numbers, capacities and pointers become 0). ea[69] counts. |
| `void u3x_presence_clear(uintptr_t base, void *s)` | The published record (NF +0x60) becomes zero and a details block with nothing but the title text is published. |
| `void u3x_met_click(uintptr_t base, const int32_t *ev, uint8_t *target)` | A row of the players-met list was clicked, see below. |
| `void u3x_wait_popup(uintptr_t base, uint32_t text_id, uintptr_t callback)` | Shows the game's wait popup, see below. |

**A players-met row clicked.** Nothing while the list is busy, when the row (ev word 1) is not one of the list, or when
the list has no storage. Otherwise the player's id goes to `target` and to the selected player's id (image 0x17c3871),
ea[79] counts, and a quick-action list with argument 0 and page 0x99ab57c2 is shown through `u3h_fr_qa_push`: Add
Friend (0x910fb4f9 / 0x20d51153), View Profile (0x4040b706 / 0xe1810202), Statistics (0x2962edc6 / 0x089143ea) and,
unless the match is a LAN match, Report Player (0xc5790997 / 0x0ecbd5bd).

**The wait popup.** The popup's text (the u32 at +8 of the record at the menu's +0x1498; menu = image 0x17bd080)
becomes `text_id`. The popup page 0x471007a1 gets `callback` as its event handler: the menu's handler table (number at
+0x2160, entries of 0x18 bytes from +0x2168: u32 page id, pointer at +8, two u32 at +0x10) keeps one entry for that
page, which is used again; a new one is added only while there is room (0x37 entries). Without room the popup is not
shown. Then game function 0x651940 shows the page.
