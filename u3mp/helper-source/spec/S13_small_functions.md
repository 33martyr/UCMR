# S13. Small functions: custom game side, voice hearing, gone records

Behaviour description of three independent small parts of `u3x_fixes.cpp` (the code: `../reimpl2/S13/part.cpp`, written from
this text only). Each section stands alone. Rules are stated as outcomes; the code may have any shape (other branches,
other helpers, other order) as long as every rule and example holds.

Shared tools of the file (declared near the top of `u3x_fixes.cpp`):

| Tool | Meaning |
|---|---|
| `template <typename T> T rd(const void *p, uintptr_t off)` | read a field of type T at `p + off` |
| `template <typename T> T &at(uintptr_t address)` | game data at an absolute address (`base + image offset`) |
| `template <typename R, typename... A> R game_call(uintptr_t address, A... args)` | call a game function at `base + image offset` |
| `bool ptr_ok(const void *p)` | pointer sanity: at least 0x10000, below 2^47, 8-byte aligned |
| `uint32_t f_add / f_sub / f_mul(uint32_t a, uint32_t b)` | single-precision add / subtract / multiply on 32-bit float bit patterns, each result rounded to float |
| `bool f_less(uint32_t a, uint32_t b)` | `a < b` as floats; false when either is NaN |
| `struct Line` (`s(text)`, `d(number)`, `x(value, digits)`, `z()`) | a log line of at most 190 characters |

Build rules of the file still apply: no `float` / `double` values in C++ code (the helper is built without SSE; float
maths only through the `f_*` helpers on bit patterns), no string literals outside `U3X_RO` / `FAM_RO` arrays, no
library calls.

---

## 1. `u3x_custom_side`: custom game set-up, side pick

### 1.1 Purpose
In the custom game set-up (the "customisation manager"), the player's side (0 or 1) decides which character the menu
scene previews. This function stores a new side and, when the set-up's own preview character is alive, asks the game
to refresh the preview and marks the set-up as changed.

### 1.2 Interface (keep exactly)
- File-scope alias: `using CustomRefresh = void (*)(int32_t *custom);`
- `extern "C" U3X_FN void u3x_custom_side(int32_t *custom, int side, int inplace, const void *shown, uint32_t shown_id, CustomRefresh refresh);`
- External linkage, C name `u3x_custom_side`, hidden visibility (the C part declares it as
  `void u3x_custom_side(int32_t *custom, int side, int inplace, const void *shown, uint32_t shown_id, void (*refresh)(int32_t*));`).
- Caller (unchanged, other group): `u3x_e03_side`, with `custom` = the customisation manager (image `base + 0x17f9938`),
  `shown` / `shown_id` = the menu scene's currently shown preview handle (scene `base + 0x17bba90`, slot pointer at
  +0x1460, id at +0x1468), `inplace` = helper switch bit (ext_eb()[1] bit 28), `refresh` = the game's preview refresh
  (image `base + 0x995d50`). The caller only calls it with a side different from the stored one, but the function must
  not rely on that.

### 1.3 Fields

| Record | Offset | Size / type | Meaning |
|---|---|---|---|
| customisation manager `custom` | +0x000 | int32 | stored side (0 or 1) |
| customisation manager | +0xf60 | pointer (8) | preview handle: slot pointer (points at a pointer to the preview object) |
| customisation manager | +0xf68 | u32 | preview handle: object id (0 = no preview) |
| customisation manager | +0x104c | u8 | "changed" flag |
| preview object (`*slot`) | +0x7c | u32 | the object's id |

A 16-byte handle = slot pointer at +0, id at +8. The set-up's preview is **alive** when: the id is non-zero, the slot
pointer passes `ptr_ok`, the pointer stored in the slot passes `ptr_ok`, and the object's +0x7c equals the id.
A pointer that fails `ptr_ok` is never dereferenced (no crash on garbage).

### 1.4 Rules (outcomes)
- R1 `side` other than 0 or 1: nothing changes (side not stored, no refresh, flag untouched).
- R2 `side` 0 or 1: `custom[0]` (+0) becomes `side`, always, whether or not a refresh follows.
- R3 The refresh is **skipped** when the preview is not alive (1.3), or when `inplace` is 0 and the set-up's preview
  handle is the one the scene shows (`shown` equals the slot pointer at +0xf60 **and** `shown_id` equals the id at
  +0xf68; plain value comparison, `shown` is never dereferenced).
- R4 Otherwise `refresh(custom)` is called exactly once and +0x104c is 1 when the function returns.
- R5 Needed effect order: the new side is already stored when `refresh` runs (the refresh reads it); the changed flag is
  set after `refresh` returns (so it is 1 on return even if the refresh clears it).
- When the refresh is skipped, +0x104c keeps its old value.

### 1.5 Examples
Let A = a sane slot pointer whose slot holds a sane object pointer O with O+0x7c = 0x55. Preview handle = (slot,
id) at +0xf60 / +0xf68.

| side | preview handle | O+0x7c | inplace | shown, shown_id | custom[0] after | refresh calls | +0x104c after |
|---|---|---|---|---|---|---|---|
| 2 | (A, 0x55) | 0x55 | 1 | any | unchanged | 0 | unchanged |
| -1 | (A, 0x55) | 0x55 | 0 | null, 0 | unchanged | 0 | unchanged |
| 1 | (A, 0x55) | 0x55 | 1 | A, 0x55 | 1 | 1 | 1 |
| 1 | (A, 0x55) | 0x55 | 0 | A, 0x55 | 1 | 0 | unchanged |
| 0 | (A, 0x55) | 0x55 | 0 | A, 0x56 | 0 | 1 | 1 |
| 0 | (A, 0x55) | 0x55 | 0 | other pointer, 0x55 | 0 | 1 | 1 |
| 1 | (A, 0) | 0x55 | 1 | any | 1 | 0 | unchanged |
| 1 | (null, 0x55) | - | 1 | any | 1 | 0 | unchanged |
| 0 | (A, 0x55) | 0x54 (object reused) | 1 | any | 0 | 0 | unchanged |
| 1 | (0x1234, 0x55) (fails ptr_ok) | - | 1 | any | 1 | 0, no read through 0x1234 | unchanged |
| 1 | (A, 0x55), slot holds 0x8 (fails ptr_ok) | - | 1 | any | 1 | 0 | unchanged |

---

## 2. `hearing` and `within_12m`: who hears whom in voice chat

### 2.1 Purpose
Every frame, for each connection entry that has a player, the voice block asks whether this PC hears (plays, and sends
its own voice to) the player of that connection. Outside a running match everyone is heard; in a match the PS3 1.19
hearing rules apply: team mates always, enemies only close by, and in Elimination the players who are out form their
own group. The answer also carries a reason code that the caller only uses to pick its log text.

### 2.2 Interface (keep exactly)
Both functions live in `namespace vc { namespace { ... } }` (file-private, inside the "v7.253 voice" block, which a voice
test compiles on its own), with the attributes `U3X_FN [[clang::minsize]]`:
- `bool within_12m(const uint8_t *a, const uint8_t *b);`
- `uint32_t hearing(uintptr_t base, int32_t type, const uint8_t *entry, uint8_t *rule);`

Only `hearing` uses `within_12m`.

Caller (unchanged): `u3x_vc_frame`, once per frame per connection entry with a non-zero player name hash; `type` is
`u3x_netgame_type(base, s)` while a match runs, else 0. It compares the result with its "heard" bit (non-zero = heard)
and logs `voice volume <name> <0|1><reason text>` on a change, the reason text chosen by `*rule`.

Existing callables (same block or other groups; declarations exact):

| Declaration | Meaning |
|---|---|
| `bool in_match(uintptr_t base)` (vc, file-private) | a match is running: net active byte (image +0x17d5c61) non-zero and match state (image +0x17d1868, u32) == 2 |
| `uint8_t *player_of(uintptr_t base, int32_t id)` (vc, file-private) | the main player (user 0) of the machine on connection `id`: the first of the 10 net player records that is in use, not gone, has that connection and user 0; null when none (a split-screen guest row never decides) |
| `bool is_out(const uint8_t *r)` (vc, file-private) | the record is out of the current Elimination round: its death time is later than its spawn time (signed compare) |
| `extern "C" int u3x_handle_obj_valid(uint8_t *h);` | non-zero when the 16-byte handle at `h` names a live object (slot non-null, id non-zero, object non-null, object +0x7c == id) |
| `bool ptr_ok(const void *p)` | see top |

Reason codes (the voice block has this enum; the caller indexes its texts by it):
`enum Rule : uint8_t { RULE_LOBBY, RULE_NOBODY, RULE_TEAM, RULE_NEAR, RULE_FAR, RULE_OUT };` = 0..5, texts
" (lobby)", " (no player)", " (team)", " (enemy near)", " (enemy)", " (out)".

Constants (existing, vc): `NGM = 0x17cb060`, `LOCAL0 = 0x370`, `R_HANDLE = 0x10`, `R_TEAM = 0x21c`,
`ELIMINATION = 10`, `NEAR2 = 0x43100000` (float 144.0 = 12 m squared).

### 2.3 Fields

| Where | Offset | Size / type | Meaning |
|---|---|---|---|
| game image | `base + 0x17cb060 + 0x370` | pointer (8) | this PC's local player record ("me") |
| connection entry `entry` | +0 | int32 | the connection id |
| net player record | +0x0, +0x4, +0x8 | float x3 (bit patterns) | position x, y, z in metres |
| net player record | +0x10 | 16-byte handle | the player's character |
| net player record | +0x21c | int32 | team; -1 = no team |
| net player record | +0x39c / +0x3a0 | int32 | death time / spawn time (used through `is_out`) |

### 2.4 `within_12m` rule
True exactly when the straight 3-D distance between the positions of records `a` and `b` (floats at +0, +4, +8) is
strictly less than 12 m, i.e. the squared distance is below 144.0. Single-precision evaluation (through the `f_*`
helpers). A NaN anywhere in the result gives false; an infinite distance gives false.
Tolerance: only cases whose exact squared distance lies within a few float ulps of 144.0 (relative ~1e-6) may come
out either way; every case whose squared distance is exactly representable and away from that band must match the
table. Exactly 12 m is **not** within.

| a (x, y, z) | b (x, y, z) | result |
|---|---|---|
| (0, 0, 0) | (0, 0, 0) | true |
| (0, 0, 0) | (6, 6, 6) (108) | true |
| (0, 0, 0) | (8, 8, 4) (144) | false |
| (0, 0, 0) | (12, 0, 0) (144) | false |
| (1, 2, 3) | (4, 6, 15) (9+16+144 = 169) | false |
| (0, 0, 0) | (0, 0, 11.9) | true |
| (0, 0, 0) | (-5, 0, 0) | true |
| (0, 0, 0) | (NaN, 0, 0) | false |
| (0, 0, 0) | (+inf, 0, 0) | false |

### 2.5 `hearing` rules (outcomes)
Return value: 1 = heard (played and sent to), 0 = not heard. `*rule` is written on every call.
Terms: **me** = the record pointed to at image NGM+0x370; **them** = `player_of(base, entry's connection id)`;
**same team** = them's team is -1, or them's team equals me's team (only *their* -1 counts: me at -1 and them at 0 is
not same team); **close** = `within_12m(me, them)`; **character** = `u3x_handle_obj_valid(them + 0x10)`;
**Elimination** = `type == 10`.

| Situation (first matching row wins) | return | `*rule` |
|---|---|---|
| no match running (`in_match` false) | 1 | RULE_LOBBY |
| match, me fails `ptr_ok` or them is null | 1 | RULE_NOBODY |
| Elimination and me or them is out | 1 if both are out, else 0 | RULE_OUT |
| same team | 1 | RULE_TEAM |
| enemy, close, Elimination | 1 | RULE_NEAR |
| enemy, close, not Elimination, character valid | 1 | RULE_NEAR |
| enemy, close, not Elimination, no valid character | 0 | RULE_NEAR |
| enemy, not close | 0 | RULE_FAR |

Notes as rules:
- In Elimination "out" beats team: one out and one in on the same team gives 0.
- In Elimination an enemy still in the round needs no character to be heard when close.
- `type` matters only when a match runs; any type other than 10 uses the normal rules.
- Nothing else is written or called (no log, no state change); `entry` is only read at +0.

### 2.6 Examples (match running unless stated; me team 0 at (0,0,0), not out; them found on the connection)

| type | them team | them position | character | out (me / them) | return | rule |
|---|---|---|---|---|---|---|
| any, no match | - | - | - | - | 1 | RULE_LOBBY |
| 1 | no record for the connection | - | - | - | 1 | RULE_NOBODY |
| 1 (me pointer null) | 1 | (5,0,0) | yes | - | 1 | RULE_NOBODY |
| 1 | 0 | (50,0,0) | no | - | 1 | RULE_TEAM |
| 1 | -1 | (30,0,0) | no | - | 1 | RULE_TEAM |
| 1 | 1 | (5,0,0) | yes | - | 1 | RULE_NEAR |
| 1 | 1 | (11.9,0,0) | no | - | 0 | RULE_NEAR |
| 1 | 1 | (20,0,0) | yes | - | 0 | RULE_FAR |
| 1 | 1 | (12,0,0) | yes | - | 0 | RULE_FAR |
| 10 | 1 | (5,0,0) | no | no / no | 1 | RULE_NEAR |
| 10 | 1 | (20,0,0) | yes | no / no | 0 | RULE_FAR |
| 10 | 0 | (5,0,0) | yes | yes / no | 0 | RULE_OUT |
| 10 | 1 | (50,0,0) | no | yes / yes | 1 | RULE_OUT |
| 10 | 0 | (1,0,0) | yes | no / yes | 0 | RULE_OUT |
| 3 (not Elimination) | 1 | (5,0,0) | yes | yes / yes (ignored) | 1 | RULE_NEAR |
| 1, me team -1 | 0 | (40,0,0) | yes | - | 0 | RULE_FAR |

---

## 3. `u3x_fam_gone` and `gone_step`: releasing and resetting a gone player's record

### 3.1 Purpose
When a remote player's link is lost, the helper marks his net player record "gone". In a running match (not the
post-match part), the helper then removes that player's character from the world, and while the game is still in the
menus / lobby it also frees the record slot so the lobby no longer shows a ghost player. The host player's record is
never freed here (the host-leaves flow owns it). `gone_step` is the pure decision; `u3x_fam_gone` applies it to one
record and logs each episode once.

### 3.2 Interface (keep exactly)
- In the "v7.254 fam pure" block (between the markers `// ===== v7.254 fam pure begin =====` and
  `// ===== v7.254 fam pure end =====`, which a test compiles on its own, so no game access there),
  `namespace fam`:
  - `constexpr uint32_t GONE_RELEASE = 1, GONE_RESET = 2, ST_MENUS_END = 0x19;`
  - `constexpr int32_t MODE_MATCH = 2;`
  - `FAM_FN uint32_t gone_step(int32_t match_mode, bool post_match, bool gone, bool host_player, uint32_t net_state);`
    external linkage (C++ name `fam::gone_step`, hidden), section `.text.d`.
- `extern "C" FAM_FN void u3x_fam_gone(uintptr_t base, uint8_t *np, uint32_t i, const uint8_t *main_player);`
  (C name, hidden; declared earlier in the file inside `extern "C"`), section `.text.d`.
- Caller (unchanged): `u3x_players_check`, every frame, for every non-local net player record (index `i` = 0..9, `np`
  = that record, `main_player` = the manager's host player record pointer at net manager +0x380, may be null), before
  its own link check.

### 3.3 `gone_step` rule
Result bits: `GONE_RELEASE` (release the character), `GONE_RESET` (reset the record by index).
- 0 unless `match_mode == 2` and `post_match` is false and `gone` is true.
- Otherwise `GONE_RELEASE`, plus `GONE_RESET` when `host_player` is false and `net_state < 0x19` (unsigned compare).

| match_mode | post_match | gone | host_player | net_state | result |
|---|---|---|---|---|---|
| 4 | false | true | false | 0x12 | 0 |
| 0 | false | true | false | 0x12 | 0 |
| 2 | true | true | false | 0x12 | 0 |
| 2 | false | false | false | 0x12 | 0 |
| 2 | false | true | true | 0x12 | 1 |
| 2 | false | true | false | 0x12 | 3 |
| 2 | false | true | false | 0x18 | 3 |
| 2 | false | true | false | 0x19 | 1 |
| 2 | false | true | false | 0x1d | 1 |
| 2 | false | true | false | 0 | 3 |
| 2 | false | true | false | 0xffffffff | 1 |
| -2 | false | true | false | 0x12 | 0 |

### 3.4 Fields and game functions used by `u3x_fam_gone`

| Where | Offset | Size / type | Meaning |
|---|---|---|---|
| game image | `base + 0x17d1868` | int32 | net game manager match mode (`fam::MATCH_MODE`) |
| game image | `base + 0x17d1d10` | u8 | post-match byte, non-zero = post-match (`fam::POST_MATCH`) |
| game image | `base + 0x1b68810` | u32 | net state (`fam::NET_STATE`); below 0x19 = menus / lobby |
| game image | `base + 0x17cb060` | record | net game manager (`fam::NGM`) |
| net player record `np` | +0x10 | 16-byte handle | the character process handle (`fam::R_CHAR`) |
| net player record | +0xe1 | u8 | in use (`fam::R_IN_USE`) |
| net player record | +0x5b8 | 16 bytes | key (name), NUL-terminated or full 16 (`fam::R_KEY`) |
| net player record | +0x5e4 | u8 | gone (`fam::R_GONE`) |

Game functions (role, image offset, call shape):
- Kill process, `base + 0x11a6250` (`fam::FN_KILL_PROCESS`): `void (uint8_t *process)`; takes the process object, not
  the handle.
- Reset record by index, `base + 0x72ebd0` (`fam::FN_RECORD_RESET`): `void (void *ngm, uint32_t index)` with `ngm =
  base + 0x17cb060`; re-initialises record `index` (releasing its handles, clearing in-use and gone, storing the index).

Existing callables (exact declarations):
- `extern "C" uint8_t *u3x_handle_obj(uint8_t *h);` the object a 16-byte handle names, or null when the handle is not
  valid.
- `extern "C" uint32_t u3x_net_player_id(const uint8_t *np);` a record's player id.
- `fam::say(const char *text, int32_t v)` writes one boot.log line (`u3h_so_note(text, nullptr, v, nullptr)`: the text
  followed by the number `v`).
- `fam::key16(Line &l, const uint8_t *key)` appends a record key (up to 16 characters, stops at NUL) to a line.
- Texts (existing `FAM_RO` in `namespace fam`): `t_gone` = "monitor: gone record ", `t_gone_rel` = ": game object
  released (F1-R2, PS4 kill 0x11a6250), character handle was valid ", `t_gone_res` = ": record reset by index (F1-R3,
  PS4 0x72ebd0), slot ".
- State: `fam::st` (type `fam::State`, shared with other fam functions; keep its layout) fields `gone_said` and
  `reset_said`, u32 bit sets, bit `1 << (i & 31)` per record index.

### 3.5 `u3x_fam_gone` rules (outcomes)
Inputs to the decision:
- **gone** = record in use (+0xe1 non-zero) **and** gone byte (+0x5e4) non-zero. A free slot's stale gone byte is not a
  gone player.
- **host player** = `main_player` non-null and `u3x_net_player_id(main_player) == u3x_net_player_id(np)`. Null
  `main_player` = not host.
- match mode, post-match byte, net state from the image as in 3.4.
The step = `gone_step(...)` of these.

Effects for record `i` this frame:
- Release due: if the character handle at `np + 0x10` names a live object, the kill function is called once with that
  object; if not, nothing is called. This repeats every frame the release is due (in practice only the first frame
  acts, since the kill ends the object).
- Release log, once per episode: on the first frame of a continuous run of "release due" frames for index `i`, one
  line `monitor: gone record <key>: game object released (F1-R2, PS4 kill 0x11a6250), character handle was valid <v>`
  with v = 1 when a kill call was made this frame, else 0. A frame where release is not due ends the episode (the next
  due frame logs again).
- Reset due: the reset-by-index function is called with (NGM, `i`), every frame it is due (in practice once, since the
  reset clears in-use and gone).
- Reset log, once per episode, same episode rule with its own bit: `monitor: gone record <key>: record reset by index
  (F1-R3, PS4 0x72ebd0), slot <i>`.
- Nothing is due (step 0): no game call, no log; both episode bits of `i` are cleared.

Needed effect orders, with reason:
- The kill happens before the reset in the same frame: the reset releases the record's handles, after which the
  character could no longer be found and would stay in the world.
- Both log lines carry the record's key as it was before the reset (the reset clears the key).

### 3.6 Examples (record index 3, NGM in match mode 2, post-match byte 0 unless stated)

| Frame | in use / gone | host | net state | handle live | earlier bits (gone_said / reset_said bit 3) | kill call | reset call | log lines | bits after |
|---|---|---|---|---|---|---|---|---|---|
| A | 1 / 0 | no | 0x12 | yes | 1 / 1 | no | no | none | 0 / 0 |
| B | 1 / 1 | no | 0x12 | yes | 0 / 0 | yes (object) | yes (NGM, 3) | "...released ... was valid 1", "...reset by index ..., slot 3" | 1 / 1 |
| C (after B, reset cleared in use) | 0 / 0 | no | 0x12 | no | 1 / 1 | no | no | none | 0 / 0 |
| D | 1 / 1 | yes | 0x12 | yes | 0 / 0 | yes | no | "...released ... was valid 1" | 1 / 0 |
| E (frame after D) | 1 / 1 | yes | 0x12 | no (killed) | 1 / 0 | no | no | none | 1 / 0 |
| F | 1 / 1 | no | 0x1d (in game) | yes | 0 / 0 | yes | no | "...released ... was valid 1" | 1 / 0 |
| G | 1 / 1 | no | 0x1d | no | 0 / 0 | no | no | "...released ... was valid 0" | 1 / 0 |
| H | 0 / 1 (free slot, stale byte) | no | 0x12 | no | 0 / 0 | no | no | none | 0 / 0 |
| I | 1 / 1, post-match byte 1 | no | 0x12 | yes | 1 / 0 | no | no | none | 0 / 0 |
| J | 1 / 1, match mode 0 | no | 0x12 | yes | 0 / 0 | no | no | none | 0 / 0 |
| K | 1 / 1, `main_player` null | - | 0x12 | yes | 0 / 0 | yes | yes (NGM, 3) | both lines | 1 / 1 |

In B and K the kill call comes before the reset call, and the key in both lines is the one at +0x5b8 before the reset.
