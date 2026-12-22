# G40. Getting a player of this machine back into the match

The code: `../reimpl2/G40/redone.cpp`, written from this text only. Section 10 describes the functions of the group
that stayed as they were.

Behaviour description: what the code must achieve, not how.

## 1. Purpose

In a multiplayer match the PS4 game no longer brings a player of THIS machine back after a death or after joining:
nothing blacks out that player's screen while the area of his spawn point streams in, spawns him once it is there,
or clears away his body when his respawn delay has run out. This group does that every frame (matching PS3 1.19),
together with the kill for staying out of bounds, and answers three level-streaming questions on the way: does the
level have a default spawner, request the streaming area of a chosen spawn position, are the levels a spawner
depends on present.

The spawn, the kill and the body removal are done by functions of the game itself; the game then informs the other
consoles and PCs itself. Nothing of this group is put into a packet by the helper.

## 2. What the new code must provide

All of it goes into the helper's C++ part (appended to `u3x_fixes.cpp`) under the rules of `reimpl2/CONVENTIONS.h`.

| Name | Signature | Result |
|---|---|---|
| `u3x_spawn_levels_ready` | `int u3x_spawn_levels_ready(uintptr_t base, void *s, uint32_t spawner)` | exactly 1 or 0 (6.1) |
| `u3x_spawn_region_request` | `void u3x_spawn_region_request(uintptr_t base, void *s, uint8_t *p, uint32_t spawner)` | none (6.2) |
| `u3x_default_spawner_exists` | `int u3x_default_spawner_exists(uintptr_t base, void *s)` | exactly 1 or 0 (6.3) |
| `u3x_respawn_tick` | `void u3x_respawn_tick(uintptr_t base, void *s, uint8_t *p, int idx)` | none (6.4) |

All four are `extern "C"` and `U3X_FN`, with exactly these names and signatures: they are declared earlier in
`u3x_fixes.cpp` and called from the C part, from other groups and from the test rigs. Parameter names, internal
helpers, namespaces and constant names are free.

Parameters: `base` = load address of the game image (every game address below is `base + offset`); `s` = the
helper's state object; `p` = the net player record (5.1) of a player on this machine; `spawner` = a spawner id; `idx` = the local
player number, 0 or 1.

Callers (unchanged, for context; all on the game thread, nothing is locked):
- `u3x_respawn_tick`: every frame, for each existing net player record of this machine (at most two), from the helper's
  local-player tick (`u3x_net_local_players_tick`). That caller does nothing when native 53 or native 62 (5.4) is
  null, so both are set whenever `u3x_respawn_tick` runs.
- `u3x_spawn_region_request` and `u3x_spawn_levels_ready`: through the C exports `u3h_spawn_region_request` and
  `u3h_spawn_levels_ready`, which forward to them unchanged.
- `u3x_default_spawner_exists`: from `u3x_spawn_locator` (another, existing function) when the wanted spawner does
  not exist.

Call sites inside the group (the test rigs put stand-ins there):
- `u3x_respawn_tick` reaches the spawn helpers only through the `u3h_` exports `u3h_spawn_fade`,
  `u3h_spawn_locator`, `u3h_spawn_region_request`, `u3h_spawn_levels_ready`, and uses `u3x_late_join_fade` and
  `u3x_replication` by those names.
- `u3x_spawn_region_request` uses `u3x_spawn_locator`, `u3x_netgame_cur` and `u3x_dc_type_object` directly.

## 3. Build constraints

- Flags: `-ffreestanding -fno-builtin -mno-sse -O2`, no library, no exceptions, no RTTI, no jump tables.
- Every function `U3X_FN`; constant byte or text arrays `U3X_RO`; no string literals outside `U3X_RO` arrays; no
  static tables of game values. No float or double passed or returned by value. This group does no float arithmetic.
- Game functions: `game_call<Result>(base + offset, args...)`; a function whose address is stored in memory (natives,
  table entries, the string id function, the filter entry) is called the same way with that address. Game data:
  `at<Type>(base + offset)`, fields `rd<Type>(pointer, offset)`.
- Blocks handed to the game (64-byte locator, 0x20-byte request, the 16 position bytes, 264-byte pending list) are
  16-byte aligned locals.
- u8 results of game functions, natives and table entries count by their low byte only (the rest of the register is
  undefined).

## 4. Existing project functions the new code may call

Declare them `extern "C"` exactly as below (`u3h_ext` already comes with CONVENTIONS.h).

```
int u3h_mp_code_is(uintptr_t base, uint32_t off, const char *hex12);
uint32_t u3h_crc_sid(const char *p);
void *u3x_dc_type_object(uintptr_t base, uint32_t key);
uint8_t *u3x_netgame_cur(uintptr_t base, void *s);
int u3x_spawn_locator(uintptr_t base, void *s, uint8_t *p, void *loc, uint32_t spawner, uint32_t index);
int u3h_spawn_locator(uintptr_t base, void *s, uint8_t *p, void *loc, uint32_t spawner, uint32_t index);
void u3h_spawn_fade(uintptr_t base, void *s, uint8_t *p, int on);
void u3h_spawn_region_request(uintptr_t base, void *s, uint8_t *p, uint32_t spawner);
int u3h_spawn_levels_ready(uintptr_t base, void *s, uint32_t spawner);
int u3h_np_has_effect(void *s, uint8_t *p, uint32_t h);
int u3h_np_alive(void *s, uint8_t *p);
uint32_t u3h_respawn_delay(void *s, uint8_t *p);
int64_t u3h_f_ticks(uint32_t f, int64_t half);
uint8_t *u3h_screen_player(uintptr_t base, uint8_t *p);
int u3h_net_late_joining(uintptr_t base);
int u3h_net_coop_mode(uintptr_t base, void *s);
int32_t u3h_netgame_type(uintptr_t base, void *s);
int u3h_vis_oob_tick(uintptr_t base, void *s, uint8_t *p, uint8_t *pl, int32_t now, int test);
void u3h_camera_tick(uintptr_t base, void *s, uint8_t *p, int idx);
int u3x_late_join_fade(uintptr_t base, void *s, const uint8_t *p);
void u3x_replication(uintptr_t base, void *s, uint8_t *np, uint8_t *player);
```

Black boxes (their own behaviour belongs to other groups):

| Function | Role | Kind |
|---|---|---|
| `u3x_spawn_locator(base, s, p, loc, spawner, index)` / `u3h_spawn_locator(...)` (the export forwards to it) | Asks the game for the 64-byte locator of spawn point `index` of the spawner (written into `loc`; its first 16 bytes are the position); 1 when the game found it, else 0. When the spawner does not exist it first asks `u3x_default_spawner_exists`, and with no default spawner either it returns 0 at once, counting a refusal of its own. | effect |
| `u3h_spawn_fade(base, s, p, on)` | Tells the game how dark `p`'s screen must be (on = 1: black, 0: clear). One event and one counter per call. | effect |
| `u3x_late_join_fade(base, s, p)` | The fade (1 or 0) fitting a player who came into a match already under way and has no spawn yet; it counts its own use. | effect |
| `u3h_vis_oob_tick(base, s, p, pl, now, test)` | Out-of-bounds grid test of character `pl`; it keeps the kill time `p`+0x848 up to date. Result unused here. | effect |
| `u3x_replication(base, s, np, player)` | Sends this frame's state of net player `np` with character `player` (may be null). | effect |
| `u3h_camera_tick(base, s, p, idx)` | What the screen of `p` shows this frame (death and spectate cameras; may request fades). | effect |
| `u3h_spawn_region_request`, `u3h_spawn_levels_ready` | Forward to this group's 6.2 and 6.1. | effect |
| `u3h_mp_code_is(base, off, hex12)` | 1 when the 12 bytes at image offset `off` equal the 24 lower-case hex digits of `hex12`. | query |
| `u3h_crc_sid(text)` | The game's 32-bit checksum of a level name (used to find a level). | query |
| `u3x_dc_type_object(base, key)` | The type object the game keeps under id `key`, or null. | query |
| `u3x_netgame_cur(base, s)` | The net game record in play (5.3), or null. | query |
| `u3h_np_has_effect(s, p, h)` | Non-zero when `p` carries the effect with id `h`. | query |
| `u3h_np_alive(s, p)` | Non-zero when `p` counts as alive. | query |
| `u3h_respawn_delay(s, p)` | How long `p` must wait before a respawn, in seconds, as a 32-bit float pattern. | query |
| `u3h_f_ticks(f, half)` | Pure: float pattern `f` (seconds) to net ticks (300 per second) minus `half` half-seconds, cut toward zero; for example (5.0, 1) gives 1350, (1.0, 1) gives 150, (0.5, 1) gives 0, (smallest denormal, 1) gives -150. | query |
| `u3h_screen_player(base, p)` | The character on `p`'s screen, or null. | query |
| `u3h_net_late_joining(base)` | Non-zero while this machine is joining a match already running. | query |
| `u3h_net_coop_mode(base, s)` | Non-zero in a co-op game type. | query |
| `u3h_netgame_type(base, s)` | Game type in play. | query |

## 5. Records and globals

### 5.1 Net player record `p`

| Offset | Type | Meaning |
|---|---|---|
| +0x10 | handle (5.5) | the player's body (character object) |
| +0x60 | u8 | non-zero: this group leaves the player alone |
| +0x61 | u8 | non-zero: the player is not to be spawned now |
| +0x1e8 | s32 | screen number (0 or 1 occur) |
| +0x21c | s32 | team; 1 = hunters in co-op |
| +0x39c | s32 | net time of the last death |
| +0x3a0 | s32 | net time of the last spawn |
| +0x3a8 | s32 | net time of the last spawn request the host answered; 0 = none |
| +0x3b4 | u32 | id of the spawner to use |
| +0x420 | u8 | non-zero: a respawn request is outstanding |
| +0x424 | u32 | spawn point number inside that spawner |
| +0x5f9 | u8 | the player joined late |
| +0x7c0 | s32 | spawn progress: 0 = not started, 1 = waiting for levels, 2 = ready to spawn |
| +0x848 | s32 | net time at which the kill for being out of bounds is due; <= 0 = none |

### 5.2 Globals (image offsets)

| Offset | Type | Meaning |
|---|---|---|
| 0x17b4ca4 | s32 | net clock, 300 ticks per second |
| 0x17cb060 | object | the net game manager |
| 0x1afcf10 | object | the level streamer; u8 at +0x8a10 is copied into area requests |
| 0x1702720 | pointer to function | the string id function F: F(s32 0, text, s32 1) returns the u32 id of a text |
| 0x1805fa0 + 0x270 x n | object | HUD of screen n |
| 0x1bb9508 + 0x10 x n | u32 | id word of the handle of screen n's character (identifies the current life) |

### 5.3 Tables reached through other functions

- Net game record in play (from `u3x_netgame_cur`): u32 net game id at +0, u32 map id at +4.
- Map table: the value of script symbol 0x0dec97a4 through native 13 (pointer, may be null): s32 entry count at +0,
  pointer to the entries at +8; entries are 0x98 bytes: u32 map id at +0, pointer to a level name text at +0x70
  (may be null or empty).
- Level object (from native 42): u32 state at +0x30; 8 = loaded, 0xc = failed.
- Spawner list: the level object returned by game function 0x72fb00 has at +0x190 a pointer to the list (may be
  null); list +8 = pointer to an array of spawner pointers (may be null), list +0x10 = s32 count.
- Tag table of a spawner: pointer at spawner +0x68 (may be null) to {pointer to entries at +0, u32 count at +8}.
  Entries are 16 bytes {+0: u32 tag id; +8: pointer to a value}, sorted ascending by tag id (unsigned); one tag
  id may occur in several consecutive entries. A value: +0 16-bit type, +8 an 8-byte pointer P.
  - type 0xd: P leads to a u32 id;
  - type 5: P leads to an 8-byte cell holding a text pointer;
  - type 1: P leads to a u32.
  Tags used: 0x5bfae217 (default spawner), 0x38a0841f (a level this spawner depends on). For types 5 and 0xd, P is
  valid whenever the value exists.

### 5.4 State object `s`, natives, helper words

Native k = the function whose address is the u64 at `s` + 768 + 8 x k:

| k | Arguments | Result | Meaning | Kind |
|---|---|---|---|---|
| 13 | u32 symbol id | pointer | script symbol value | query |
| 42 | streamer; u32 checksum of a level name | pointer | the level object, or null when unknown | query |
| 53 | `p`; u32 spawner id; s32 1 | u8 | the game's spawn of a net player at a spawner | effect |
| 57 | object | none | kills a game process (here: a dead body) | effect |
| 58 | streamer; u32 spawner id | pointer | the spawner object, or null | query |
| 59 | streamer; 264-byte block | none | writes the levels wanted but not in yet: u32 count at +0 (may exceed 32), up to 32 text pointers at +8 | effect (once per call) |
| 60 | streamer; 0x20-byte area request (6.2) | none | asks the streamer to load the area around a position | effect |
| 61 | streamer; level name text | none | asks the streamer to load one level | effect |
| 62 | type object or null; u32 0x9f2aeafb; u32 0xd3b86d60 | u64 | an id taken from a type object | query |

"Streamer" is the pointer `base` + 0x1afcf10.

Helper words (u32 each; "+ 1" wraps):

| Name | Address | Use here |
|---|---|---|
| SW | `s` + 0x20c0 | switches: bit 0 (1) = no HUD request; bit 5 (0x20) = failed levels still count as wanted |
| HC | `s` + 0x2098 | HUD requests made |
| RA[n] | `s` + 0x3d40 + 4n | RA[0]: only its LOWEST BYTE is used here, the spawn-gate byte (5.6); RA[2 + idx] frame trace; RA[4] spawns; RA[5] bodies removed; RA[6] last spawn result; RA[7] area requests; RA[8] wanted levels reported; RA[9] spawn attempts refused by the locator; RA[10] last delay pattern; RA[11] last clock value |
| RB[n] | `s` + 0x3d78 + 4n | RB[0] switches: bit 2 (4) = debug kill timer instead of the grid, bit 5 (0x20) = grid test mode allowed; RB[5] wanted levels reported; RB[6] failed levels ignored; RB[8] last spawn result; RB[9] spawns; RB[10] out-of-bounds kills |
| LW[n] | `s` + 0x3dc0 + 4n | LW[idx] = clock value when the current life of local player idx was first seen; LW[2 + idx] = that life's id word |
| XK | `u3h_ext()` + 0x2094 | out-of-bounds kills made by the grid (not by the debug timer) |

No call of this group changes SW or RB[0]; where they are read is free.

### 5.5 Handles

A handle is 16 bytes: pointer to a slot at +0, u32 id at +8. Resolve(handle) = the object pointer stored in the
slot when the slot pointer is not null, the id is not 0, the stored object pointer is not null and that object's u32
at +0x7c equals the id; otherwise none.

### 5.6 Fixed hooks of the helper builder

- Spawn-gate byte: the lowest byte of RA[0], checked by code that the helper builder inserted into the game's spawn
  function. This group writes it only around its own native 53 call: 1 just before, 0 right after. The other three
  bytes of RA[0] are never written by this group.
- Spawner filter entry: at address `s` - 0xfce0 the helper builder installs a guarded way into the game's spawner
  filter. Called
  with (manager, spawner object) it returns a u8, non-zero when that spawner may be used in the running game. It is
  present when the 4 bytes at that address are 48 8B 46 68 (u32 0x68468b48). It only answers (query).

### 5.7 Game functions with a code check

| Offset | Arguments | Result | Meaning | Expected first 12 bytes (hex text for `u3h_mp_code_is`) |
|---|---|---|---|---|
| 0x72fb00 | manager | pointer | level object of the running match, or null (query) | `554889e553504889fbbf7d06` |
| 0x11b7d60 | HUD of screen n; u32 0x100000 | none | marks the player of that screen as living for its HUD (effect) | `0977088b473885c0744e488d` |

A function is never called when its 12 bytes differ. The check may use `u3h_mp_code_is` (with the text in a `U3X_RO`
array) or an own byte compare; it only reads.

Calls through an object's function table: "entry X of O" = calling, with O as the only argument, the address held
in the u64 at (u64 at O + 0) + X. Used: entries 0x78 and 0x118 of a health object, entry 0x530 of a character.

## 6. Rules

Queries (section 4 and 5.4 "query", code checks, the filter entry, F, the net clock) are free in count and order,
with the arguments stated, unless a rule below says at which point a value is taken. Every effect happens exactly as
often as stated, with the arguments stated; the orders that are required are stated with each function, every other
order is free.

### 6.1 `u3x_spawn_levels_ready(base, s, spawner)`: may the spawn go ahead

Every call makes one native 59 call with a 264-byte block that is all zero before the call. C = the u32 count it
reports.

Failed name: one of the first min(C, 32) text pointers that is not null, whose text is not empty, for which native
42 (streamer, `u3h_crc_sid(text)`) returns a level in state 0xc, while SW bit 5 is clear. Let X = the number of failed
names and k = min(C, 32) - X (the surviving names).

Counters, every call, in any order: RB[6] = X; RB[5] = C; RA[8] = C.

Waiting count Wt = C - X (32-bit unsigned).

Candidate names: the surviving names in their list order, followed by the list's original pointers at positions k,
k + 1, ..., 31; only the first min(Wt, 32) of that sequence are candidates. (With C <= 32 the candidates are exactly
the surviving names. With C > 32 some original entries behind the survivors, failed ones included, are candidates.)

Id of a text: 0 for a null pointer or an empty text, otherwise F(0, text, 1). F is never called with a null or empty
text.

Needed-level ids: for each tag entry of the spawner object with tag 0x38a0841f, by the type of its value: type 0xd
gives the u32 P leads to; type 5 gives the id of the text in the cell; any other type gives 0; no value (null
pointer) gives 0.

Result (rows are disjoint; "spawner object" = native 58 (streamer, `spawner`)):

| Wt | Spawner object | Its tag table | Result |
|---|---|---|---|
| > 0 | object | table pointer, entries pointer and count all non-zero | 1 when some candidate's id equals some needed-level id (0 equals 0), else 0 |
| > 0 | object | the condition of row 1's column does not hold | 0 |
| > 0 | null | - | 0 |
| 0 | any | - | 1 |

### 6.2 `u3x_spawn_region_request(base, s, p, spawner)`: load the area of the spawn point

**Locator.** One call `u3x_spawn_locator(base, s, p, L, spawner, 0)` with L a 64-byte block, all zero before the
call (spawn point 0, whatever `p`+0x424 holds). When it returns 0 nothing else of this function happens.

**Area request** (locator returned non-zero): one native 60 call (streamer, Q); RA[7] is one higher at return than
on entry exactly when that call was made, else unchanged. Q, 0x20 bytes:

| Offset | Size | Value |
|---|---|---|
| +0x00 | 8 | pointer to 16 bytes, 16-aligned, holding L's first 16 bytes (the spawn position); it may point at L itself |
| +0x08 | 8 | native 62 (`u3x_dc_type_object(base, 0x6e51b48f)`, 0x9f2aeafb, 0xd3b86d60); asked also when the type object is null |
| +0x10 | 4 | 0x2743c4b0 |
| +0x14 | 4 | net game id (u32 at +0 of the record in play), 0 when `u3x_netgame_cur` gives null |
| +0x18 | 1 | 0 |
| +0x19 | 1 | the u8 at streamer +0x8a10 |
| +0x1a | 6 | 0 |

**Level of the map** (only after an area request). Terms: N = the name text of E; E = the lowest-numbered entry of
the map table whose map id equals G's map id (u32 at G + 4); the map table = native 13 of 0x0dec97a4; G = the net
game record in play. One native 61 call (streamer, N) is made when all of these hold, else none:
- native 42 (streamer, `u3h_crc_sid(N)`) gives null, or a level whose state is not 8;
- N's pointer is not null and the text is not empty;
- E exists (an entry matches, the map table's count is above 0, its entries pointer is not null and the map table exists);
- G exists.

Only E counts: a later entry with the same map id is never used, even when E's name is empty.

Required order: the native 60 call comes before the native 61 call (both go to the streamer, which handles load
requests in the order they arrive; the spawn area is the urgent one).

### 6.3 `u3x_default_spawner_exists(base, s)`: does the running level offer a default spawner

Default-marked spawner: its tag table exists with a non-null entries pointer and contains tag 0x5bfae217; the entry
that decides is the LOWEST-numbered entry with that tag; it marks a default when the u32 reached through its value's
P is not 0, with P not null, the value's 16-bit type equal to 1, and the value pointer itself not null. (When that
first entry does not mark a default, later entries of the same tag do not count.)

Usable spawner: a non-null pointer among the first min(count, 4096) entries of the spawner array (none when the count
is 0 or negative or the array pointer is null), for which the filter entry (5.6) answers non-zero for (manager, that
spawner).

Result (rows are disjoint; "level" = 0x72fb00(manager)):

| Filter entry present (5.6) | Spawner list pointer (level +0x190) | Level | Code check of 0x72fb00 | Result |
|---|---|---|---|---|
| yes | not null | object | passes | 1 when some usable spawner is default-marked, else 0 |
| no | not null | object | passes | 1 |
| - | null | object | passes | 0 |
| - | - | null | passes | 0 |
| - | - | not asked | fails | 1 |

This function writes nothing. The filter entry is only called when it is present, and only with a non-null spawner
of the list.

### 6.4 `u3x_respawn_tick(base, s, p, idx)`: what this frame does for player `p`

**Values of the frame.** T = the net clock, D = `p`+0x39c, R = `p`+0x3a8, TM = `p`+0x21c, ST = `p`+0x7c0, SP =
`p`+0x3b4, PI = `p`+0x424, SN = `p`+0x1e8 and DL = `u3h_respawn_delay(s, p)` are the values at the start of the
call; no query and no call made before they are used changes them. H = co-op mode on and TM = 1. "Fade(v)" = one
call `u3h_spawn_fade(base, s, p, v)`.

#### 6.4.1 Kind of frame

| Kind | Condition | What else happens |
|---|---|---|
| Embodied | not left alone (row 3), `u3h_screen_player(base, p)` not null | 6.4.2 |
| Bodiless | not left alone (row 3), `u3h_screen_player(base, p)` null | 6.4.3 |
| Left alone | the u8 `p`+0x60 non-zero, or `u3h_np_has_effect(s, p, 0xc054e78b)` non-zero | nothing besides the HUD request (6.4.4): no word, no counter, no fade, no camera |

In every bodiless or embodied frame: RA[11] = T, RA[10] = DL, and `u3h_camera_tick(base, s, p, idx)` is called once,
after every other effect of the call (required order: the camera step reads the fields this function writes and may
send fades of its own, which must arrive after this function's fade so they decide the frame).

#### 6.4.2 Embodied frame

RA[2 + idx] = 0x200 OR ST. C = the character `u3h_screen_player(base, p)` gave for the kind test.

**Life tracking.** I = the u32 at image 0x1bb9508 + 0x10 x SN. When LW[2 + idx] differs from I, the end state is
LW[idx] = T and LW[2 + idx] = I. Age = T - LW[idx] (as it stands after that) as a 32-bit signed difference.

**Kill time K** (s32 `p`+0x848):

| RB[0] bit 2 | Age | K before | Grid call | K afterwards |
|---|---|---|---|---|
| clear | any | any | `u3h_vis_oob_tick(base, s, p, C, T, t)` once; t = 1 when RB[0] bit 5 is set and Age > 6000, else 0 | what the grid call left |
| set | <= 4500 | any | none | 0 |
| set | > 4500 | > 0 | none | unchanged |
| set | > 4500 | <= 0 | none | T + 1500 (32-bit wrap) |

**Kill.** Attempted when `u3h_np_alive(s, p)`, asked after the grid call, is non-zero and 0 < K <= T
(K as the row above left it; plain signed comparisons, no wrap). Not attempted: no effect, K stays. Attempted: Hl = the pointer at
C + 0x598, then:

| Hl | Entry 0x118 of Hl gives Dm | Effects |
|---|---|---|
| object | record | XK + 1 unless RB[0] bit 2 is set; RB[10] + 1; the calls entry 0x78 of Hl, entry 0x118 of Hl, entry 0x530 of C, with u64 0x0000000011a89844 stored at Dm + 0x14 (damage cause id for leaving the play area, upper four bytes zero) between the second and the third |
| object | null | the calls entry 0x78 of Hl and entry 0x118 of Hl |
| null | - | none |

and in all three rows K = 0 afterwards. Required order of the calls: entry 0x78, entry 0x118, the store at Dm + 0x14,
entry 0x530 (the damage record is reset, handed out, filled with the cause, then the character dies of that cause);
the two counters at any time. The grid call comes before the attempt decision: a kill time the grid sets in this
frame is used in this frame.

**State send.** One call `u3x_replication(base, s, p, C2)`, C2 = `u3h_screen_player(base, p)` asked after the kill
(it may be null when the kill took the character away). Required order: after the kill, so the state sent this frame
already carries the death.

**Alive or dead.** A = `u3h_np_alive(s, p)` asked after the state send.
- A non-zero: Fade(0).
- A zero: the body is removed when Since > `u3h_f_ticks(DL, 1)` (signed 64-bit compare; Since = T - D as a 32-bit
  signed difference widened to 64 bits) and DL is a positive finite pattern (not +0, bits 23..30 not all 1, bit 31
  clear; denormals count as positive). Removal: when Resolve(`p`+0x10) gives an object, native 57 (that object) and
  RA[5] + 1; nothing when it does not resolve. No fade in this case.

Required order: the removal comes after the state send (the state of this frame is sent for a body that still
exists).

#### 6.4.3 Bodiless frame

RA[2 + idx] = 0x100 OR ST.

| Case | Condition | Outcome |
|---|---|---|
| Spawn sequence | all three: (a) R >= 1, or else H is false and not (late joining with R = 0); (b) R >= D (signed); (c) the u8 `p`+0x61 is 0 | below |
| Late cover | not H, R = 0, and `u3h_net_late_joining(base)` non-zero | Fade(`u3x_late_join_fade(base, s, p)`), that function called once |
| Held | the conditions of neither row above hold | Fade(0) |

Spawn sequence: one call `u3h_spawn_locator(base, s, p, L, SP, PI)` with L a 64-byte block, all zero before the
call. When it returns 0: RA[9] + 1, nothing else (no fade). When it returns non-zero, by ST:

| ST | Outcome |
|---|---|
| any value other than 0, 1, 2 | nothing |
| 2 | the spawn (below) |
| 1 | `p`+0x7c0 becomes 2 when the u8 `p`+0x5f9 is 0 and the game type (`u3h_netgame_type`) is 0xb, and then `u3h_spawn_levels_ready` is NOT called; in every other case one call `u3h_spawn_levels_ready(base, s, SP)`, and `p`+0x7c0 becomes 2 when it returns non-zero, else stays 1. Also Fade(1). |
| 0 | `p`+0x7c0 = 1; Fade(1); one call `u3h_spawn_region_request(base, s, p, SP)` |

The spawn. The call native 53 (`p`, SP, 1) is made once; let V = the low byte of its result. Required:
- Fade(0) is sent before native 53 runs (both act on the same screen; the game's spawn must find the black already
  lifted, not have it lifted behind it).
- While native 53 runs: the u8 `p`+0x420 = 0 and the spawn-gate byte = 1 (the spawn function must see no outstanding
  request, and the builder's inserted code in it must see the gate open).
- After the call (end state; native 53 itself rewrites some of these fields):

| Field | End value |
|---|---|
| spawn-gate byte | 0 (the other bytes of RA[0] unchanged) |
| `p`+0x39c s32 | D |
| `p`+0x3a0 s32 | the net clock as it reads after native 53 returned |
| `p`+0x3a8 s32 | R |
| `p`+0x420 u8 | 0 |
| `p`+0x7c0 s32 | 0 |
| RA[4], RB[9] | + 1 each |
| RA[6], RB[8] | V |

In steps 0 and 1 the order among the fade, the area request or levels question, and the store to `p`+0x7c0 is free.

#### 6.4.4 HUD request (every call, left-alone frames included)

When all of these hold at the start of the call: 0 <= SN <= 1; the code check of 0x11b7d60 passes;
`u3h_np_alive(s, p)` non-zero; SW bit 0 clear. Then 0x11b7d60(`base` + 0x1805fa0 + 0x270 x SN, 0x100000) and HC + 1. Otherwise
neither. The alive answer used is the one before any spawn, kill or removal of this call (a player spawned in this
frame gets his HUD request in the next frame).

## 7. Exactness and tolerance

No float arithmetic: DL is stored and handed on as a bit pattern, the fade values are integers, the kill time and all
times are 32-bit integer ticks with 32-bit wrap where stated. Every value in this spec is exact.

## 8. Edge cases

| Input | Outcome |
|---|---|
| `u3x_spawn_levels_ready`: C = 0 | 1; RA[8] = RB[5] = RB[6] = 0 |
| C = 2, both failed, SW bit 5 clear | 1 (Wt = 0), RB[6] = 2, whatever the spawner |
| C = 2, both failed, SW bit 5 set, spawner unknown | 0, RB[6] = 0 |
| a wanted name that is empty, and a needed-level entry with a null value | they match (both ids 0): 1 |
| needed-level entry of type 1 | id 0; matches only an empty or null candidate |
| C >= 2^31 | treated as unsigned: RA[8] = RB[5] = C, Wt = C - X, min(Wt, 32) candidates |
| `u3x_spawn_region_request`: locator refused | no native 60/61, RA[7] unchanged |
| no net game being played | Q +0x14 = 0, no native 61 |
| first map entry with the map id has an empty name, a later one has a name | no native 61 |
| level of the map in state 0xc (failed) | native 61 is called |
| `u3x_default_spawner_exists`: spawner array null but filter entry missing | 1 |
| spawner array null, filter entry present | 0 |
| count 5000, the only default spawner at array index 4095 / 4096 | 1 / 0 |
| `u3x_respawn_tick`: SN = 2 or -1 | no HUD request (the life id read at 0x1bb9508 + 0x10 x SN is not judged for such screens) |
| native 53 returns 0x12345600 | V = 0: RA[6] = RB[8] = 0, RA[4] and RB[9] still + 1 |
| ST = 7 (or any value above 2 or negative), locator gives non-zero | no fade, no field change; RA[2 + idx] = 0x100 OR 7 |
| kill due, not alive after the grid call | no attempt; K keeps its value |
| kill due, health pointer null | no table call, no counter; K = 0 |
| DL = 0, -1.0 (0xbf800000), +inf (0x7f800000), NaN (0x7fc00000) | the body is never removed |
| DL = 0x00000001 (denormal), Since = -1 | removed (-1 > -150) |

## 9. Examples

Recording stand-ins take the place of the game's functions. Only effects are listed;
queries are left out (their count and order are free).

### 9.1 `u3x_spawn_levels_ready` (F gives distinct ids; level states: f = 0xc, other = not failed)

| Wanted list (C) | SW bit 5 | Spawner, needed levels | Result | RA[8] / RB[5] / RB[6] |
|---|---|---|---|---|
| empty (0) | 0 | none | 1 | 0 / 0 / 0 |
| x, y (2), not failed | 0 | none | 0 | 2 / 2 / 0 |
| x(f), y(f) (2) | 0 | none | 1 | 2 / 2 / 2 |
| x(f), y(f) (2) | 1 | none | 0 | 2 / 2 / 0 |
| x, lvl_a (2) | 0 | entries: 0x10 (type 1), 0x38a0841f type 0xd = id(lvl_b), 0x38a0841f type 5 = "lvl_a", 0x40000000 | 1 | 2 / 2 / 0 |
| lvl_b (1) | 0 | same | 1 | 1 / 1 / 0 |
| lvl_c (1) | 0 | same | 0 | 1 / 1 / 0 |
| "" (1) | 0 | 0x38a0841f with null value | 1 | 1 / 1 / 0 |
| null (1) | 0 | 0x38a0841f type 5 with "" | 1 | 1 / 1 / 0 |
| lvl_b (1) | 0 | 0x38a0841f type 1 only | 0 | 1 / 1 / 0 |
| lvl_a (1) | 0 | tag table count 0 | 0 | 1 / 1 / 0 |
| lvl_a(f), zz (2) | 0 | 0x38a0841f type 5 "lvl_a" | 0 | 2 / 2 / 1 |
| a(f), b, c(f) (3) | 0 | 0x38a0841f type 5 "lvl_a" | 0 | 3 / 3 / 2 |
| 34 reported; slots n0..n31, slot 0 = lvl_a(f) | 0 | 0x38a0841f type 5 "lvl_a" | 0 (candidates n1..n31, then original slot 31 = n31) | 34 / 34 / 1 |
| 34 reported; slots n0..n31, slot 31 = lvl_a(f) | 0 | same | 1 (candidates n0..n30, then original slot 31 = lvl_a) | 34 / 34 / 1 |
| 33 reported; slots 5 = n5(f) and 31 = lvl_a(f) | 0 | same | 0 (candidates: 30 survivors, then original slot 30 = n30) | 33 / 33 / 2 |

### 9.2 `u3x_spawn_region_request` (locator fills L's first 16 bytes with a0 a1 ... af; streamer byte 0x5a; native 62 gives 0x1122334455667788)

| Case | Effects | Q bytes +0x08..+0x1f |
|---|---|---|
| locator refused | locator call only | - |
| no net game being played | native 60; RA[7] = 1 | 88 77 66 55 44 33 22 11, b0 c4 43 27 00 00 00 00, 00 5a 00 00 00 00 00 00 |
| net game id 0x1234, map 7; first map-7 entry "mp_level_a", level unknown | native 60, then native 61 ("mp_level_a"); RA[7] = 1 | 88 77 66 55 44 33 22 11, b0 c4 43 27 34 12 00 00, 00 5a 00 00 00 00 00 00 |
| same, level loaded (state 8) | native 60 only | same as above |
| same, level failed (state 0xc) | native 60, native 61 | same as above |
| same, first map-7 entry has "" (second has "mp_level_b") | native 60 only | same as above |
| net game map 9, not in the table | native 60 only | same as above |

The 16 bytes behind Q's pointer: a0 a1 a2 ... af in all area requests.

### 9.3 `u3x_default_spawner_exists` (one spawner in the list unless stated; filter present and answering 1)

| Case | Result |
|---|---|
| tags 0x10, 0x5bfae217 (type 1 -> 1), 0x70000000 | 1 |
| two entries 0x5bfae217: first type 1 -> 0, second type 1 -> 1 | 0 |
| 0x5bfae217 type 2 -> 1 | 0 |
| 0x5bfae217 type 1, pointer null | 0 |
| only tag 0x5bfae218 / tag count 0 / no tag table | 0 |
| default spawner, filter answers 0 | 0 |
| code check fails | 1 (no game call) |
| level null / list null | 0 |
| filter entry bytes wrong | 1 |
| list count 0 / -3 / only entry null | 0 |
| three spawners: type-2 tag, no tag table, default | 1 |

### 9.4 `u3x_respawn_tick` (T = 100000, D = 90000, R = 95000, TM = 0, SN = 1, SP = 0x51, PI = 3, ST = 0, idx = 1, DL = 5.0 unless stated)

| Case | Effects as recorded (only the orders 6.4 requires are binding; camera always last) | End state |
|---|---|---|
| effect 0xc054e78b present, alive | HUD(base+0x1806210, 0x100000) | HC + 1; nothing else, RA[10], RA[11] untouched |
| +0x60 set, not alive | none | nothing written |
| bodiless, late joining, R = 0, not co-op; `u3x_late_join_fade` gives 1 | Fade(1); camera | RA[3] = 0x100, RA[10] = 0x40a00000, RA[11] = 100000 |
| bodiless, late joining, R = 0, co-op, TM = 1 | Fade(0); camera | |
| bodiless, R = 80000 < D | Fade(0); camera | |
| bodiless, +0x61 set | Fade(0); camera | |
| bodiless, R = 0, D = 0, co-op TM = 1, not late | Fade(0); camera | |
| bodiless, R = 0, D = 0, not co-op, not late | locator(0x51, 3); area request(0x51); Fade(1); camera | `p`+0x7c0 = 1 |
| bodiless, locator refuses | locator; camera | RA[9] = 1 |
| ST = 1, type 0xb, +0x5f9 = 0 | locator; Fade(1); camera (no levels question) | `p`+0x7c0 = 2, RA[3] = 0x101 |
| ST = 1, type 0xb, +0x5f9 = 1, levels answer 0 | locator; Fade(1); levels(0x51); camera | `p`+0x7c0 = 1 |
| ST = 1, type 3, levels answer 1 | locator; Fade(1); levels(0x51); camera | `p`+0x7c0 = 2 |
| ST = 2, `p`+0x420 = 1; native 53 sets +0x39c = 0x7777, +0x3a8 = 0x8888, +0x420 = 9, advances the clock by 3, returns 0x101 | locator; Fade(0); native 53 (`p`, 0x51, 1) seen with gate byte 1, RA[0] = 0xabcd1201, +0x420 = 0; camera | +0x39c = 90000, +0x3a0 = 100003, +0x3a8 = 95000, +0x420 = 0, +0x7c0 = 0, RA[0] = 0xabcd1200, RA[3] = 0x102, RA[4] = 1, RA[6] = 1, RB[8] = 1, RB[9] = 1 |
| embodied, alive, life id 0x4242 new (LW[3] was 0) | HUD; grid(T, test 0); replication(character); Fade(0); camera | LW[1] = 100000, LW[3] = 0x4242, RA[3] = 0x200, HC + 1 |
| same life, Age 6001, RB[0] = 0x20 | HUD; grid(test 1); replication; Fade(0); camera | |
| same life, Age 6000, RB[0] = 0x20 | HUD; grid(test 0); replication; Fade(0); camera | |
| RB[0] = 4, Age 4501, K = 0 | HUD; replication; Fade(0); camera (no grid call) | K = 101500 |
| RB[0] = 4, Age 4500, K = 555 | HUD; replication; Fade(0); camera | K = 0 |
| RB[0] = 4, K = 100000 | HUD; entry 0x78; entry 0x118; entry 0x530 (Dm+0x14 holds 0x11a89844 when it runs); replication; Fade(0); camera | K = 0, RB[10] = 1, XK = 0 |
| grid sets K = 99990 | HUD; grid; 0x78; 0x118; 0x530; replication; Fade(0); camera | K = 0, RB[10] = 1, XK = 1 |
| grid sets K = 100001 | HUD; grid; replication; Fade(0); camera | K = 100001 |
| K due, entry 0x118 gives null | HUD; grid; 0x78; 0x118; replication; Fade(0); camera | K = 0, RB[10] = 0 |
| K due, health pointer null | HUD; grid; replication; Fade(0); camera | K = 0 |
| K due, not alive (dead, Since = 10000, DL = 5.0, body handle not set) | grid; replication; camera | K unchanged (99000), RA[5] = 0 |
| kill, the screen character is gone after entry 0x530 | ...; 0x530; replication(null); Fade(0); camera | |
| kill, `u3h_np_alive` answers 0 after entry 0x530; DL = 1.0, Since = 10000, body handle valid | ...; 0x530; replication; native 57(body); camera | RA[5] = 1 (no Fade(0)) |
| alive until the replication call, dead after it (DL = 1.0, Since = 10000) | HUD; grid; replication; native 57; camera | RA[5] = 1 |
| dead until the replication call, alive after it | grid; replication; Fade(0); camera | |
| idx = 0, new life id 0x5151 | HUD; grid; replication; Fade(0); camera(idx 0) | RA[2] = 0x200, LW[0] = 100000, LW[2] = 0x5151 |

Body removal (embodied, not alive, R = 0 unless stated, body handle valid):

| D | R | DL | Since | Removed |
|---|---|---|---|---|
| 98650 | 0 | 5.0 | 1350 | no |
| 98649 | 0 | 5.0 | 1351 | yes |
| 98649 | 200000 | 5.0 | 1351 | yes |
| 98799 | 200000 | 5.0 | 1201 | no |
| -900000 | 0 | 0 / -1.0 / +inf / NaN | 1000000 | no |
| 99999 | 0 | 0x00000001 | 1 | yes |
| 100001 | 0 | 0x00000001 | -1 | yes |
| 0 | 95000 | 1.0 | 100000, handle id stale | no native 57, RA[5] unchanged |

## 10. Kept functions

These functions of the group stayed as they were (`../reimpl2/G40/part_a.cpp`, `part_b.cpp`). Section 4 says what they
answer; the details:

- **`u3x_f_ticks(f, half)`** (`u3h_f_ticks`): seconds as a float pattern to net ticks (300 a second) minus `half` half
  seconds, cut toward zero, in whole-number arithmetic. Both zeros give minus the half seconds; 2^38 seconds and more,
  infinities and NaN count as 2^30 ticks. (5.0, 0) gives 1500, (0.5, 2) gives -150, (-1.0, 0) gives -300, (0.01, 0)
  gives 2, (0.01, 1) gives -147.
- **`u3x_dc_type_object(base, key)`**: the game keeps its type objects in a hash table (image 0x1b3ee70; +0x00 the
  buckets, +0x3c how many; a node has its successor at +0, the key at +0x10, the object at +0x18). The bucket is the
  FNV-1a hash of the four key bytes, low byte first, modulo the count; the entry after the last bucket is the end mark.
  Null for an unknown key, an empty table or a pointer that cannot be one.
- **`u3x_spawn_locator(base, s, p, loc, spawner, index)`**: 1 when the game (native 54) wrote the locator of the spawn
  point. Unless u8 `p`+0x3b8 is set, the spawner (native 58) or a default one (6.3) must exist first; when neither
  does, the answer is 0, the game is not asked and RB[7] counts it.
- **`u3x_spawn_fade(base, s, p, on)`** (`u3h_spawn_fade`): sends the game's event 0xa1a13050 to the net game process
  (the object of the handle at image 0x1b3ee38) with two values: how dark the screen is (1.0 when `on` is set or the
  s32 at manager + 0x320 is above 0, else 0.0) and the screen, s32 `p`+0x1e8. RB[3] counts the calls, RB[4] shows the
  last one. Nothing is sent when RB[0] has bit 1 (2) or the game function 0x1197380 is not the known one.
- **`u3x_netgame_cur(base, s)`**: the entry of the net game table (script symbol 0x3b9a067d: s32 count at +0, entries of
  0xd0 bytes behind the pointer at +8) with the number in s16 manager + 0x661c; null when there is none.
- **`u3x_late_join_fade(base, s, p)`**: 1 (black), except in Elimination (type 10): a player who already spawned in this
  round (u8 `p`+0x5fa) sees the match again 5 s (1500 ticks) after the round's start. Of the helper's words at
  `u3h_ext()` + 0x4450, word 17 counts the uses of that exception and bit 1 (2) of word 0 switches it off.
- **`u3x_net_late_joining(base)`** (`u3h_net_late_joining`): 1 while this machine is a guest in a match room and the late
  join's step (s32 at image 0x1b69530) is above 3, else 0.
- **`u3x_net_coop_mode(base, s)`** (`u3h_net_coop_mode`): 1 when a match runs (u8 at image 0x17d5c61) and its type is a
  co-op one, else 0.
