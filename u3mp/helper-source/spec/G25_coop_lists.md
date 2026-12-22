# G25. Co-op weapon list, co-op weapon mods list, hunter class list

The code: `../reimpl2/G25/redone.cpp`, written from this text only. Section 10 describes the functions of the group
that stayed as they were.

Behaviour description: what the code must achieve. Any shape (other branches,
other helpers, other order of work) is fine as long as every rule and example holds. Offsets are hexadecimal when
written with 0x; "image X" means the address `base + X`; values are little-endian; "word n" of a request is the
32-bit value at byte offset 4·n of the request; "u32 / s32 / u8" are unsigned / signed integers of that width.

## 1. Purpose

On PS4 the menu pages for co-op weapons, their mods, and the hunter class choice still exist, but the game's list
sources behind them are empty or reduced. PS3 1.19 filled them. Three helper list sources answer those pages'
list requests the PS3 way:

- **Weapon list** (`u3x_coop_weapon_source`): one row per co-op weapon. Name, weapon image, a "fresh item" badge,
  the icons of up to two fitted mods, selection, cell dimensions, and the click that picks the weapon for the mods
  page.
- **Mods list** (`u3x_coop_mods`): one row per mod of the weapon picked on the weapon list. Name, description,
  unlock text, cash line, weapon name, icon, state picture, selection, the page refresh, and the click that puts an owned
  mod on the gun or takes it off.
- **Hunter class list** (`u3x_spoiler_list`, shown to a co-op hunter while dead): one row per class the current
  round offers. Name, level picture, the user's kickback balance with its icon, selection, a "pickable"
  answer per row, and the pick that stores the class in the player's net record and closes the menu.
  `u3x_spoiler_entry` maps a row of that list to its class record.

All calls arrive on the game's menu thread (update and draw); no locking, no timing.

## 2. What the new code must provide

Four functions with external C linkage, each marked `U3X_FN`, names and signatures exactly:

| Declaration | Called by |
|---|---|
| `extern "C" uint8_t *u3x_spoiler_entry(uintptr_t base, void *s, int32_t row, int32_t *index);` | this group, and a C wrapper of the helper's C part |
| `extern "C" int u3x_spoiler_list(uintptr_t base, int32_t *ev, void *s);` | the C part's one-line wrapper, for every list request |
| `extern "C" int u3x_coop_mods(uintptr_t base, int32_t *ev, void *s);` | the C part's one-line wrapper, for every list request |
| `extern "C" int u3x_coop_weapon_source(uintptr_t base, int32_t *ev, void *s);` | the C part's one-line wrapper, for every list request |

- `base`: game image base. `s`: the helper's menu state object (4.1). `ev`: one list request (4.2).
- Each list source returns 1 for a request that carries its own source tag (4.2), otherwise 0 with
  nothing touched and nothing called. A 0 lets the caller offer the request to the next list source.
- `u3x_spoiler_entry`: `row` is a row of the hunter class list; `index` may be null, and on success gets the table
  position (6.4). Returns the class record or null.
- Internal helpers are free (any number, any names). The file already holds namespaces `g25a` and `g25b` with kept
  code; put new helpers in a namespace of another name, or make them file-private.

## 3. Existing project functions the new code may call

They stay as they are. The `extern "C"` ones: declare them `extern "C"` in the part.

**Request answers** (they write into the request):

| Declaration | Outcome |
|---|---|
| `void u3x_money_text(uintptr_t base, void *s, int32_t *ev);` | Builds the money line (localized label, a green colour code, then the cash of the menu user grouped by commas) in the state's shared text buffer and points the text answer at it. |
| `int u3h_j11_rowimg(int32_t *ev, uint32_t weapon);` | Makes the request the game's weapon-image answer for weapon id `weapon` and counts it, unless a helper switch turns this off (then nothing). Result not needed. Has a side effect (counter): call it only where 6.2 says. |
| `void u3h_lock_overlay(int32_t *ev);` | Makes the request the "fresh item" badge answer (writes the image words 2..12). |
| `void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);` | Turns the request into an icon answer for UI icon `id` when that icon is in the game's UI texture table; otherwise leaves the request as it is. "Icon answer X" below means this call. |

**Calls with an effect elsewhere** (call them exactly where the rules say, once per occasion):

| Declaration | Outcome |
|---|---|
| `int u3h_gate_closed(uintptr_t base, int32_t *ev);` | Returns 0 during multiplayer. Outside multiplayer it answers the request itself (empty text, a counter) and returns non-zero. Call it exactly once per request whose tag matched, and never for another request. |
| `void u3h_coop_mod_sound(uintptr_t base, void *s, uint32_t user, uint32_t weapon, uint8_t *mods, uint32_t n, int32_t row);` | Click feedback for mod row `row` of weapon `weapon` (mod rows `mods`, `n` of them): owned or buyable mods give the confirm tone, other unlock states the error tone; no sound for a row index outside the rows. |
| `void u3h_preview_mods(uintptr_t base, uint32_t mask);` | Gives the menu's 3D weapon preview the fitted-mod mask `mask` and rebuilds the preview gun (unless a helper switch turns it off). |
| `int u3h_show(uintptr_t base, void *s, uint32_t page, int silent);` | Opens menu page `page` through the state object's show-page function (s + 648; it does not test it for null). Result not needed. |
| `int u3x_menu_back(uintptr_t base, uint8_t *m, int silent);` | "Back" on screen menu `m`; does nothing for a null `m`. Result not needed. |
| `void u3x_menu_close(uintptr_t base, uint8_t *m);` | Closes screen menu `m`; does nothing for a null `m`. |

**Queries** (they change nothing; the number of calls is free):

| Declaration | Outcome |
|---|---|
| `uint8_t *u3x_coop_weapon(void *s, uint32_t i);` | Weapon record `i` of the co-op weapon table (4.3), or null when the table is missing or `i` is not below its weapon count (unsigned). |
| `int32_t u3x_coop_weapon_count(void *s);` | The co-op weapon table's weapon count as s32; 0 when the table is missing. |
| `uint8_t *u3x_weapon_def(void *s, uint32_t id);` | The game's definition record of weapon id `id`, or null. A definition holds the text id of the weapon's name as u32 at +4. |
| `uint32_t u3x_mod_icon(void *s, uint32_t bit);` | The UI icon id of mod bit `bit`; 0 when there is none. |
| `int u3x_unlock_status(uintptr_t base, void *s, uint32_t user, uint32_t id, uint32_t mod);` | Unlock state of mod `mod` of item `id` for local user `user`: 0 = owned, 1 = buyable, 2 or 3 = locked (two kinds of lock); other values are possible and mean "none of these". |
| `uint32_t u3x_unlock_icon(int status);` | The UI icon id for unlock state 1, 2 or 3; 0 for any other state. |
| `int32_t u3x_spoiler_rows(uintptr_t base);` | How many classes the current round offers (the hunter list's row count); 0 when the round or its class list is unavailable. |
| `int u3x_spoiler_can_pick(uintptr_t base, void *s, uint8_t *p);` | 1 when net player `p` (never null) is on the hunter team of a co-op game, is not alive, has waited out its respawn delay, and is neither leaving nor waiting on a respawn request; else 0. |
| `int u3h_sym_ready(uintptr_t base, void *s, uint32_t id);` | Non-zero once the script module containing script symbol `id` is loaded. |
| `const char *u3h_text(uintptr_t base, void *s, uint32_t id);` | The game's localized text for text id `id`; never null; stays valid. |
| `uint32_t u3h_crc_sid(const char *name);` | The string id of a name (CRC-32, polynomial 0x04c11db7, most significant bit first, start value 0, no final xor). Pure. |
| `uint8_t *u3h_ext(void);` | The helper's extension state block (from CONVENTIONS.h; fields in 4.6). |

**Kept internals of this file** (already declared earlier in `u3x_fixes.cpp`; use them by these qualified names and
do not declare or define them in `part.cpp`. They are not in CONVENTIONS.h: for a standalone compile of your part,
put stand-ins with exactly these names and types in a separate test file that is included before the part; the
real ones come with the file the part is appended to):

| Name | Outcome |
|---|---|
| `uint8_t *r2_G25::g25b::round_classes(uintptr_t base)` | Pointer to the current round's class-id list (4.5); null when the round or its list is missing, or when the game function it uses fails its code check (that check is built in). |
| `bool r2_G25::g25b::code_is(uintptr_t code, const uint8_t *expected)` | True when the 12 code bytes at address `code` equal the 12 bytes at `expected`. Pure. |
| `const uint8_t r2_G25::g25b::code_game_source[12]`, `const uint8_t r2_G25::g25b::code_menu_input[12]` | 12-byte reference patterns for the starts of game functions image 0x76b0f0 and image 0x658050 (the safety check before calling them). |

**Natives** of the state object: native k is the function pointer at s + 768 + 8·k; any of them may be null.

| k | Call | Outcome |
|---|---|---|
| 37 | (image 0x17f3068, u32 user, u32 weapon id) → u64 | the weapon has something newly available: low 8 bits non-zero. Query. |
| 36 | (image 0x17f3068, u32 user, u32 weapon id, u32 mod bit) → u64 | that mod is newly available: low 8 bits non-zero. Query. |
| 32 | (image 0x17f3068, u32 user, u32 weapon id, u32 mod bit), no result | marks that mod as seen. Has an effect. |
| 26 | (u32 weapon id, u32 mod bit) → pointer | the text that says how that mod is unlocked or what it costs. Query. |
| 13 | (u32 symbol id) → pointer | the data of a script symbol, or null. Query. |

**Game functions** (called as `game_call` at image offset):

| Image | Call | Outcome |
|---|---|---|
| 0xd47570 | (s32 mod bit) → u32 | text id of a mod's description. Pure. |
| 0xd47450 | (s32 mod bit) → u32 | text id of a mod's name. Pure. |
| 0x76b0f0 | (int32_t *request), no result | the game's built-in handler for this list; it fills in the page heading. Has an effect. Call it only when `code_is(base + 0x76b0f0, code_game_source)` is true. |
| 0x658050 | (pointer menu, int 1, int 0) → int | which menu button fired during the current frame; only the low 32 bits count. Call it only when `code_is(base + 0x658050, code_menu_input)` is true, at most once per request. |
| 0x5b3e40 | (pointer image 0x17bba90, int 0, int 0, int 1), no result | refreshes the menu scene's weapon preview to the weapon at image 0x17d9998. Has an effect. |

## 4. Records and layouts

### 4.1 The state object `s`

| Offset | Type | Meaning |
|---|---|---|
| 0x3900 | s32 | weapon list cursor row (shared by all users) |
| 768 + 8·k | pointer | native k (section 3) |
| 760 | u64 | image base; the weapon list and the mods list store `base` here (6.2, 6.3) |
| 648 | pointer | the show-page function (only tested for null, 6.2) |

### 4.2 A list request `ev`

| Field | Meaning |
|---|---|
| pointer at byte 0x98 | the source descriptor (may be null); source tag = its u32 at +0x1c |
| pointer at byte 0x40 | the text answer ("text answer = T" stores T here) |
| word 0x20, word 0x1f | cell height and cell width, float bit patterns (weapon list, operation 12) |
| word 0x19, word 0x18 | column and row of a grid cell image (hunter list, operation 0xe) |
| word 0x17 | the clicked row (operation 0x16); the row asked (hunter list, operation 0x15) |
| word 0x15 | the text slot asked (operation 2) |
| word 0x14 | the image slot asked (operation 4) |
| word 0xd | a flag (hunter list, operation 0x17) |
| words 2 .. 12 | image answer (written only through the answer functions of section 3) |
| word 1 | the row (in); the numeric answer (out) |
| word 0 | the operation |

Source tags: hunter class list 0x4c414ebf; mods list 0x4c414ea7; weapon list 0x4c414ea6.

### 4.3 Co-op weapon record (from `u3x_coop_weapon`)

| Offset | Type | Meaning |
|---|---|---|
| 0x10 | u32 | number of mod rows (n) |
| 8 | pointer | the mod rows, 0x14 bytes each; may be null. The u32 at +0 of a mod row is its mod bit |
| 0 | u32 | weapon id |

The weapon list's row r is weapon index r. The script symbols the two co-op lists depend on are 0x556e3fb5 (the
co-op weapon table) and 0x61d589d9 (the weapon definitions).

### 4.4 Profile object and image fields of the co-op lists

| Where | Type | Meaning |
|---|---|---|
| profile + 0x1534 + weapon index | u8 | fitted-mod mask of that co-op weapon: bit k set = mod row k fitted |
| image 0x1b6ae68 | s32 | mods list cursor row |
| image 0x17dd610 | pointer | array of per-user profile objects (stride 0x7b00); may be null |
| image 0x17d9998 | s32 (stored) / u32 (read) | co-op weapon index the mods list works on (set by the weapon list click) |
| image 0x17bf714 | u32 | the menu user, when the byte at image 0x17bde75 is 0 |
| image 0x17bde75 | u8 | menu user is 1 whenever this byte is set |
| image 0x17bba90 | object | menu scene object, passed to 0x5b3e40 |
| image 0x17f3068 | object | unlock manager (first argument of natives 32, 36, 37) |

### 4.5 Hunter class list data

**Class table**: `native 13(0x2b6127a0)`: count (s32, +0) and the class records (pointer, +8), 0x28 bytes each (the
pointer may be null). A class record: u32 class id at +0; u32 text id of its name at +4; u32 at +0x1c = its level,
which is also its price in kickback points.

**Round class ids** (`round_classes`): count (s32, +0; = number of rows) and a pointer (+8) to that
many u32 class ids. Row r stands for the class whose id is entry r of that array.

| Where | Type | Meaning |
|---|---|---|
| image 0x17d79f0 + 0x30·u | u32 | kickback balance of local user u |
| image 0x17cb060 + 0x370 + 8·u | pointer | net player record of local user u (may be null) |
| image 0x17c23a0 | u32 | menu owner: local user number in bits 0..1 |
| image 0x16e3188 | pointer | the menu object on screen 0 (may be null) |

Net player record fields written by the pick: s32 at +0x608 = position of the picked class in the class table; u8
at +0x60c = 1 (a class has been picked).

### 4.6 Helper state block (from `u3h_ext()`)

| Offset | Type | Meaning |
|---|---|---|
| 0x190 + u | u8 | "no pick" switch of local user u (non-zero = on) |
| 0x180 + 4·u | s32 | selected row of the hunter list of local user u |
| 0x124 | u32 | position (in the class table) of the class picked last |
| 0x120 | u32 | number of picks made (wrapping) |
| 0x11c | u32 | number of hunter-list requests past the gate (wrapping) |

## 5. Ids and texts

- Script symbol of the class table: 0x2b6127a0.
- Page ids: 0xba7ae3b4 the co-op mods page; 0xf3026799 the page opened on button result 7 of the hunter list.
- Weapon list image slots: 0xbb36238e badge; 0x5454b726 second fitted mod; 0x5095aa91 first fitted mod; 0 weapon
  image. Text slot: 0 weapon name.
- Mods list text slots: 0x5d822913 weapon name; 8 cash line; 3 description; 1 unlock text; 0 mod name. Image slots:
  0 state picture; 0xf5a294f3 mod icon.
- Hunter list: 0xee5350e3 names the balance cell (as text slot: the balance text; as image slot: the balance icon); text slot 0 is the
  class name.
- Icons given by name (icon id = `u3h_crc_sid(name)`; the ids are listed in 8.4):
  - owned-and-fitted check: "general/net/menu-icons/icon-check";
  - balance icon: "general/net/hunter-medals/hunter-medal-blank";
  - class level icon of level L (0 ≤ L ≤ 10): "general/net/hunter-medals/hunter-medal-" followed by L in decimal
    without leading zeros ("…-medal-0" … "…-medal-10"). There is no icon above level 10.
- Balance text: "x" followed by the balance in plain decimal (no separators, no leading zeros, "0" for zero).
- Cell size of the weapon list: width 256.0 (pattern 0x43800000), height 128.0 (pattern 0x43000000).

## 6. Rules

### 6.1 Shared definitions

- **Menu user** (co-op lists only): 1 when the byte at image 0x17bde75 is non-zero, otherwise the u32 at image
  0x17bf714. **User** = menu user AND 3 (the value passed to natives, `u3x_unlock_status` and the sound).
- **Profile**: none when the menu user (whole value) is 4 or more, or the pointer at image 0x17dd610 is null;
  otherwise that pointer + 0x7b00·menu user. (So menu user 5 has no profile, but user = 1.)
- **Weapon of a row**: `u3x_coop_weapon(s, row as u32)`; a negative row has none.
- **Text answer = T**: T is stored as the request's text pointer (byte 0x40), as given, null included.
- **Mask of weapon index w**: the u8 at profile + 0x1534 + w (only when there is a profile).

### 6.2 `u3x_coop_weapon_source`

Entry (the first row that matches decides):

| Situation | Result | Effects |
|---|---|---|
| descriptor null or tag ≠ 0x4c414ea6 | 0 | none; `u3h_gate_closed` not called |
| gate closed | 1 | only the gate's own; s + 760 unchanged |
| symbol 0x61d589d9 or 0x556e3fb5 not ready | 1 | s + 760 = base; operation 6 sets word 1 = −1; nothing else |
| both ready | 1 | s + 760 = base; the operation below (unlisted operations: nothing) |

Operations (row = word 1):

| Op | Outcome |
|---|---|
| 0x16 | the click, below |
| 0x11 | word 1 = 4 |
| 12 | when bit 5 (0x20) of `ext_ea()[0]` is set: nothing. When it is clear: word 0x20 = 0x43000000 and word 0x1f = 0x43800000 |
| 10 | s32 at s + 0x3900 = row (any value, unchecked) |
| 6 | word 1 = `u3x_coop_weapon_count(s)` − 1 (32-bit wrapping) |
| 5 | word 1 = s32 at s + 0x3900 |
| 4 | by image slot (word 0x14), below |
| 2 | text slot (word 0x15) 0 only: when the row has a weapon and `u3x_weapon_def` of its id is not null, text answer = `u3h_text` of the definition's name id. Any other text slot, no weapon or no definition: nothing |

Image slots of operation 4 (any other slot: nothing):

- **0xbb36238e**: badge (`u3h_lock_overlay`) when the row has a weapon, native 37 is not null and native 37(image
  0x17f3068, user, weapon id) has a non-zero low byte; otherwise nothing.
- **0x5454b726 / 0x5095aa91**: the fitted mods of the row are the mod rows k with k < min(n, 8) whose bit k is set in
  the row's mask; they are taken in increasing k. Slot 0x5095aa91 shows the first of them, slot 0x5454b726 the
  second: icon answer `u3x_mod_icon(s, mod bit of that mod row)`. Here the mask is the u8 at profile + 0x1534 + row
  (row used as a signed offset). Nothing when fewer fitted mods exist than the slot needs, when the weapon's mod
  rows pointer is null, when the row has no weapon, when the mask is 0, or when there is no profile.
- **0**: when the row has a weapon, `u3h_j11_rowimg(ev, weapon id)`; otherwise nothing.

The click (operation 0x16), with c = word 0x17: the s32 at image 0x17d9998 = c (unchecked); game function 0x5b3e40
is called (section 3); the s32 at image 0x1b6ae68 = 0; and, only when the pointer at s + 648 is not null,
`u3h_show(base, s, 0xba7ae3b4, 0)`.

**Required order of the click** (the game function may read both fields): when 0x5b3e40 runs, image 0x17d9998
already holds c and image 0x1b6ae68 still holds its earlier value; when `u3h_show` runs, both stores are done.

### 6.3 `u3x_coop_mods`

Entry (the first row that matches decides; w = the u32 at image 0x17d9998, W = `u3x_coop_weapon(s, w)`):

| Situation | Result | Effects |
|---|---|---|
| descriptor null or tag ≠ 0x4c414ea7 | 0 | none; `u3h_gate_closed` not called |
| gate closed | 1 | only the gate's own; s + 760 unchanged |
| symbol 0x61d589d9 or 0x556e3fb5 not ready | 1 | s + 760 = base; operation 6 sets word 1 = −1; nothing else |
| both ready, W null | 1 | s + 760 = base; operation 6 sets word 1 = −1; nothing else (no sound either) |
| both ready, W found | 1 | s + 760 = base; the operation below (unlisted operations: nothing) |

With W found: weapon = its id, n = its mod row count (u32), mods = its mod rows pointer. **Row r exists** when r < n as
unsigned, r ≥ 0 as s32, and mods is not null. **Bit of row r** = the u32 at mods + 0x14·r when row r exists, else
0. "Unlock state of b" = `u3x_unlock_status(base, s, user, weapon, b)`. "The mask" = mask of weapon index w (6.1).
Below, row = word 1 and bit = bit of that row; a row that exists but holds the mod bit value 0 counts as "bit 0".

| Op | Outcome |
|---|---|
| 0x16 | `u3h_coop_mod_sound(base, s, user, weapon, mods, n, word 0x17)` always; then the toggle, below |
| 10 | s32 at image 0x1b6ae68 = row (unchecked) |
| 9 | two independent effects (either order): with S = the s32 at image 0x1b6ae68, when row S exists and native 32 is not null, native 32(image 0x17f3068, user, weapon, bit of row S); and, when there is a profile, `u3h_preview_mods(base, the mask)` |
| 6 | word 1 = n − 1 (32-bit wrapping: n = 0 gives −1) |
| 5 | word 1 = s32 at image 0x1b6ae68 |
| 4 | the picture, below |
| 2 | the text, below |

Texts of operation 2, by text slot (word 0x15); any other slot: nothing.

| Slot | Text answer |
|---|---|
| 0x5d822913 | `u3h_text` of the name id of `u3x_weapon_def(s, weapon)` when that is not null, for any row (bit 0 included); otherwise nothing |
| 8 | `u3x_money_text(base, s, ev)` (it sets the text answer itself) when bit ≠ 0 and the unlock state of bit is 1 or 2; otherwise nothing |
| 3 | when bit ≠ 0: `u3h_text` of game function 0xd47570(bit) |
| 1 | when bit ≠ 0, the unlock state of bit ≠ 0 and native 26 is not null: the pointer native 26(weapon, bit) returns (null included); otherwise nothing |
| 0 | when bit ≠ 0: `u3h_text` of game function 0xd47450(bit) |

Pictures of operation 4: nothing at all when bit = 0. Otherwise by image slot (word 0x14); any other slot: nothing.

- **0 (state picture)**: the first matching line of this table decides.

| Condition | Answer |
|---|---|
| native 36 not null and native 36(image 0x17f3068, user, weapon, bit) has a non-zero low byte | badge (`u3h_lock_overlay`) |
| unlock state of bit is 1, 2 or 3 | icon answer `u3x_unlock_icon(status)` |
| status 0, there is a profile, and bit number (row mod 32) of the mask is set | icon answer: the check icon (section 5) |
| anything else (status 0 without that mask bit, or a status outside 0..3) | nothing |

  As the mask is 8 bits wide, rows 8..31 (and 40..63, …) never get the check, while rows 32..39 test bits 0..7.
- **0xf5a294f3**: icon answer `u3x_mod_icon(s, bit)`.

The toggle (second part of operation 0x16), with c = word 0x17: only when there is a profile and row c exists.
When the unlock state of the bit of row c is 0 (a bit value of 0 is asked like any other), bit number (c mod 8) of the
mask is inverted (the profile byte is rewritten). Then, whatever the status, `u3h_preview_mods(base, the mask as it
now is)`. No profile or row c missing: no change and no preview. The profile is not saved, nothing is bought.

**Required order of operation 0x16**: the sound call comes before the mask change and before the preview call.

### 6.4 `u3x_spoiler_entry`

The result is the first class record, in class table order, whose class id equals the round's class id of `row`; on
that success `*index` = that record's position in the class table (when `index` is not null). The result is null,
and `*index` is left untouched, when any of these holds:

- no record has that id (a count ≤ 0 or a null class records pointer means no records);
- `row` is negative, or not below the round list's s32 count;
- `round_classes(base)` is null;
- the class table (native 13(0x2b6127a0)) is null;
- native 13 is null.

### 6.5 `u3x_spoiler_list`

u = the u32 at image 0x17c23a0 AND 3. "Balance" = the u32 at image 0x17d79f0 + 0x30·u. "Selected row" = state
block s32 at 0x180 + 4·u. "Switch" = state block u8 at 0x190 + u. "Class of r" = `u3x_spoiler_entry(base, s, r,
null)`.

Entry (the first row that matches decides):

| Situation | Result | Effects |
|---|---|---|
| descriptor null or tag ≠ 0x4c414ebf | 0 | none; `u3h_gate_closed` not called |
| gate closed | 1 | only the gate's own; request counter (state block 0x11c) unchanged |
| operation 1 | 1 | request counter + 1; game function 0x76b0f0(ev) when its code check passes (also when symbol 0x2b6127a0 is not ready) |
| other operation, symbol 0x2b6127a0 not ready | 1 | request counter + 1; nothing else |
| other operation, symbol ready | 1 | request counter + 1; the operation below (unlisted operations: nothing) |

This list does not touch s + 760.

| Op | Outcome |
|---|---|
| 0x18 | word 1 = 1 |
| 0x17 | when word 0xd ≠ 0: selected row = 0; otherwise nothing |
| 0x16 | the pick, below |
| 0x15 | word 1 = 0 when the switch is non-zero (the row is not looked at). Otherwise word 1 = 1 when the class of word 0x17 exists and its price (u32 at +0x1c) ≤ balance (unsigned), else 0 |
| 0x11 | word 1 = 3 |
| 0xe | only when word 0x19 = 2: when the class of word 0x18 exists and its level (u32 at +0x1c) ≤ 10, icon answer = the class level icon of that level; otherwise nothing |
| 10 | selected row = word 1 (unchecked) |
| 9 | button handling, below |
| 6 | word 1 = `u3x_spoiler_rows(base)` − 1 |
| 5 | word 1 = selected row |
| 4 | image slot 0xee5350e3: icon answer = the balance icon. Other slots: nothing |
| 2 | text slot 0xee5350e3: the balance text (section 5) is written into a helper buffer and the text answer points at it. Text slot 0: when the class of word 1 exists, text answer = `u3h_text` of its name id. Other slots: nothing |

The balance text buffer belongs to the helper (not to the request): it must still hold the text after the call
returns, until the next balance request rewrites it.

Button handling (operation 9): only when the pointer at image 0x16e3188 is not null and the code check of 0x658050
passes; then with r = the low 32 bits of game function 0x658050(menu, 1, 0):

| r | Effect |
|---|---|
| 0xc | the lowest bit of the switch byte is inverted (0 ↔ 1, 0x80 → 0x81, 0xff → 0xfe) |
| 7 | `u3h_show(base, s, 0xf3026799, 0)` |
| any other (0x107 included) | nothing |

The pick (operation 0x16), with c = word 0x17 and p = the net player record pointer of user u. A class is picked
only when all of these hold; otherwise nothing at all happens:

- `u3x_spoiler_can_pick(base, s, p)` is 1 (asked only with a non-null p);
- p is not null;
- the class of c exists and its price ≤ balance (unsigned).

The switch does not matter for the pick. On a pick:

- state block 0x124 = the class's position in the class table (not the row); state block 0x120 += 1;
- p + 0x608 (s32) = that same position; p + 0x60c (u8) = 1;
- `u3x_menu_back(base, m, 0)` and `u3x_menu_close(base, m)` with m = the pointer at image 0x16e3188, null or not.

The balance is not reduced.

**Required order of the pick**: the two record fields are written before the menu calls; `u3x_menu_back` comes
before `u3x_menu_close`.

## 7. Edge cases

| Input | Outcome |
|---|---|
| any source: descriptor pointer null | 0, nothing touched |
| weapon list, op 2, word 0x15 = 1 | nothing (no lookup) |
| weapon list, op 2/4, row −1 or row ≥ weapon count | nothing |
| weapon list, symbols ready but the co-op weapon table missing, op 6 | word 1 = −1 (count 0 − 1) |
| weapon list, op 10 with row −3 | s + 0x3900 = −3; op 5 then answers −3 |
| weapon list, click with c = 99 (no such weapon) | image 0x17d9998 = 99, preview call, selection 0, page shown; the mods list then finds no weapon (op 6 answers −1) |
| weapon list, click with s + 648 null | the stores and the 0x5b3e40 call still happen; no `u3h_show` |
| weapon list, badge slot, native 37 answers 0x100 | no badge (low byte 0); 0xffffff01 gives a badge |
| weapon list, fitted mod slots, menu user 5 | no profile: nothing; the badge slot still asks native 37 with user 1 |
| weapon list, fitted mod icon not in the UI texture table | request unchanged |
| mods list, chosen index −1 (read as 0xffffffff) | no weapon: op 6 answers −1, op 0x16 makes no sound |
| mods list, weapon with no mod rows (mods null, n = 0) | op 6 answers −1; op 0x16: sound call with n = 0, no toggle, no preview; weapon-name slot still answered when a definition exists |
| mods list, n = 0x80000000 | a large count, not negative: op 6 answers 0x7fffffff; rows 0 .. 0x7fffffff exist |
| mods list, row that exists but holds bit value 0 | ops 2 (slots 0, 1, 3, 8) and 4: nothing; op 0x16: the status of bit 0 is asked and, when 0, mask bit (row mod 8) is inverted |
| mods list, op 0x16 with no profile, or row c missing | sound call only |
| mods list, op 9 with no profile | no preview; the seen call is still made when its conditions hold |
| mods list, op 9 with selection −1 or ≥ n | preview only |
| mods list, slot 1 with native 26 null | nothing |
| mods list, slot 1, native 26 returns null | text answer = null (stored as given) |
| mods list, slot 8 with bit 0 | nothing; the status is not needed |
| `u3x_spoiler_entry`, duplicate ids in the class table | the first position wins |
| hunter list, op 1 with the code check failing | 1; the counter still counts; no call |
| hunter list, op 0xe with level 11 or 0xffffffff | nothing |
| hunter list, op 9 with menu pointer null | nothing; 0x658050 not called |
| hunter list, op 0x16 with menu pointer null | the record is written and both menu calls are made with null |
| hunter list, op 0x16 while the switch is set | picked all the same when the conditions hold |

## 8. Examples

Worked out with stand-ins for everything in section 3.

### 8.1 Weapon list

Data: three co-op weapons. Index 0: id 0x101, 4 mod rows with bits 0x4, 0x8, 0x10, 0x20. Index 1: id 0x202, 40 mod
rows, row k holding bit 1 << (k mod 13). Index 2: id 0x303, mods null, n = 0. Definitions exist for 0x101 (name
id 0x7001) and 0x202 (name id 0x7002), not for 0x303. `u3x_mod_icon` of bit 1 << k is 0x1c000 + k. Menu user 0.

| Request | Outcome |
|---|---|
| op 2, slot 0, rows 0 / 1 / 2 / 3 / −1 | text 0x7001 / text 0x7002 / nothing / nothing / nothing |
| op 4, slot 0, row 0 / 2 / 3 | `u3h_j11_rowimg(ev, 0x101)` / `(ev, 0x303)` / nothing |
| op 4, slot 0xbb36238e, row 1, native 37 answers 0 / 1 / 0x100 / 0xffffff01 | nothing / badge / nothing / badge |
| op 4, row 0, mask 0x01: slot 0x5095aa91 / 0x5454b726 | icon 0x1c002 / nothing |
| op 4, row 0, mask 0x06 | first 0x1c003, second 0x1c004 |
| op 4, row 0, mask 0x10 (bit beyond the 4 mod rows) | nothing on both slots |
| op 4, row 0, mask 0xff | first 0x1c002, second 0x1c003 |
| op 4, row 1, mask 0x80 | first 0x1c007 (mod row 7), second nothing |
| op 4, row 1, mask 0x81 | first 0x1c000, second 0x1c007 |
| op 4, row 1, mask 0x0c | first 0x1c002, second 0x1c003 |
| op 4, row 2 (mods null), mask 0x03 | nothing on both slots |
| op 4, row 3 (no weapon), mask byte 0x01 | nothing on both slots |
| op 4, row 0, flag byte 0x17bde75 set, mask of profile 1 = 0x02 | first 0x1c003 |
| op 6 | word 1 = 2 |
| op 12, bit 5 of ea[0] clear / set | words 0x1f, 0x20 = 0x43800000, 0x43000000 / untouched |
| op 0x11 | word 1 = 4 |
| op 0x16, word 0x17 = 1, mods selection 5 before | 0x5b3e40 sees chosen 1 and selection 5; then `u3h_show(0xba7ae3b4, 0)` sees chosen 1 and selection 0 |

### 8.2 Mods list

Chosen index 0 (weapon 0x101, bits 0x4, 0x8, 0x10, 0x20). Status: bit 0x4 → 0, 0x8 → 1, 0x10 → 2, 0x20 → 3. In
the stubs game function 0xd47450 returns 0x4e000000 | bit and 0xd47570 returns 0x4d000000 | bit; native 26 returns
a text "UNLOCK(weapon, bit)"; `u3x_unlock_icon(s)` returns 0xacc00000 + s. Mask byte 0x01 unless said otherwise.

| Request | Outcome |
|---|---|
| op 2, row 0: slots 0 / 3 / 1 / 8 / 0x5d822913 | text 0x4e000004 / text 0x4d000004 / nothing (status 0) / nothing / text 0x7001 |
| op 2, row 1: slots 1 / 8 | "UNLOCK(101,8)" / cash line (cash 1234567 gives label + "\|@Cff00ff00\|1,234,567") |
| op 2, row 2: slot 8 | cash line (status 2) |
| op 2, row 3: slot 8 | nothing (status 3) |
| op 2, rows 4 and −1: slots 0, 1, 3, 8 / 0x5d822913 | nothing / text 0x7001 |
| op 4, slot 0: rows 0 / 1 / 2 / 3 / 4 | check 0x08208d0a / 0xacc00001 / 0xacc00002 / 0xacc00003 / nothing |
| op 4, slot 0xf5a294f3: rows 0 / 1 / 3 / 4 | icon 0x1c002 / 0x1c003 / 0x1c005 / nothing |
| op 4, slot 0, row 1, native 36 answers 1 / 0x100 | badge / 0xacc00001 |
| op 4, slot 0, row 1, status 7 | nothing |
| op 6 | word 1 = 3 |
| op 9, selection 2 / −1 / 4 | preview(0x01) and seen(user 0, 0x101, 0x10) / preview(0x01) only / preview(0x01) only |
| op 9, menu user 4 (no profile), selection 0 | seen(user 0, 0x101, 0x4) only |
| op 9, menu user 5, selection 1 | seen(user 1, 0x101, 0x8) only |
| op 0x16, mask 0x00, clicks 0, 0, 1, 3, 4, −1 in turn | mask 0x01 then 0x00 (preview after each, sound "accept"); click 1 (status 1): mask stays, preview(0x00); click 3 (status 3): mask stays, refuse sound, preview(0x00); clicks 4 and −1: sound call only |

Weapon index 1 (40 mod rows, all status 0):

| Request | Outcome |
|---|---|
| op 0x16, mask 0x00, clicks 9, 9, 33, 39 in turn | mask 0x02, 0x00, 0x02, 0x82; preview with each new mask |
| op 4, slot 0, mask 0x02: rows 1 / 9 / 33 / 34 | check / nothing / check / nothing |
| op 6 | word 1 = 39 |

### 8.3 Hunter class list

Class table: positions 0..3 with ids 0xc0, 0xc1, 0xc2, 0xc3, name ids 0x9000..0x9003, levels 0, 5, 10, 11. Round
list: count 3, ids 0xc2, 0xc0, 0xc9. User 2 (image 0x17c23a0 = 6).

| Call | Outcome |
|---|---|
| `u3x_spoiler_entry` row 0 / 1 / 2 / 3 / −1 | position 2 / position 0 / null / null / null (`*index` untouched on null) |
| entry with native 13 null, class table null, class records null, or round list null | null |
| entry with ids 0xc2 at positions 2 and 3 | position 2 |
| op 2 slot 0, rows 0 / 1 / 2 | text 0x9002 / text 0x9000 / nothing |
| op 2 slot 0xee5350e3, balance 0 / 7 / 1234567 / 4294967295 | "x0" / "x7" / "x1234567" / "x4294967295" |
| op 4 slot 0xee5350e3 | icon 0xa879f3f8 |
| op 0xe, word 0x19 = 2, word 0x18 = 0 / 1 / 2; word 0x19 = 1 | icon 0xd19ebf6e (level 10) / 0x36190133 (level 0) / nothing / nothing |
| op 0x15, balance 9: rows 0 / 1 / 2 | 0 / 1 / 0 |
| op 0x15, balance 10 or 11: rows 0 / 1 / 2 | 1 / 1 / 0 |
| op 0x15 with the switch set, row 1 | 0 |
| op 9, button results 7, 0xc, 0xc, 3, 0x107 in turn (switch 0) | `u3h_show(0xf3026799, 0)`; switch 1; switch 0; nothing; nothing |
| op 10 row 2, then op 5 | 2 |
| op 0x17 with word 0xd = 0 / 1, then op 5 | 2 / 0 |
| op 6 (3 round classes) | 2 |
| op 0x16, balance 10, rows 0 / 1 / 2 | picked: +0x608 = 2, counter +1, last = 2, back + close / picked: +0x608 = 0, last = 0 / nothing |
| op 0x16, balance 9, row 0 | nothing |
| op 0x16, `u3x_spoiler_can_pick` = 0 | nothing |
| op 0x16, no player record | nothing |
| op 0x16, menu pointer null, switch set, row 1 | picked; `u3x_menu_back(null, 0)`, `u3x_menu_close(null)`; balance still 10 |
| op 1, table not ready / ready | 0x76b0f0(ev) called in both cases |
| op 6, table not ready | word 1 unchanged |

### 8.4 Icon ids (`u3h_crc_sid` of the names in section 5; the rule of section 3, checked against the C part's string id function)

| Name tail | Id |
|---|---|
| check icon | 0x08208d0a |
| balance icon ("blank") | 0xa879f3f8 |
| level 10 | 0xd19ebf6e |
| level 9 | 0x14d0f13c |
| level 8 | 0x1011ec8b |
| level 7 | 0x285e5136 |
| level 6 | 0x2c9f4c81 |
| level 5 | 0x21dc6a58 |
| level 4 | 0x251d77ef |
| level 3 | 0x3b5a27ea |
| level 2 | 0x3f9b3a5d |
| level 1 | 0x32d81c84 |
| level 0 | 0x36190133 |

## 9. Helper build constraints

- The part is appended to `u3x_fixes.cpp` and compiled freestanding: `--target=x86_64-unknown-elf -std=c++20 -O2
  -ffreestanding -fno-builtin -fPIC -fvisibility=hidden -mno-red-zone -mno-sse -fno-stack-protector -fno-exceptions
  -fno-rtti -fno-jump-tables -nostdlibinc`.
- Every function `U3X_FN` (section `.text.ext`, not inlined); entry points `extern "C"`.
- Exactly one writable static is needed: the balance text buffer (at least 12 bytes: "x", up to ten digits, NUL),
  declared with `U3X_BSS`. No other global or static variable.
- Every text (the icon names, the name stem, "x") in `U3X_RO` arrays; no string literals anywhere else. The icon
  ids may be computed from their names with `u3h_crc_sid`; no static tables of game values (single ids as constants
  are fine).
- No `float` / `double` (the cell size is written as bit patterns), no library calls (no `strlen`, `memcpy`,
  `snprintf`), no heap, no exceptions, no RTTI.
- Only the shared tools of `CONVENTIONS.h` and the functions of section 3.

## 10. Kept functions

These functions of the group stayed as they were (`../reimpl2/G25/part_a.cpp`, `part_b.cpp`). Section 3 says what
`u3x_coop_weapon`, `u3x_coop_weapon_count`, `u3x_weapon_def`, `u3x_mod_icon`, `u3x_money_text`, `u3x_spoiler_rows` and
`u3x_spoiler_can_pick` answer. One more:

`void u3x_k49_coopmod(uintptr_t base, void *s, uint32_t user, uint32_t weapon, uint8_t *mods, uint32_t n, int32_t row)`
plays the click sound of row `row` of the mods list; the sound follows the unlock status of that mod of the weapon
(`u3x_unlock_status`, `u3x_click_sound`). A row without a mod plays nothing.

`u3x_spoiler_can_pick` answers 1 only for a player of team 1 in a co-op game that is dead, neither leaves nor waits on
a respawn request, and has a respawn delay above zero that has passed on the local clock since the death.
