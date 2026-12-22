# G24. Medal kickbacks list and its row icons

The code: `../reimpl2/G24/redone.cpp`, written from this text only. Section 10 describes the functions of the group
that stayed as they were.

Behaviour description: what the code must achieve, not how. All numbers
with 0x are hexadecimal. "Image offset X" is the address `base + X` (`base` = the game image base). Values are
little-endian; u8/u32/s32 = unsigned/signed integers of that width; "pointer" = 8 bytes.

## 1. Purpose

The PS4 game kept the menu page of the medal kickbacks, but its list source for that page answers nothing. This
group answers every request of that list, as the PS3 version of the game did: the list title, the texts of a row
(name, level line, owned / unlock text, cash, description, duration, cost), the row pictures and status icons, the
selection, the "seen" marking, the locked flag, the cell size, and the click that equips a kickback.

Row 0 of the list is always "None"; row n (n >= 1) is the n-th kickback of the list kind being edited (competitive
or co-op). Everything runs on the game thread that updates and draws the menus; no locking, no timing.

## 2. What the new code must provide

Two functions with external C linkage, each marked `U3X_FN`, names and signatures exactly:

| Declaration | Called by |
|---|---|
| `extern "C" int u3x_kickback_source(uintptr_t base, int32_t *ev, void *s);` | the C part's one-line wrapper, for every list request of the menus (a chain of list sources) |
| `extern "C" void u3x_kickback_icons(uintptr_t base, void *s, int32_t *ev, int32_t row, int coop, uint32_t user, uint8_t *profile, int32_t loadout);` | `u3x_kickback_source` (operation 4); also declared by the C part, so it stays exported with this signature |

- `base`: game image base. `s`: the helper's menu state object (4.1). `ev`: one list request (4.2).
- `u3x_kickback_source` returns 1 when the request belongs to this list (its source tag matches, 4.2), otherwise 0
  with nothing touched. A 0 lets the caller pass the request on to the next list source.
- `u3x_kickback_icons` answers the picture requests of one row (rule R6). `row` = the requested row; `coop` non-zero
  = the co-op list; `user` = local user 0..3; `profile` = the menu user's profile object or null; `loadout` = the
  loadout being edited. It must work from its arguments alone (it does not rely on anything the list source set up),
  except that it is only ever called while the kickback table is loaded (see `u3h_sym_ready`, section 3).
- Internal helpers are free (any number, any names). The file already holds a namespace `g24` and a namespace
  `r2_G24` with the kept accessors of section 3: put new helpers in a namespace of another name, or make them
  file-private.

## 3. Existing project functions the new code may call

Exact declarations; declare them `extern "C"` in the part (several are already declared earlier in the file with the
same signature). They stay as they are.

Functions with an effect (each call counts):

| Declaration | Outcome |
|---|---|
| `int u3h_gate_closed(uintptr_t base, int32_t *ev);` | 0 while multiplayer is active. Otherwise it answers the request itself and returns non-zero. Call it exactly once per request whose tag matched, and only then. |
| `void u3h_k49_kickback(uintptr_t base, void *s, uint32_t user, int coop, int32_t row);` | Plays the click sound of kickback row `row` of the list kind (it depends on the row's unlock status only, not on the equipped kickback). |
| `void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);` | Makes the request a plain icon answer for UI icon `id` when that icon is in the game's UI texture table; for a missing icon it leaves the request untouched. |
| `void u3x_icon_answer(int32_t *ev, int32_t kind, int32_t a, int32_t b, int32_t c, int32_t index);` | Makes the request an image answer of kind `kind` (writes request words 2 and 4..12). |

Queries (no side effect; how often and in which order they are called is free; never call through a null pointer):

| Declaration | Outcome |
|---|---|
| `int u3h_sym_ready(uintptr_t base, void *s, uint32_t id);` | Non-zero when the script module that holds symbol `id` is loaded. The kickback table is symbol 0xd9f6ada2. The kept accessors below read that table through a game function that halts the game when the symbol is not loaded: call them only after `u3h_sym_ready(base, s, 0xd9f6ada2)` returned non-zero for this request. |
| `const char *u3h_text(uintptr_t base, void *s, uint32_t id);` | The localized text of text id `id`; never null (may be ""). It stays valid (it points into the game's text data). |
| `void u3h_text_num(uintptr_t base, void *s, char *buf, uint32_t size, uint32_t id, int32_t value);` | Sets `buf[0]` = 0, then (when the game's formatter is available) writes the localized text `id` with the number `value` filled in into `buf`: at most `size` bytes including the NUL. |
| `const char *u3h_fmt(void *s, const char *format, int64_t a0, const char *s0, const char *s1, const char *s2);` | Formats `format` with the number `a0` (and up to three strings) into a buffer of the C part and returns it; valid until the next `u3h_fmt` call. |
| `int32_t u3h_icon_index(uintptr_t base, uint32_t id);` | Index of UI icon `id` in the game's UI texture table, or a negative value when the icon is missing. |
| `uint32_t u3h_crc_sid(const char *name);` | The string id of a name. Pure. |
| `int u3x_booster_unlocked(void *s, uint32_t user, uint32_t id);` | 1 when item `id` is unlocked for `user`, else 0. It takes the image base from the state object, offset 760 (4.1): that field must hold this request's `base` before the call. |
| `void *u3x_unlock_entry(uintptr_t base, void *s, uint32_t id);` | The unlock entry of item `id` (may be null; null also when the game function behind it is missing). |
| `uint8_t *u3x_kickback_nth(void *s, int32_t n, int coop);` | Kickback entry number `n` (from 0) of the co-op list (`coop` non-zero) or the competitive list (4.3); null when `n` is negative or there are not that many. |
| `int32_t u3x_kickback_count(void *s, int coop);` | Number of kickbacks in the co-op / competitive list (0 without a table). |
| `uint8_t *u3x_kickback_by_id(void *s, uint32_t id);` | The first kickback entry with this id, whatever list it is in; null when there is none. |
| `uint32_t u3x_unlock_icon(int status);` | The UI icon of unlock status 1, 2 or 3 (5.2); 0 for every other value. |

From `CONVENTIONS.h`: `rd`, `at`, `ext_ea()`, `f_add`, `f_less`, `U3X_FN`, `U3X_RO`.

Effects that count: the request's words and text answer, the state object's offset 760 and text buffer, the image
s32 at 0x17d998c, the counters ea[16..19], and the calls of `u3h_gate_closed`, `u3h_k49_kickback`, native 28 and
native 32 (4.1), with their arguments.

## 4. Records and layouts

### 4.1 The state object `s`

| Offset | Type | Meaning |
|---|---|---|
| 760 | u64 | the image base (written by the list source, R1) |
| 768 + 8·k | pointer to function | "native k": a game function the helper found at start; any of them may be null |
| 0x2c80 | 251 bytes | text buffer shared with other lists; texts this list composes are written here (R4) |

Natives used (call through the pointer in the state object; "unlocks" = image offset 0x17f3068, the unlock manager):

| k | Signature | Meaning |
|---|---|---|
| 26 | `const char *(uint32_t id, uint32_t zero)` | text: what unlocks item `id` / its price |
| 28 | `void (uint8_t *profile, int32_t item, uint32_t value, int32_t loadout)` | stores loadout item `item` of `loadout` in the profile (effect) |
| 32 | `void (uintptr_t unlocks, uint32_t user, uint32_t id, uint32_t zero)` | marks item `id` as seen: it no longer shows the "new" marker (effect) |
| 33 | `int32_t (void *block, uint32_t id)` | the level (tier number, 0 = first) the user has reached for kickback `id`. `block` = 32 bytes, all zero except the u32 at +0xc = the user index; the game reads only that word |
| 34 | `uint32_t (uint8_t *profile, int32_t item, int32_t loadout)` | loadout item `item` of `loadout` |
| 35 | `int32_t (uintptr_t unlocks, uint32_t user, void *entry)` | unlock status of an item, from its unlock entry (`u3x_unlock_entry`; pass it even when null): 0 = owned, 1, 2, 3 = not owned in different ways, other values possible |
| 36 | `uint32_t (uintptr_t unlocks, uint32_t user, uint32_t id, uint32_t zero)` | "new" state of item `id`: the item shows the "new" marker when the low 8 bits are non-zero |

Loadout item 7 is the equipped kickback (value = the kickback id; 0 = none).

### 4.2 A list request `ev`

`ev` is an array of 32-bit words; "word n" is at byte 4·n.

| Field | Meaning |
|---|---|
| word 0 | operation |
| word 1 | the row (in); the answer of operations 5, 6, 0x11 and of operation 6 without a table (out) |
| words 2 .. 12 | image answer (written by `u3h_set_icon` / `u3x_icon_answer`) |
| word 0xe | answer of operation 3 and of operation 11 |
| word 0x13 | the value id asked (operation 11) |
| word 0x14 | the image slot asked (operation 4): 0xf5a294f3 = the kickback's picture, 0 = the status icon |
| word 0x15 | the text slot asked (operation 2), compared as a u32 |
| word 0x17 | the clicked row, s32 (operation 0x16) |
| words 0x1f, 0x20 | cell width and height, float bit patterns (operation 12) |
| pointer at byte 0x40 | the text answer |
| pointer at byte 0x98 | the source descriptor (may be null); its u32 at +0x1c is the source tag |

Source tag of this list: 0x4c414e44. "Text answer = T" means the pointer at byte 0x40 becomes T; when a rule gives no
text answer, that pointer is not written.

### 4.3 The kickback table (game data, read through the kept accessors)

A kickback entry (0x28 bytes):

| Offset | Type | Meaning |
|---|---|---|
| 0 | u32 | kickback id |
| 4 | u32 | text id of the name |
| 8 | s32 | medal cost |
| 0xc | s32 | number of tiers |
| 0x18 | pointer | the tiers, 0x18 bytes each (may be null) |
| 0x20 | u32 | flags: value 1 = in the competitive list, value 2 = in the co-op list |

A tier (0x18 bytes): +0 u32 UI icon id of the tier's picture; +4 u32 text id of its description; +8 32-bit float,
its duration in seconds (zero or below = until death). "Tier k" of an entry is at tiers + 0x18·k.

"The entry of row r" = `u3x_kickback_nth(s, r − 1, coop)` for r >= 1; rows 0 and below have none (do not form
r − 1 for them: `selected` and word 1 may hold any s32, −2^31 included), and rows beyond the list have none.

### 4.4 Game data and helper words

| Where | Type | Meaning |
|---|---|---|
| image 0x17d9988 | s32 | the loadout being edited; 4 = the co-op loadout |
| image 0x17d998c | s32 | the selected row of this list (0 = "None") |
| image 0x17bde75 | u8 | non-zero: the menu user is 1 |
| image 0x17bf714 | u32 | the menu user otherwise |
| image 0x17dd610 | pointer | the profile objects, 0x7b00 bytes each (may be null) |
| profile + 0x74c | u32 | the player's cash |
| `ext_ea()[0]` bit 4 (0x10) | | set = this list's row icons are switched off |
| `ext_ea()[0]` bit 5 (0x20) | | set = the boosters' icons are switched off; this list's cell size follows it |
| `ext_ea()[16]` .. `[19]` | u32 | counters (+1 each, wrapping): 16 kickback picture requests, 17 "equipped" checks, 18 "new" markers, 19 status icons |

## 5. Ids and texts

### 5.1 Text ids (through `u3h_text` unless said otherwise)

| Id | Text |
|---|---|
| 0x87b43182 | the list title |
| 0x9d3c6e80 | name of the "None" row |
| 0x034c8e1e | description of the "None" row |
| 0xadfc7da6 | the word "Level" |
| 0x69443c24 | the medal cost line, a text with one number (through `u3h_text_num`) |
| 0xecf338f6 | "owned" |
| 0xba6d58f7 | the cash label |
| 0x3badfdd5 | the duration label |
| 0xa80e2d11 | "until death" |
| 0xe7624faa | "seconds" |
| 0x819103cc | the cost format, one number (through `u3h_fmt`) |

Text slots (word 0x15): 0 name; 3 level line; 4 owned / unlock text; 8 cash; 0x80d4cc7b description; 0xadacdbf3
duration; 0xb684d68b cost. Value id (word 0x13): 0x67a48eb9.

The helper's own texts (read-only helper data): the empty text ""; a space " "; a single backslash (0x5c, the line
separator of this list's menu text); the colour escape `|@Cff00ff00|`.

### 5.2 Icons (by texture name; the id is `u3h_crc_sid(name)`)

The new code holds these names as read-only data and computes the ids; it holds no icon id as a number. The ids
are given as check values.

| Icon | Texture name | Id |
|---|---|---|
| "equipped" check | `general/net/menu-icons/icon-check` | 0x08208d0a |
| empty kickback | `general/net/medal-streak/empty` | 0x19d9ea44 |
| kickback fallback | `general/net/medal-streak/medal-streak` | 0x91fb026b |
| status 1 (through `u3x_unlock_icon`) | `general/net/menu-icons/money` | 0xc2bb8920 |
| status 2 (through `u3x_unlock_icon`) | `general/net/menu-icons/money-slashed` | 0x83817313 |
| status 3 (through `u3x_unlock_icon`) | `general/net/menu-icons/icon-locked` | 0x7bebc95f |

The "new" marker is the image answer `u3x_icon_answer(ev, 0x2f, 0, 0, 0, −1)`.

## 6. Rules

### R1. Which requests, and the values the rules use

- The request is this list's when the descriptor pointer (byte 0x98) is not null and its tag is 0x4c414e44.
  Otherwise: return 0, nothing touched.
- `u3h_gate_closed(base, ev)` non-zero: return 1, nothing else touched.
- Otherwise the state object's offset 760 = `base` (for every such request, also when the table is not loaded).
- Kickback table not loaded (`u3h_sym_ready(base, s, 0xd9f6ada2)` is 0): operation 6 sets word 1 = −1; every other
  operation changes nothing more. Return 1.
- Table loaded: the request is answered by R2 and 1 is returned, also for operations not listed there.
- The order of the points above is observable: each applies only to a request the earlier ones let through.

Where R2 to R5 name one of these values, it means (R6 uses the arguments of `u3x_kickback_icons` instead, section 2):

| Name | Meaning |
|---|---|
| cash | u32 at profile + 0x74c; 0 without a profile |
| coop | 1 when loadout is 4, else 0 |
| loadout | s32 at image 0x17d9988 |
| menu user | 1 when the u8 at image 0x17bde75 is non-zero, else the u32 at image 0x17bf714 |
| profile | (pointer at image 0x17dd610) + 0x7b00 · menu user; null when that pointer is null or the menu user is 4 or more |
| row | word 1 (s32) |
| selected | s32 at image 0x17d998c |
| user | menu user AND 3 |

When and how often these values are read is free; nothing requires computing them up front, and a rule that does not
name a value need not read it.

- After every request that got this far, the shared text buffer (s + 0x2c80) holds a NUL-terminated text: the text
  this request composed (R4), or else the empty text (its first byte is 0; the other bytes do not matter).

### R2. Operations (table loaded)

**M** (the "seen" marking): when the entry of row `selected` exists and native 32 is not null, native 32(base +
0x17f3068, user, id of that entry, 0) is called once; otherwise nothing.

| Operation | Effect |
|---|---|
| 1 | M, and text answer = text 0x87b43182 (the title); the two are independent, order free |
| 2 | row texts, R3 |
| 3 | when row is not 0, the entry of row exists and `u3x_booster_unlocked(s, user, its id)` is 0: word 0xe = 2 (locked). Otherwise nothing |
| 4 | when bit 4 of ea[0] is clear: what `u3x_kickback_icons(base, s, ev, row, coop, user, profile, loadout)` does (R6). Set: nothing |
| 5 | word 1 = selected |
| 6 | word 1 = `u3x_kickback_count(s, coop)` (the last row index, row 0 being "None") |
| 9 | M |
| 10 | image s32 0x17d998c = row (any value, not checked) |
| 11 | when word 0x13 is 0x67a48eb9: word 0xe = 4. Otherwise nothing |
| 12 | when bit 5 of ea[0] is clear: words 0x1f and 0x20 = 0x43000000 (128.0). Set: nothing |
| 0x11 | word 1 = 8 |
| 0x16 | the equip of R5, and the click sound `u3h_k49_kickback(base, s, user, coop, word 0x17)` (always); the two are independent, order free |
| other | nothing |

### R3. Row texts (operation 2), by text slot

Let E = the entry of row (none for row 0).

| Text slot | Text answer |
|---|---|
| 0 | row 0: text 0x9d3c6e80. E exists: the text of E's name id. Otherwise none |
| 3 | row 0: text 0x034c8e1e. E exists: the level line (R4). Otherwise none |
| 4 | none for row 0 or without E. `u3x_booster_unlocked(s, user, E's id)` non-zero: text 0xecf338f6. Otherwise: the pointer native 26(E's id, 0) returns, used as it is; the helper's empty text when native 26 is null |
| 8 | for every row (also row 0 and rows without an entry): the cash line (R4) |
| 0x80d4cc7b | E exists and its tiers pointer is not null: the text of tier 0's description id. Otherwise none |
| 0xadacdbf3 | E exists and its tiers pointer is not null: the duration line of tier 0 (R4). Otherwise none |
| 0xb684d68b | E exists: `u3h_fmt(s, text 0x819103cc, E's medal cost (s32 widened to 64 bits), null, null, null)`. Otherwise none |
| any other | none |

### R4. Composed texts

A composed text is the concatenation of its pieces, cut after its first 250 characters, followed by a NUL, written
at s + 0x2c80; the text answer points at s + 0x2c80.

- **Level**: level = native 33's answer for E's id and `user` (0 when native 33 is null; a negative answer counts
  as 0). Pieces: text 0xadfc7da6, " ", (level + 1) in decimal (level 2147483647 gives "2147483648"), "\", then tier
  number `level`'s description text only when the tiers pointer is not null and level < the tier count (signed
  comparison), then "\" (both backslashes are always there), then the cost line: what `u3h_text_num(base, s, buf,
  128, 0x69443c24, E's medal cost)` writes into a 128-byte buffer of the new code (so at most 127 characters; empty
  when it writes nothing).
- **Cash**: text 0xba6d58f7, `|@Cff00ff00|`, cash in decimal with a comma between groups of three digits counted
  from the right ("1,234,567"; no comma below 1000).
- **Duration** (d = tier 0's 32-bit float duration): text 0x3badfdd5, " ", then
  - d <= 0 as a float (+0.0 and −0.0 included; a NaN is not <= 0): text 0xa80e2d11;
  - otherwise: N in decimal, " ", text 0xe7624faa.

  N is required bit-exact: take the sum h = d + 0.5 rounded once to single precision (round to nearest, ties to
  even: what `f_add(d, 0x3f000000)` gives), then cut off its fraction (towards zero) as a signed 64-bit integer.
  When h is a NaN, infinite, or 2^63 or more, N = −9223372036854775808 (printed with its "-"). `f_to_int` of
  CONVENTIONS.h converts to 32 bits only; values of h from 2^31 up need a 64-bit result (from the float's bits, or an own 64-bit
  conversion). Examples in 8.1.

### R5. Equip (operation 0x16)

Let clicked = word 0x17 (s32).

Exactly one row applies:

| Case | Effect |
|---|---|
| native 28 and profile present, clicked > 0, entry E, native 35 not null, status of E anything but exactly 0 | nothing (buying is not part of this list) |
| native 28 and profile present, clicked > 0, entry E, native 35 not null, status of E is exactly 0 (the full s32) | native 28(profile, 7, E's id, loadout) |
| native 28 and profile present, clicked > 0, entry E, native 35 null | nothing |
| native 28 and profile present, clicked > 0, no entry of row clicked | nothing |
| native 28 and profile present, clicked <= 0 ("None") | native 28(profile, 7, 0, loadout) |
| native 28 is null, or no profile | nothing |

"Status of an id" = native 35(base + 0x17f3068, user, `u3x_unlock_entry(base, s, id)`), the entry passed even when it
is null. The profile is not saved here.

### R6. Row icons (`u3x_kickback_icons`)

E = the entry of row `row` (4.3; none for row 0 and below and beyond the list). By image slot (word 0x14):

**Slot 0xf5a294f3, the kickback's picture.** ea[16] += 1, then:

| Case | Answer |
|---|---|
| row 0, or no E | icon "empty kickback" (request untouched when that icon is missing from the UI table) |
| E exists | level as in R4 (native 33, 0 when null, negatives count as 0); icon = the icon id of tier number `level` (tiers + 0x18·level; the level is NOT compared with the tier count), or 0 when the tiers pointer is null. When icon is non-zero and `u3h_icon_index(base, icon)` is not negative: that icon. Otherwise: icon "kickback fallback" (untouched when that is missing too) |

**Slot 0, the status icon.** W = the equipped entry: `u3x_kickback_by_id(s, native 34(profile, 7, loadout))`; W is
none when `profile` is null or native 34 is null. Exactly one row applies:

| Case | Answer | Counter |
|---|---|---|
| E and W are the same entry, or both none | icon "equipped" check | ea[17] += 1 (also when the icon is missing from the UI table) |
| E none, W exists | nothing | |
| E exists, E is not W, native 36 not null and the low 8 bits of native 36(base + 0x17f3068, user, E's id, 0) non-zero | the "new" marker (5.2) | ea[18] += 1 |
| E exists, E is not W, not new, native 35 not null, `u3x_unlock_icon(status of E's id)` non-zero | that icon | ea[19] += 1 (also when the icon is missing from the UI table) |
| otherwise (status 0 or any value other than 1, 2, 3; native 35 null) | nothing | |

The priority of these rows is observable and must stay: the equipped check comes before the "new" marker, and the
"new" marker before the status icon. An equipped entry that is also "new" shows the check, not the marker, and a
"new" entry that also has a status icon shows the marker (only one counter moves).

**Any other slot:** nothing.

"Icon X" as an answer = the effect of `u3h_set_icon(base, ev, X)`: the request becomes an icon answer when X is in
the UI texture table and stays untouched otherwise.

## 7. Edge cases

- Wrong or null descriptor: 0, nothing touched (not even offset 760). Gate closed: 1, offset 760 not written, the
  text buffer untouched.
- Table not loaded: offset 760 written, buffer untouched, word 1 = −1 only for operation 6.
- Menu user 4 or more: user = menu user AND 3 (5 gives user 1), no profile, cash 0, equip does nothing.
- Rows: row 0 never has an entry; it differs from other entry-less rows only in text slots 0 and 3 ("None" texts),
  in operation 3 (never locked), and through the status-icon rule (both none = check).
- Operation 10 stores any row, also negative or beyond the list; later requests then find no entry for it.
- The "equipped" check: when nothing is equipped (item 7 = 0 and no entry has id 0), no profile, native 34 null, or
  an equipped id not in the table, every row without an entry (row 0, rows beyond the list) gets the check. An
  equipped kickback that is in the table but not in this list kind (W exists, never equal to a row's E) gives row 0
  no check.
- Level at or beyond the tier count: the level line leaves the tier description out; the picture still reads tier
  number `level` (whatever lies there).
- Text slot 4 with native 26 answering null: the text answer becomes null.
- Status from a null unlock entry (native 24 missing): native 35 is still called, with a null entry.
- "New" uses only the low 8 bits: an answer of 0x100 is not new, 0x1ff is new. Status uses the full s32: 0x101 or
  −1 shows no icon, and equip stores only for exactly 0.

## 8. Examples

Worked out with stand-ins for the game. Text ids without a stand-in print as `<id>`.
Stand-in texts: 0xadfc7da6 "Level", 0x3badfdd5 "Duration:", 0xa80e2d11 "Until death", 0xe7624faa "seconds",
0xba6d58f7 "Cash:", 0x87b43182 "MEDAL KICKBACKS", 0x9d3c6e80 "None", 0x034c8e1e "No kickback", 0xecf338f6 "Owned",
0x819103cc "%d Medals"; `u3h_text_num` writes "<cost> medals"; native 26 writes "Unlocks at rank <id & 0xff>".
`UNCHANGED` = the text answer is not written. Inside tables, `\|` stands for one `|` character and `\\` for one
backslash (markdown escapes); the texts contain no other backslashes.

Table used (rows of the competitive list: 1 = A1, 2 = A3, 3 = A4; of the co-op list: 1 = A2, 2 = A3):

| Entry | Id | Name id | Cost | Tier count | Flags | Tiers (icon, description, duration) |
|---|---|---|---|---|---|---|
| A1 | 0xa0000001 | 0x11110001 | 3 | 3 | 1 | (0xc0000010, 0xd0000010, 10.0), (0xc0000011, 0xd0000011, 20.0), (0xc0000012, 0xd0000012, 0.0) |
| A2 | 0xa0000002 | 0x11110002 | 5 | 2 | 2 | two tiers |
| A3 | 0xa0000003 | 0x11110003 | 7 | 1 | 3 | (0xc0000030, 0xd0000030, 3.0) |
| A4 | 0xa0000004 | 0x11110004 | 9 | 2 | 1 | tiers pointer null |
| A5 | 0xa0000005 | 0x11110005 | 11 | 1 | 0 | in no list |

### 8.1 Duration line (tier 0 duration as a float bit pattern)

| d (bits) | d | Text answer |
|---|---|---|
| 0x00000000 | +0.0 | "Duration: Until death" |
| 0x80000000 | −0.0 | "Duration: Until death" |
| 0xbf800000 | −1.0 | "Duration: Until death" |
| 0xff800000 | −inf | "Duration: Until death" |
| 0x00000001 | smallest denormal | "Duration: 0 seconds" |
| 0x3e800000 | 0.25 | "Duration: 0 seconds" |
| 0x3effffff | largest float below 0.5 | "Duration: 1 seconds" |
| 0x3f000000 | 0.5 | "Duration: 1 seconds" |
| 0x3f800000 | 1.0 | "Duration: 1 seconds" |
| 0x3fb33333 | 1.4 | "Duration: 1 seconds" |
| 0x3fc00000 | 1.5 | "Duration: 2 seconds" |
| 0x40200000 | 2.5 | "Duration: 3 seconds" |
| 0x41200000 | 10.0 | "Duration: 10 seconds" |
| 0x4a7ffffe | 4194303.5 | "Duration: 4194304 seconds" |
| 0x4b000001 | 8388609.0 | "Duration: 8388610 seconds" |
| 0x4b000002 | 8388610.0 | "Duration: 8388610 seconds" |
| 0x4b7fffff | 16777215.0 | "Duration: 16777216 seconds" |
| 0x4f32d05e | 3.0e9 | "Duration: 3000000000 seconds" |
| 0x5effffff | just below 2^63 | "Duration: 9223371487098961920 seconds" |
| 0x5f000000 | 2^63 | "Duration: -9223372036854775808 seconds" |
| 0x7f800000 | +inf | "Duration: -9223372036854775808 seconds" |
| 0x7fc00000 | NaN | "Duration: -9223372036854775808 seconds" |
| 0xffc00000 | negative NaN | "Duration: -9223372036854775808 seconds" |

Slot 0xadacdbf3: competitive row 2 (A3) gives "Duration: 3 seconds"; row 3 (A4, null tiers) UNCHANGED.

### 8.2 Level line (text slot 3, competitive list)

| Row | Native 33 answer for the row's id | Text answer |
|---|---|---|
| 0 | — | "No kickback" |
| 1 (A1) | 0 | "Level 1\\<d0000010>\\3 medals" |
| 1 | 1 | "Level 2\\<d0000011>\\3 medals" |
| 1 | 2 | "Level 3\\<d0000012>\\3 medals" |
| 1 | 3 (= tier count) | "Level 4\\\\3 medals" |
| 1 | −5 | "Level 1\\<d0000010>\\3 medals" |
| 1 | 2147483647 | "Level 2147483648\\\\3 medals" |
| 1 | native 33 null | "Level 1\\<d0000010>\\3 medals" |
| 1 | 1, `u3h_text_num` writes nothing | "Level 2\\<d0000011>\\" |
| 3 (A4, tiers null) | 0 | "Level 1\\\\9 medals" |
| 5 (beyond), −1 | — | UNCHANGED |

(So "Level 1\\<d0000010>\\3 medals" is the 26 characters `Level 1`, one backslash, `<d0000010>`, one backslash,
`3 medals`; "Level 4\\\\3 medals" has two backslashes in a row.)

Cuts: with a 240-character "Level" text, row 1, level 0, the answer is the 240 characters, then " 1\<d00000"
(250 characters in all). A cost text of 200 characters + the number leaves exactly 127 characters after the last
backslash (the 128-byte buffer).

### 8.3 Cash line (text slot 8, any row)

| Cash | Text answer |
|---|---|
| 0 | "Cash:\|@Cff00ff00\|0" |
| 7 | "Cash:\|@Cff00ff00\|7" |
| 999 | "Cash:\|@Cff00ff00\|999" |
| 1000 | "Cash:\|@Cff00ff00\|1,000" |
| 12345 | "Cash:\|@Cff00ff00\|12,345" |
| 1234567 | "Cash:\|@Cff00ff00\|1,234,567" |
| 4294967295 | "Cash:\|@Cff00ff00\|4,294,967,295" |
| menu user u32 = 5 (no profile) | "Cash:\|@Cff00ff00\|0" |
| byte 0x17bde75 set, u32 = 3, profile 1 cash 4321 | "Cash:\|@Cff00ff00\|4,321" |
| profiles pointer null | "Cash:\|@Cff00ff00\|0" |

### 8.4 Other text slots (A1 unlocked, A3 locked, native 33 answers 1 for A1)

| List, row | Slot | Text answer |
|---|---|---|
| competitive 0 | 0 | "None" |
| competitive 1 | 0 | "<11110001>" |
| competitive 2 | 0 | "<11110003>" |
| competitive 4 | 0 | UNCHANGED |
| co-op 1 | 0 | "<11110002>" |
| co-op 3 | 0 | UNCHANGED |
| competitive 0 | 4 | UNCHANGED |
| competitive 1 | 4 | "Owned" |
| competitive 2 | 4 | "Unlocks at rank 3" |
| competitive 2, native 26 null | 4 | "" |
| competitive 0 | 0x80d4cc7b | UNCHANGED |
| competitive 1 | 0x80d4cc7b | "<d0000010>" (tier 0, not the level's tier) |
| competitive 3 | 0x80d4cc7b | UNCHANGED |
| competitive 0 | 0xb684d68b | UNCHANGED |
| competitive 2 | 0xb684d68b | "7 Medals" |
| competitive 1 | 5 | UNCHANGED |

### 8.5 Picture slot (0xf5a294f3), competitive list

| Row, situation | Answer | ea[16] |
|---|---|---|
| 0 | icon 0x19d9ea44 | +1 |
| 5 (beyond) | icon 0x19d9ea44 | +1 |
| 0, empty icon missing from the UI table | request untouched | +1 |
| 1, level 0 | icon 0xc0000010 | +1 |
| 1, level 2 | icon 0xc0000012 | +1 |
| 1, level −1 | icon 0xc0000010 | +1 |
| 1, native 33 null | icon 0xc0000010 | +1 |
| 1, level 3 (= tier count; the word at tiers + 0x18·3 is 0) | icon 0x91fb026b | +1 |
| 1, level 3 (= tier count; the word at tiers + 0x18·3 is 0xc0000013, in the UI table) | icon 0xc0000013 (no clamp, no fallback) | +1 |
| 1, level 1, 0xc0000011 missing from the UI table | icon 0x91fb026b | +1 |
| 1, level 0, tier icon and fallback both missing | request untouched | +1 |
| 3 (A4, tiers null) | icon 0x91fb026b | +1 |

### 8.6 Status slot (0), competitive list; "new" and status answers apply to A1 and A3

| Row | Equipped (item 7) | Other | Answer | ea[17], [18], [19] |
|---|---|---|---|---|
| 0 | 0 | | check 0x08208d0a | 1, 0, 0 |
| 0 | A1 | | nothing | 0, 0, 0 |
| 0 | 0xdeadbeef (not in table) | | check | 1, 0, 0 |
| 0 | A5 (in table, no list) | | nothing | 0, 0, 0 |
| 0 | 0 | check icon missing | untouched | 1, 0, 0 |
| 5 (beyond) | 0 | | check | 1, 0, 0 |
| 5 (beyond) | A1 | | nothing | 0, 0, 0 |
| 1 (A1) | A1 | new = 1, status 1 | check | 1, 0, 0 |
| 1 (A1) | A1 | profile null, status 1 | icon 0xc2bb8920 | 0, 0, 1 |
| 1 (A1) | A1 | native 34 null, status 1 | icon 0xc2bb8920 | 0, 0, 1 |
| 2 (A3) | A1 | new = 1 | "new" marker | 0, 1, 0 |
| 2 | A1 | new = 0x100, status 0 | nothing | 0, 0, 0 |
| 2 | A1 | new = 0x1ff | "new" marker | 0, 1, 0 |
| 2 | A1 | native 36 null, status 1 | icon 0xc2bb8920 | 0, 0, 1 |
| 2 | 0 | status 0 | nothing | 0, 0, 0 |
| 2 | 0 | status 1 / 2 / 3 | icon 0xc2bb8920 / 0x83817313 / 0x7bebc95f | 0, 0, 1 |
| 2 | 0 | status 4, 0x101, −1 | nothing | 0, 0, 0 |
| 2 | 0 | native 35 null | nothing | 0, 0, 0 |
| 2 | 0 | status 3, locked icon missing | untouched | 0, 0, 1 |

Image slot 7: nothing. Operation 4 with bit 4 of ea[0] set: nothing.

### 8.7 Operations (A1 unlocked and status 0; A3 locked and status 1, status 0 in the co-op cases)

| Request | Result |
|---|---|
| op 1, selected 2 | answer "MEDAL KICKBACKS"; native 32(unlocks, 0, 0xa0000003, 0) |
| op 1, selected 0 | answer "MEDAL KICKBACKS"; no marking |
| op 9, selected 1 | native 32(unlocks, 0, 0xa0000001, 0); answer UNCHANGED |
| op 9, co-op, selected 3 (beyond) | nothing |
| op 9, native 32 null | nothing |
| op 3, row 0 / 1 (unlocked) / 7 (beyond) | word 0xe unchanged |
| op 3, row 2 (locked) | word 0xe = 2 |
| op 5, selected 3 | word 1 = 3 |
| op 6 competitive / co-op | word 1 = 3 / 2 |
| op 10, row −7 | selected = −7 (word 1 stays −7) |
| op 11, word 0x13 = 0x67a48eb9 / 5 | word 0xe = 4 / unchanged |
| op 12, ea[0] bit 5 clear / set | words 0x1f, 0x20 = 0x43000000 / unchanged |
| op 0x11 | word 1 = 8 |
| op 7 (unlisted) | nothing (buffer byte 0 = 0) |
| op 0x16, clicked 0, loadout 2 | sound(user 0, coop 0, row 0); native 28(profile, 7, 0, 2) |
| op 0x16, clicked −1 | sound(row −1); native 28(profile, 7, 0, 0) |
| op 0x16, clicked 1 (A1, status 0) | sound(row 1); native 28(profile, 7, 0xa0000001, 0) |
| op 0x16, clicked 2 (A3, status 1) | sound(row 2); no store |
| op 0x16, clicked 9 (beyond) | sound(row 9); no store |
| op 0x16, co-op, clicked 2 (A3, status 0) | sound(user 0, coop 1, row 2); native 28(profile, 7, 0xa0000003, 4) |
| op 0x16, native 28 null / no profile / native 35 null / status 0x100 | sound only |
| any op, wrong tag or null descriptor | returns 0; nothing touched |
| op 6, gate closed | returns 1; offset 760 and the buffer untouched; word 1 unchanged |
| op 6 / 1 / 2 / 5, table not loaded | returns 1; offset 760 = base; buffer untouched; word 1 = −1 for op 6 only |

In every listed operation with the table loaded the shared buffer's first byte is 0 afterwards unless the answer was
composed there.

## 9. Helper build constraints

- The part is appended to `u3x_fixes.cpp` and compiled freestanding: `--target=x86_64-unknown-elf -std=c++20 -O2
  -ffreestanding -fno-builtin -fPIC -fvisibility=hidden -mno-red-zone -mno-sse -fno-stack-protector -fno-exceptions
  -fno-rtti -fno-jump-tables -nostdlibinc`.
- Every function `U3X_FN` (section `.text.ext`, not inlined); entry points `extern "C"`.
- No global or static variables (none is needed). Local buffers on the stack are fine (the 128-byte cost line).
- Every text and icon name in `U3X_RO` arrays; no string literals anywhere else. No static tables of game values
  (single ids as constants are fine; icon ids come from names, 5.2).
- No `float` / `double` values: the duration uses the bit-pattern tools of `CONVENTIONS.h` (`f_add`, `f_less`) and,
  for the 64-bit result, either the float's bits or a short own inline conversion. No float passed or returned by
  value between non-inlined functions.
- No library calls (no `strlen`, `memcpy`, `snprintf`), no heap, no exceptions, no RTTI.
- Only the shared tools of `CONVENTIONS.h` and the functions of section 3.

## 10. Kept functions

`u3x_kickback_nth`, `u3x_kickback_count`, `u3x_kickback_by_id` and `u3x_unlock_icon` stayed as they were
(`../reimpl2/G24/part.cpp`). Section 3 says what they answer. Two more facts:

- The accessors read the kickback table of the running game each time (native 13 with the table's symbol), in table
  order; a table that is missing or empty has no entries.
- The status icons are the string ids of the texture names "general/net/menu-icons/money" (status 1, can be bought),
  "general/net/menu-icons/money-slashed" (2, cannot be bought) and "general/net/menu-icons/icon-locked" (3, locked).
