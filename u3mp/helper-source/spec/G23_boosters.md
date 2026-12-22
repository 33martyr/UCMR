# G23. Booster lists, booster row pictures, competitive weapon list

The code: `../reimpl2/G23/redone.cpp`, written from this text only. Section 14 describes the functions of the group
that stayed as they were.

Behaviour description. Rules are stated as outcomes; the code may have any shape (other
branches, other helper functions, other order of work) as long as every rule and example holds. Numbers prefixed 0x
are hexadecimal; "word n" of a request is the 32-bit word at byte offset 4·n; all values are little-endian. "Image
X" means the address `base + X`.

## 1. Purpose

The PS4 game kept the multiplayer boosters menu (one list per booster slot, plus the page that holds it), but the
source that should answer that list's requests is empty, and the source of the competitive weapon list cannot tell
the weapon statistics panel which weapon a row is. The helper answers both:

- **Boosters list** (`u3x_boosters_source`): titles, the texts of each row (name, level with its tier text, price or
  unlock text, cash, the three tier lines), the selected row, row count, refresh, value queries, cell size, the
  row picture (through the C part, which ends in `u3x_k46_op4`), and the click that puts a booster in its slot and
  saves the profile. It also answers the few requests of the boosters page itself.
- **Row pictures** (`u3x_booster_icons`, `u3x_k46_op4`): a booster's own icon, or the state picture of a row
  (equipped check, marker, unlock-state icon); `u3x_k46_op4` adds a level mark to an own-icon answer, which another
  helper function later uses to draw a level disc.
- **Competitive weapon list** (`u3x_comp_weapon_source`): for value queries it answers the row's weapon id and
  whether that weapon is locked; every other request is passed to the list source the game already has.

## 2. What the new code must provide

Four `extern "C"` functions, exported under these exact names and signatures:

| Function | Signature | Caller |
|---|---|---|
| boosters list source | `int u3x_boosters_source(uintptr_t base, int32_t *ev, void *s)` | the C part's chain of list sources, for every list request; 0 passes the request on to the next source |
| row picture | `void u3x_booster_icons(uintptr_t base, void *s, int32_t *ev, uint8_t *list, uint32_t slot, uint32_t user, int32_t loadout, uint8_t *profile)` | the C part (a one-line forwarder) and `u3x_k46_op4` |
| row picture with level mark | `int u3x_k46_op4(uintptr_t base, void *s, int32_t *ev, uint8_t *list, uint32_t slot, uint32_t user, int32_t loadout, uint8_t *profile, uint32_t *counters)` | the C part's `u3h_k46_op4`, which passes its own eight arguments and the address of its four-word counter array |
| weapon list source | `int u3x_comp_weapon_source(uintptr_t base, int32_t *ev, void *s)` | the same chain of list sources |

Parameters of the two picture functions: `list` a booster list (4.4); `slot` its slot number (0..3 in practice);
`user` a local user index 0..3; `loadout` the edited loadout (4.6); `profile` the menu user's profile object or
null; `counters` four u32 words of which this group uses only `counters[1]`.

Everything not in this table is internal and free in shape and name.

## 3. Existing project functions the new code may call

Declare the ones you use in your own `extern "C"` block. Do not reimplement them.

**C part exports:**

| Declaration | Meaning |
|---|---|
| `int u3h_gate_closed(uintptr_t base, int32_t *ev);` | 0 while multiplayer is active. Otherwise it answers the request itself (empty text) and returns non-zero. Has effects: call it exactly once per request that carries the source's own tag, never for other requests. |
| `int u3h_sym_ready(uintptr_t base, void *s, uint32_t id);` | non-zero when the script data holding symbol `id` is loaded. No side effect. |
| `void u3h_j05_inc(int i);` | adds 1 to diagnostic counter `i` of the C part. |
| `const char *u3h_text(uintptr_t base, void *s, uint32_t id);` | the localized text of a text id; never null. No side effect. |
| `int u3h_publish(uintptr_t base, void *s, uint8_t *profile);` | saves the given profile object (null allowed); the result is not used here. Has effects. |
| `int u3h_k46_op4(uintptr_t base, void *s, int32_t *ev, uint8_t *list, uint32_t slot, uint32_t user, int32_t loadout, uint8_t *profile);` | the C part's entry to `u3x_k46_op4` (adds the counter array). |
| `void u3h_k49_booster(uintptr_t base, void *s, uint8_t *list, uint32_t slot, uint32_t user, int32_t loadout, uint8_t *profile, int32_t row);` | plays the menu sound of a click on booster row `row`; it reads the slot words of 4.6 to choose the sound. Has effects. |
| `int32_t u3h_icon_index(uintptr_t base, uint32_t id);` | index of UI icon `id` in the game's UI texture table, or −1. No side effect. |
| `void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);` | when icon `id` is in the UI texture table: makes the request a plain icon answer (word 2 = 3, word 7 = `id`, words 4, 5, 6 = 0, word 8 = 1, word 9 = its index, word 10 = 0, word 11 = −1, word 12 = 0x3f800000). Otherwise leaves the request untouched. |
| `uint32_t u3h_crc_sid(const char *name);` | the string id of a name. Pure. |

**Other helper functions (stay as they are, same file):**

| Declaration | Contract |
|---|---|
| `uint8_t *u3x_booster_list(uintptr_t base, void *s);` | the booster list of the slot being edited (image 0x17d9990; values 4 and up mean slot 0), inside `s`; it also stores that slot number in the list's first byte. |
| `uint8_t *u3x_booster_def(uint8_t *list, int32_t index);` | the definition pointer of row `index`, or null when `index` < 0, `index` ≥ the list's count (signed), or the stored pointer is null. Pure. |
| `int u3x_booster_unlocked(void *s, uint32_t user, uint32_t id);` | returns 1 if item `id` is unlocked for `user`, 0 if not or when the natives it needs are null. It takes the image base from `s` + 760, so that field must hold the current `base` before it is called. No side effect. |
| `uint32_t u3x_menu_user(uintptr_t base);` | the menu user: 1 when the u8 at image 0x17bde75 is non-zero, else the whole u32 at image 0x17bf714 (not masked). Pure. |
| `void u3x_icon_answer(int32_t *ev, int32_t kind, int32_t a, int32_t b, int32_t c, int32_t index);` | image answer: word 2 = `kind`, words 4, 5, 10 = 0, words 6, 7, 8 = `a`, `b`, `c`, word 9 = `index`, word 11 = −1, word 12 = 0x3f800000. |
| `uint32_t u3x_unlock_icon(int status);` | the UI icon id for unlock state 1, 2 or 3; 0 for any other value. Pure. |
| `uint32_t u3x_booster_level_mark(int level);` | 0x2e4c0000 OR (the low 8 bits of `level`, a negative `level` counting as 0). Pure. |
| `int u3x_comp_weapon_answer(uint32_t query, uint32_t weapon, int locked, int32_t *answer);` | query 0xa1443de7: `*answer` = 1 if `locked` else 0, result 1. Query 0x1720a1ed: `*answer` = `weapon`, result 1. Other: result 0, `*answer` untouched. |
| `uint8_t *u3x_sym_table(void *s, uint32_t id);` | the data of script symbol `id`, or null. No side effect. |

Shared tools from `reimpl2/CONVENTIONS.h`: `rd<T>`, `at<T>`, `game_call<R>`, `ext_ea()`, `ext_eb()`, `U3X_FN`,
`U3X_RO`.

## 4. Records and layouts

### 4.1 The request `ev`

| Field | Type | Meaning |
|---|---|---|
| word 0 | s32 | operation (compare all 32 bits: 0x10002 is not operation 2) |
| word 1 | s32 | row (in); answer of operations 5, 6 and 0x11 of the list and 6 of the page (out) |
| word 2 | s32 | image answer kind (3 = plain icon); requests reach the sources with word 2 = 0 (the game zeroes them) |
| word 4 | u32 | in a plain icon answer: the level mark slot |
| word 7 | u32 | in a plain icon answer: the icon id |
| word 0xe | s32 | answer of value queries |
| word 0x13 | u32 | id of the value asked |
| word 0x14 | u32 | picture asked (operation 4): 0xf5a294f3 = the booster's own icon, 0 = the row's state picture |
| word 0x15 | u32 | text slot asked (operation 2) |
| word 0x17 | s32 | the clicked row (operation 0x16) |
| words 0x1f, 0x20 | u32 | cell size (operation 12), float bit patterns |
| word 0x24 | u32 | 0x89e96364 = the request is the boosters page's own, not its list's |
| byte 0x40 | pointer | the text answer (`const char *`) |
| byte 0x98 | pointer | the source descriptor; its u32 at +0x1c is the source tag |

Source tags: boosters list and page 0x4c414e43; competitive weapon list 0x4c414ea2.

### 4.2 The state object `s`

| Offset | Type | Meaning |
|---|---|---|
| 760 | u64 | the image base; see 6.2 and 9.1 for when the sources store `base` here |
| 768 + 8·k | pointer | "native k", a game function; any of them may be null |
| 0x2c80 | chars | the text buffer shared with other lists (251 bytes); composed texts stay valid until the next request |
| 0x3000 | 4 × 0x210 | the four booster lists (reached through `u3x_booster_list`) |
| 0x3840 + 4·u | s32 | the selected row of user u (u = 0..3) |
| 0x3850 | u32 | filled bits: bit n set = the list of slot n has been filled |

Natives used (call through the pointer; "U" = image 0x17f3068, the unlock manager):

| k | Called as | Result | Effects |
|---|---|---|---|
| 36 | `uint32_t (uintptr_t U, uint32_t user, uint32_t id, uint32_t 0)` | low 8 bits non-zero = show the marker picture | none |
| 35 | `int32_t (uintptr_t U, uint32_t user, void *entry)` | unlock state of an entry (all 32 bits) | none |
| 34 | `uint32_t (uint8_t *profile, int32_t item, int32_t loadout)` | the item worn in loadout slot `item` | none |
| 32 | `void (uintptr_t U, uint32_t user, uint32_t id, uint32_t 0)` | – | marks the item as seen |
| 31 | `const void *(uintptr_t missions, uint32_t id)`, missions = image 0x17da200 + 0x1018·user | non-null (all 64 bits) = a mission tier is open | none |
| 29 | `void (uint8_t *list, uint32_t coop)` | – | fills `list` for the slot in its first byte; `coop` = 1 for loadout 4, else 0 |
| 28 | `void (uint8_t *profile, int32_t item, uint32_t value, int32_t loadout)` | – | stores a loadout item |
| 27 | `uint32_t (uintptr_t netgame)`, netgame = image 0x17cb060 | low 8 bits non-zero = cash features on | none |
| 26 | `const char *(uint32_t id, uint32_t 0)` | the text telling how item `id` is unlocked (may be null) | none |
| 24 | `void *(uintptr_t U, int32_t id, int32_t mod)` | the unlock entry of an item (passed on as it is, also null) | none |
| 23 | `int32_t (uintptr_t P, uint32_t user, uint8_t *def)`, P = image 0x17c3b40 | the user's level of a booster: 0, 1, 2 ..., −1 = none | none |

How often the natives without effects are called (including zero times when the result is not needed) and in which
order is free. Natives 28, 29 and 32 must be called exactly as the rules say.

### 4.3 Booster definition (from `u3x_booster_def`)

| Offset | Type | Meaning |
|---|---|---|
| 0x28 | u32 | the booster's own UI icon id |
| 0x20 | s32 | price |
| 0x18 | pointer | the tiers, 0x10 bytes each (may be null); u32 at +0 of tier k = text id of its description, T(k) = `u3h_text` of that id |
| 0x10 | s32 | tier count |
| 0xc | s32 | home slot: 0..2 loadout slots, 3 = the paid slot |
| 8 | u32 | text id of the name |
| 4 | u32 | booster id |

### 4.4 Booster list

0x210 bytes: u8 at +0 = slot number; s32 at +0x208 = count; definition pointers from +8. Use
`u3x_booster_list` / `u3x_booster_def` to reach them.

### 4.5 Profiles

The pointer at image 0x17dd610 is an array of profile objects of 0x7b00 bytes, one per local user (may be null).
u32 at +0x74c of a profile object = cash.

### 4.6 Game data

| Image offset | Type | Meaning |
|---|---|---|
| 0x1b6a6b0 | u32 | weapon list: number of visible rows |
| 0x1b6a630 + r | u8 | weapon list: table entry number of visible row r |
| 0x17d9994 | u8 | non-zero: the weapon list uses symbol 0xe77d8fba, else 0xa94f33c0 |
| 0x17d9988 | s32 | the edited loadout; 4 = the co-op loadout |
| 0x17c3b48 + 4·n | u32 | slot word of booster slot n (n = 0..3): non-zero = the booster forced as worn in that slot |
| 0x17c3b40 + 4·p | u32 | paid booster word p, used for every user with (user AND 1) = p |

A weapon table (data of the symbol): pointer at +8 = entries of 0x28 bytes; u32 at +0 of an entry = weapon id.

Game function: image 0x766870, `void (int32_t *ev)`, the game's built-in source for the competitive weapon list.

## 5. Texts and ids

### 5.1 The helper's own texts (read-only helper data, `U3X_RO`)

Three colour escapes, 12 characters each (given outside a table because they contain "|"):

- RED = `|@Cffff0000|` : price above the cash.
- GREEN = `|@Cff7cce96|` : price within the cash.
- CASHCOL = `|@Cff00ff00|` : the cash line.

Other pieces: the empty text; one space; a line feed (one byte 0x0a); colon + space (`: `).

UI icon texture names (the code holds the names; icon ids are `u3h_crc_sid` of them):

| Name | Use | Id (for checking only) |
|---|---|---|
| `general/net/menu-icons/icon-check` | CHECK, the worn booster | 0x08208d0a |
| `general/net/boosters-0/default` | FALLBACK, when the own icon is not in the UI table | 0xd8b04236 |

### 5.2 Ids

- Booster data symbol (for `u3h_sym_ready`): 0x916e03b0.
- Text ids: 0xf917b294 title of slot 3, 0x73b984c2 title of slot 1, 0x77789975 title of slot 0; 0xadfc7da6 the
  word "Level" (LEVEL); 0x6ba044a1 price label; 0xba6d58f7 cash label; 0x2239ab55 the page's button prompt.
- Text slots (word 0x15): 0xb684d68b tier line 3; 0xadacdbf3 tier line 2; 0x80d4cc7b tier line 1; 8 cash; 4 price;
  3 level; 0 name.
- Value ids (word 0x13): 0x18567c73 mission tier open; 0x67a48eb9 level number; weapon list 0x1720a1ed weapon id,
  0xa1443de7 locked.
- Page button action id: 0x92f7fefa. Cell size pattern: 0x43000000.

## 6. Rules: `u3x_boosters_source`

### 6.1 Request classes

ea[k] means `ext_ea()[k]`, eb[k] means `ext_eb()[k]`; "bit n" of a word is the value 1 << n (bit 3 = 8).

Every request falls in exactly one class. "Tagged" = the descriptor pointer is not null and its tag is 0x4c414e43.
"Open" = tagged and `u3h_gate_closed(base, ev)` returned 0 (the gate is asked only for tagged requests).
"Ready" = `u3h_sym_ready(base, s, 0x916e03b0)` non-zero. "Page request" = word 0x24 is 0x89e96364 and bit 3 of
ea[0] is clear. "Early title" = a page request with operation 1 while bit 22 (0x400000) of eb[1] is clear.

| Class | Condition | Result | Effects |
|---|---|---|---|
| list | open, ready, not a page request | 1 | 6.2, then 6.4 |
| page | open, ready, page request, not early title | 1 | 6.2, then 6.3; ea[15] += 1 |
| not ready | open, not ready, not early title | 1 | `s`+760 = base; operation 1: `u3h_j05_inc(1)`; operation 6: word 1 = −1; nothing else (no list, no fill, text answer not set) |
| early title | open, early title (ready or not) | 1 | `u3h_j05_inc(0)`; text answer = the empty text; `s`+760 = base |
| gated | tagged, gate closed | 1 | none besides the gate call |
| foreign | not tagged | 0 | none |

(With bit 3 of ea[0] set, a request with word 0x24 = 0x89e96364 is a list request.)

### 6.2 Terms and the fill rule

Terms used by 6.3 to 6.8 (M = `u3x_menu_user(base)`). Each term is a definition: when and how often a term is read is
free; nothing requires computing them up front.

| Term | Value |
|---|---|
| own level (of a definition) | native 23(image 0x17c3b40, user, def), or −1 when native 23 is null |
| unlocked(id) | `u3x_booster_unlocked(s, user, id)` |
| selected | the s32 at `s` + 0x3840 + 4·user |
| def(r) | `u3x_booster_def(list, r)` |
| cash | u32 at profile + 0x74c, or 0 when profile is null |
| profile | null when the profile array pointer is null or M ≥ 4; else profiles + 0x7b00·M |
| loadout | s32 at image 0x17d9988 |
| user | M AND 3 |
| slot | the first byte of list |
| list | `u3x_booster_list(base, s)` |

Every page and list request, whatever its operation, has these outcomes:

- `s` + 760 holds `base` at the end of the request, and already before anything calls `u3x_booster_unlocked` in it.
- `list` is obtained at least once, so its first byte holds the slot number (4.4, `u3x_booster_list`).
- **Fill rule**, applied exactly once: when bit `slot` of the filled bits is clear and native 29 is not null, native
  29(list, loadout = 4 ? 1 : 0) is called and bit `slot` is set; with native 29 null nothing is called and the bit
  stays clear. The fill happens before anything reads the list in this request.

### 6.3 Page operations (anything not listed: nothing more)

| Operation | Effect |
|---|---|
| 1 | text answer = the empty text (only reachable with bit 22 of eb[1] set) |
| 2 | text slot 0: text answer = `u3h_text(base, s, 0x2239ab55)`; other text slots: nothing |
| 6 | word 1 = 0 when def(selected) exists, unlocked(its id), and own level < tier count − 1 compared as **unsigned** 32-bit values; otherwise word 1 = −1 |
| 11 | word 0xe = 8 |
| 19 | word 0xe = 0x92f7fefa |

### 6.4 List operations (anything not listed: nothing more)

| Operation | Effect |
|---|---|
| 0x17 | refresh (6.7) |
| 0x16 | first `u3h_k49_booster(base, s, list, slot, user, loadout, profile, word 0x17)`, called exactly once and before any store of the equip; then equip (6.8) |
| 0x11 | word 1 = 8 |
| 12 | when bit 5 (0x20) of ea[0] is clear: words 0x1f and 0x20 = 0x43000000; else nothing |
| 11 | value query (6.6) |
| 10 | when def(word 1) exists: selected = word 1; else selected unchanged |
| 9 | refresh (6.7) |
| 6 | word 1 = list count − 1 (32-bit) |
| 5 | word 1 = selected |
| 4 | `u3h_k46_op4(base, s, ev, list, slot, user, loadout, profile)`, once; its result is not used |
| 2 | row text (6.5) |
| 1 | slot 2: text answer = the empty text. Slots 0, 1, 3: text answer = `u3h_text` of that slot's title id (5.2) |

### 6.5 Row text (operation 2)

When def(word 1) is null, nothing happens (the text buffer keeps its content). Otherwise the first byte of the text
buffer becomes 0 whatever the text slot, and then by text slot (word 0x15); "buffer = ..." means the text is composed
in the buffer (6.9) and the text answer is the buffer's address:

| Text slot | Text answer |
|---|---|
| 0xb684d68b, 0xadacdbf3, 0x80d4cc7b (n = 2, 1, 0) | not set when n ≥ tier count (signed) or the tiers pointer is null. When tier count = 1 and n = 0: exactly the pointer T(0). Otherwise buffer = LEVEL text, space, n + 1, `: `, T(n) |
| 8 | buffer = cash label text, CASHCOL, cash with thousands commas |
| 4 | the price-slot table below |
| 3 | not set when the tiers pointer is null, own level ≥ tier count (signed) or own level < 0. Otherwise buffer = LEVEL text, space, own level + 1, line feed, T(own level) |
| 0 | exactly the pointer `u3h_text(base, s, name id)` |
| any other | not set |

Price slot (text slot 4), id = the booster id; exactly one row holds:

| Row | Condition | Text answer |
|---|---|---|
| 1 | unlocked(id), native 27 not null, the low 8 bits of native 27(image 0x17cb060) non-zero, and price ≥ 1 (signed) | buffer = price label text, RED when cash < price (unsigned) else GREEN, price with thousands commas |
| 2 | unlocked(id), and the conditions of row 1 do not all hold | the empty text |
| 3 | not unlocked(id), native 26 not null | exactly the pointer native 26(id, 0) returns, null included |
| 4 | not unlocked(id), native 26 null | the empty text |

### 6.6 Value query (operation 11)

Nothing when def(word 1) is null. By value id (word 0x13); any other id leaves word 0xe untouched:

| Value id | Word 0xe |
|---|---|
| 0x18567c73 | when native 31 is not null: 1 when native 31(image 0x17da200 + 0x1018·user, id) is non-null, else 0; with native 31 null untouched |
| 0x67a48eb9 | own level + 1, only when native 23 is not null and unlocked(id); else untouched |

### 6.7 Refresh (operations 9 and 0x17)

When native 29 is not null, native 29(list, loadout = 4 ? 1 : 0) runs once more (in addition to
any fill of 6.2) and bit `slot` is set. Afterwards, when def(selected) exists in the list as it is now and native 32
is not null: native 32(image 0x17f3068, user, its id, 0), once.

### 6.8 Equip (after the click sound of operation 0x16)

An equip happens when def(word 0x17) exists and unlocked(its id); otherwise nothing (beyond the sound). For an equip,
with h = the home slot (s32 at def + 0xc):

| h | Stores |
|---|---|
| 3 | slot word 3 (image 0x17c3b54) = 0; paid booster word of (user AND 1) = id |
| 0, 1, 2 | slot word h = 0; when profile and native 28 are not null: native 28(profile, h + 4, id, loadout), once |
| any other (negative, 4 and up) | none |

Every equip, whatever h is, ends with exactly one `u3h_publish(base, s, P)` after its stores, where P =
profiles + 0x7b00·user (user = M AND 3, so not null for M ≥ 4) when the profile array pointer is not null, else null.

### 6.9 Composed texts

A composed text is its pieces joined in the order given, limited to its first 250 characters and ended by a NUL. "With
thousands commas" = unsigned decimal with commas separating each three digits, starting from the last digit (`1,234,567`;
none below 1000). Other numbers are plain unsigned decimal.

## 7. Rules: `u3x_booster_icons`

Nothing when `u3x_booster_def(list, word 1)` is null. Otherwise, with id = the booster id, by picture (word 0x14):

**Own icon (0xf5a294f3).** ea[20] += 1. When the booster's own icon id is in the UI table (`u3h_icon_index` ≥ 0):
`u3h_set_icon(base, ev, own icon id)`; otherwise `u3h_set_icon(base, ev, FALLBACK)` (which answers nothing when
FALLBACK is missing too).

**State picture (0).** The worn booster W of `slot`: when slot word (`slot` AND 3) is non-zero, W is that word
(it overrides everything below). When it is zero, W depends on `slot`:

| `slot` | W |
|---|---|
| 4 and above | 0 |
| 3 | the paid booster word of (`user` AND 1) |
| 0, 1, 2 | native 34(`profile`, `slot` + 4, `loadout`); 0 when native 34 or `profile` is null |

Then exactly one of these outcomes, the first that applies in this priority (this order is observable):

| Priority | Condition | Outcome |
|---|---|---|
| first | W ≠ 0 and W = id | `u3h_set_icon(base, ev, CHECK)`; ea[21] += 1 (also when CHECK is missing from the UI table) |
| second | native 36 not null and the low 8 bits of native 36(image 0x17f3068, `user`, id, 0) non-zero | `u3x_icon_answer(ev, 0x2f, 0, 0, 0, −1)`; ea[22] += 1 |
| third | natives 24 and 35 not null, and I = `u3x_unlock_icon(S)` ≠ 0, where S = native 35(image 0x17f3068, `user`, native 24(image 0x17f3068, id, 0)) taken with all 32 bits (so 0x101 is not state 1) | `u3h_set_icon(base, ev, I)`; ea[23] += 1 (also when I is missing from the UI table) |
| none apply | | nothing |

**Any other picture:** nothing.

## 8. Rules: `u3x_k46_op4`

- Bit 5 (0x20) of ea[0] set: result 0, nothing else happens (no picture, no counters).
- Otherwise the result is 1, the picture rules of section 7 are applied to the request with these arguments, and then
  a level mark is added when all of these hold: `u3x_booster_def(list, word 1)` is not null; word 2 is 3 after the
  picture rules; word 0x14 is 0xf5a294f3; bit 12 (0x1000) of eb[1] is clear. Adding the mark has two outcomes, in
  any order:
  - `counters[1]` += 1;
  - word 4 = `u3x_booster_level_mark`(0) when native 23 is null or word 7 (as the picture rules left it) is
    FALLBACK's id; otherwise word 4 = `u3x_booster_level_mark`(native 23(image 0x17c3b40, `user`, def)), with def =
    `u3x_booster_def(list, word 1)`. The mark function treats a negative level as 0 (section 3).

No other counter word is touched.

## 9. Rules: `u3x_comp_weapon_source`

| Situation | Result | Effects |
|---|---|---|
"Tagged" = descriptor not null and tag 0x4c414ea2; the gate is asked once for every tagged request.

| Situation | Result | Effects |
|---|---|---|
| tagged, gate open, operation 11 | 1 | 9.1 |
| tagged, gate open, operation ≠ 11 | 1 | game function 0x766870(ev), once; nothing else (`s`+760 untouched) |
| tagged, `u3h_gate_closed` non-zero | 1 | none besides the gate call |
| not tagged | 0 | none |

### 9.1 Operation 11

- `s` + 760 = `base` (before the unlocked test).
- No answer when the table's entries pointer is null, when `u3x_sym_table(s, symbol of 4.6)` is null, or when the
  row (word 1, unsigned) is not below the visible row count.
- Otherwise weapon = the id of entry number (u8 at image 0x1b6a630 + row) of that table (the entry number is not
  checked against any count); user = `u3x_menu_user(base)` AND 3. By value id (word 0x13):

| Value id | Word 0xe | ea[114] |
|---|---|---|
| 0xa1443de7 | 1 when `u3x_booster_unlocked(s, user, weapon)` is 0, else 0 | += 1 |
| 0x1720a1ed | weapon | += 1 |
| any other | untouched | unchanged |

## 10. Diagnostic words (u32, wrapping)

| Word | Rule |
|---|---|
| ea[114] | 9.1 |
| ea[23], ea[22], ea[21], ea[20] | section 7 |
| ea[15] | +1 per page-class request (6.1) |
| `counters[1]` | section 8 |
| C counters through `u3h_j05_inc(0)` / `(1)` | 6.1 (early title / not ready with operation 1) |

Switch bits read: ea[0] bit 3, ea[0] bit 5, eb[1] bit 12, eb[1] bit 22.

## 11. Edge cases

| Situation | Outcome |
|---|---|
| boosters source, gate closed | result 1; `s`+760, lists, filled bits unchanged |
| boosters source, not ready, operation 5 | word 1 unchanged; no list first-byte write, no fill |
| menu user M = 5 | user 1; profile null (cash 0, no native 28, null profile to `u3h_k46_op4` / `u3h_k49_booster`); an equip publishes the profile object of user 1 |
| menu user M = 6, selected word of user 2 = 3, operation 5 | word 1 = 3 |
| slot number at image 0x17d9990 = 9 | slot 0 list (first byte set to 0) |
| native 29 null | the list is used as it is; filled bit stays clear |
| operation 6 on an empty list | word 1 = −1 |
| operation 10 with row −1, row = count, or a row whose stored pointer is null | selected unchanged |
| operation 9 with selected beyond the list | refill only, no native 32 |
| operation 2, row without definition | text buffer untouched, text answer not set |
| operation 2, any slot of a row with a definition | text buffer first byte 0, also when no answer is set |
| price slot, unlock test cannot ask (native 24 or 25 null) | treated as locked: native 26 text |
| native 25 answers 0x100 | locked |
| price ≤ 0, unlocked | the empty text |
| own level −1 / ≥ tier count, level slot | not set |
| tier count −1, every tier slot | not set |
| equip with h = −1 or 7 | no store; publish still happens |
| equip of a locked booster or of an invalid row | sound only; no store, no publish |
| operation 4 on a page request | nothing (page operations have no 4) |
| weapon list row = count or 0xffffffff | no answer, no ea[114]; `s`+760 = base |
| weapon list, native 25 null, locked query | word 0xe = 1 |
| picture of a row with no definition | nothing, no counter |
| state picture with `slot` 5 | slot word 1 decides; when 0, nothing is worn |
| state picture, unlock state 0, 4, 0x101 or −1 | nothing, ea[23] unchanged |
| own icon id equal to FALLBACK's id | mark level 0 |

## 12. Examples

Common set-up unless stated: menu user 0, cash 1000, user 0 profile present, slot 0, loadout 0. Definitions:

| Row | Id | Home | Tiers | Price | Own icon | Own level (native 23) | Unlocked |
|---|---|---|---|---|---|---|---|
| 0 | 0x11 | 0 | 3 | 1500 | 0xc0c0 | 1 | yes |
| 1 | 0x12 | 1 | 1 | 0 | 0xc1c1 | 0 | yes |
| 2 | 0x13 | 3 | 2 | 999 | 0xc2c2 | −1 | yes |
| 3 | 0x40000014 | 2 | 3 | 250 | 0xc3c3 | 0 | no |

Text stand-ins: LEVEL → `Level`, price label → `Cost `, cash label → `Cash `, prompt → `PROMPT`, tier k of row r →
`T`(0xa0 + 0x10·r + k in hex), native 26 → `HOW` + id in hex, any other id → `T` + id in hex.

### 12.1 Request classes and fill

| Request | Outcome |
|---|---|
| tag 0x1234 / descriptor null | result 0, no call |
| gate closed, op 6 | result 1, word 1 unchanged, `s`+760 = 0 |
| page op 1, ea[0] = 0, eb[1] = 0 | text answer empty; j05(0); no ready test needed, no fill; ea[15] unchanged |
| page op 1, eb[1] = 0x400000 | ready → fill, ea[15] = 1, text answer empty |
| page op 1, eb[1] = 0x400000, not ready | text answer not set; j05(1) |
| page op 1, ea[0] = 8 | list op 1: `T77789975` |
| list op 6 / op 5 / op 1, not ready | word 1 = −1 / word 1 unchanged / j05(1) |
| slot 2, loadout 4, op 6 | native 29(list 2, 1); filled bits 0x4; word 1 = 3. Same request again: no native 29 |
| loadout 3 | native 29(list, 0) |
| op 9, filled bit clear, selected 0 | native 29 twice, then native 32(U, 0, 0x11, 0) |
| op 0x17, filled bit set, selected 1, refill puts row 3's definition in row 1 | native 29 once, native 32 with id 0x40000014 |

### 12.2 List operations

| Request | Result |
|---|---|
| op 1, slot 0 / 1 / 2 / 3 | `T77789975` / `T73b984c2` / empty / `Tf917b294` |
| op 5, selected of user 0 = 2 | word 1 = 2 |
| op 5, u8 at 0x17bde75 = 1, selected of user 1 = 1 | word 1 = 1 |
| op 6, 4 rows / 0 rows | 3 / −1 |
| op 10 row 3 / row 4 / row −1 (selected was 1) | selected 3 / 1 / 1 |
| op 12 / op 12 with ea[0] = 0x20 | words 0x1f, 0x20 = 0x43000000 / untouched |
| op 0x11 | word 1 = 8 |
| op 0x10002, word 1 = 7 | word 1 stays 7 |

### 12.3 Value queries (word 0xe before = 0x777)

| Row | Value id | Word 0xe |
|---|---|---|
| 0 | 0x67a48eb9 | 2 |
| 1 | 0x67a48eb9 | 1 |
| 2 | 0x67a48eb9 | 0 |
| 3 (locked) | 0x67a48eb9 | 0x777 |
| 0, native 23 null | 0x67a48eb9 | 0x777 |
| 0, native 31 returns null | 0x18567c73 | 0 (native 31 asked with user 0's missions, id 0x11) |
| 0, menu user 3, native 31 returns 0x100000000 | 0x18567c73 | 1 (asked with user 3's missions) |
| 0, native 31 null | 0x18567c73 | 0x777 |
| 0 | 0x1234 | 0x777 |
| 9 | 0x67a48eb9 | 0x777 |

### 12.4 Page operation 6 (row 0 selected, id unlocked unless stated, word 1 before = 5)

| Own level | Tier count | Other | Word 1 |
|---|---|---|---|
| 0 | 3 | – | 0 |
| 1 | 3 | – | 0 |
| 2 | 3 | – | −1 |
| 3 | 3 | – | −1 |
| 0 | 1 | – | −1 |
| −1 | 3 | – | −1 |
| 0 | 0 | – | 0 |
| 5 | 0 | – | 0 |
| −1 | 0 | – | −1 |
| 0 | −2 | – | 0 |
| 0 | 3 | locked | −1 |
| any | 3 or 0 | native 23 null | −1 |
| – | – | selected row 9 | −1 |

Other page operations: op 2 slot 0 → `PROMPT`; op 2 slot 3 → not set; op 11 → word 0xe = 8; op 19 → word 0xe =
0x92f7fefa; op 5, op 4, op 0x16 → nothing (ea[15] still += 1).

### 12.5 Row texts (`\n` = line feed)

| Row, slot | Text answer |
|---|---|
| 0, 0 | `T100` (u3h_text pointer) |
| 0, 3 | `Level 2\nTa1` |
| 1, 3 | `Level 1\nTb0` |
| 2, 3 | not set (buffer first byte 0) |
| 0 with own level 2, 3 | `Level 3\nTa2` |
| 0 with own level 3, 3 | not set |
| 0, 3, native 23 null | not set |
| 0, 4 | `Cost ` + RED + `1,500` |
| 1, 4 (price 0) | empty |
| 2, 4 | `Cost ` + GREEN + `999` |
| 3, 4 (locked) | `HOW40000014` |
| 3, 4, native 26 returns null | null |
| 3, 4, native 26 null | empty |
| 0, 4, native 24 null | `HOW11` |
| 0, 8 | `Cash ` + CASHCOL + `1,000` |
| 0, 0x80d4cc7b / 0xadacdbf3 / 0xb684d68b | `Level 1: Ta0` / `Level 2: Ta1` / `Level 3: Ta2` |
| 1, 0x80d4cc7b (one tier) | `Tb0` (u3h_text pointer, buffer first byte 0) |
| 1, 0xadacdbf3 | not set |
| 2, 0xb684d68b (two tiers) | not set |
| 0, 0x80d4cc7b, native 23 null | `Level 1: Ta0` |
| 0, 5 | not set |
| 5, 0 | not set, buffer untouched |

Price / cash formatting (row 0 with the given price; cash 1000 unless stated):

| Price | Cash | Text |
|---|---|---|
| 1 | 1000 | `Cost ` + GREEN + `1` |
| 999 | 1000 | `Cost ` + GREEN + `999` |
| 1000 | 1000 | `Cost ` + GREEN + `1,000` |
| 1001 | 1000 | `Cost ` + RED + `1,001` |
| 1234567 | 1000 | `Cost ` + RED + `1,234,567` |
| 1500 | 1500 / 1499 | GREEN / RED + `1,500` |
| 1500 | menu user 5 (no profile) | `Cost ` + RED + `1,500` |
| 0, −5, −2147483648 | 1000 | empty |
| 1500, native 27 answers 0x100 or is null | 1000 | empty |

| Cash | Cash text |
|---|---|
| 0 (also: profile array null) | `Cash ` + CASHCOL + `0` |
| 7 / 999 | `…7` / `…999` |
| 1000 / 12345 / 1000000 | `…1,000` / `…12,345` / `…1,000,000` |
| 4294967295 | `…4,294,967,295` |
| menu user 1, cash 77 | `…77` |

Cut: with a 245-character LEVEL text, slot 3 of a level-2 booster gives 250 characters ending in ` 3\nTa`; tier
line 2 gives 250 characters ending in ` 2: T`.

### 12.6 Equip (op 0x16; slot words before 0xa0..0xa3, paid words 0xb0 / 0xb1, loadout 2)

| Row (h) | Menu user | Other | Sound export sees (slot word 3, paid 0, paid 1) | Stores after | Calls after the sound |
|---|---|---|---|---|---|
| 0 (0) | 0 | – | 0xa3, 0xb0, 0xb1 | slot word 0 = 0 | native 28(profile 0, 4, 0x11, 2); publish user 0 |
| 1 (1) | 0 | – | same | slot word 1 = 0 | native 28(profile 0, 5, 0x12, 2); publish user 0 |
| 2 (3) | 0 / 2 | – | same | slot word 3 = 0, paid 0 = 0x13 | publish user 0 / 2 |
| 2 (3) | 1 / 3 | – | same | slot word 3 = 0, paid 1 = 0x13 | publish user 1 / 3 |
| 2 (3) | 2 | u8 at 0x17bde75 = 1 | same | slot word 3 = 0, paid 1 = 0x13 | publish user 1 |
| 3 (2, locked) | 0 | – | same | none | none |
| 0 (0) | 5 | – | same, profile null | slot word 0 = 0 | publish user 1 (no native 28) |
| 2 (3) | 5 | – | same | slot word 3 = 0, paid 1 = 0x13 | publish user 1 |
| 0 (0) | 0 | native 28 null | same | slot word 0 = 0 | publish user 0 |
| 0 (0) | 0 | profile array null | same, profile null | slot word 0 = 0 | publish null |
| 7 (no row) | 0 | – | same | none | none |
| def with h = 7 or −1 | 0 | – | – | none | publish user 0 |

### 12.7 Row pictures (`u3x_booster_icons`, user 0, slot 0, row 0 = id 0x11, own icon 0xc0c0; UI index n)

| Picture, situation | Answer | Counter |
|---|---|---|
| own icon; 0xc0c0 in the table | plain icon 0xc0c0 | ea[20] |
| own icon; 0xc0c0 missing, FALLBACK present | plain icon 0xd8b04236 | ea[20] |
| own icon; both missing | none | ea[20] |
| own icon; row 9 | none | none |
| picture 7 | none | none |
| state; slot word 0 = 0x11 | CHECK | ea[21] |
| state; slot word 0 = 0x12, native 34 would give 0x11 | none (W = 0x12; natives 36, 35 answer nothing here) | none |
| state; slot word 0 = 0, native 34(profile, 4, loadout) = 0x11 | CHECK | ea[21] |
| state; `slot` 1, native 34(profile, 5, loadout) = 0x11 | CHECK | ea[21] |
| state; native 34 = 0x11 but CHECK missing from the table | none | ea[21] |
| state; native 34 null, or `profile` null (native 34 would give 0x11) | none (W = 0; natives 36, 35 answer nothing here) | none |
| state; `slot` 3, paid 0 = 0x11, `user` 0 or 2 | CHECK | ea[21] |
| state; `slot` 3, paid 0 = 0x11, `user` 1 (paid 1 = 0) | none (W = 0; natives 36, 35 answer nothing here) | none |
| state; `slot` 3, slot word 3 = 0x99, paid 0 = 0x11 | none (W = 0x99; natives 36, 35 answer nothing here) | none |
| state; nothing worn, native 36 answers 1 | kind 0x2f, words 6..8 = 0, word 9 = −1 | ea[22] |
| state; nothing worn, native 36 answers 0x100, state 1 icon missing | none | ea[23] |
| state; nothing worn, unlock state 1 / 2 / 3 | plain icon 0xc2bb8920 / 0x83817313 / 0x7bebc95f | ea[23] |
| state; nothing worn, unlock state 0 / 4 / 0x101 / −1 | none | none |
| state; nothing worn, native 35 null | none | none |
| state; `slot` 5, slot word 1 = 0, state 3 | plain icon 0x7bebc95f | ea[23] |
| state; `slot` 5, slot word 1 = 0x11 | CHECK | ea[21] |

### 12.8 `u3x_k46_op4` (own-icon picture of row 0 unless stated; 0xc0c0 in the table)

| Situation | Result | Word 4 | `counters[1]` |
|---|---|---|---|
| own level 0 / 1 / 2 / 3 | 1 | 0x2e4c0000 / 0x2e4c0001 / 0x2e4c0002 / 0x2e4c0003 | +1 |
| own level −1 / 255 / 256 / 511 | 1 | 0x2e4c0000 / 0x2e4c00ff / 0x2e4c0000 / 0x2e4c00ff | +1 |
| own icon missing, FALLBACK answered, level 2 | 1 | 0x2e4c0000 | +1 |
| own icon id = FALLBACK id, level 2 | 1 | 0x2e4c0000 | +1 |
| nothing answered | 1 | 0 | 0 |
| native 23 null | 1 | 0x2e4c0000 | +1 |
| eb[1] = 0x1000 | 1 | 0 (icon still answered) | 0 |
| ea[0] = 0x20 | 0 | 0, no answer, ea[20] unchanged | 0 |
| state picture answered CHECK | 1 | 0 | 0 |
| row 9 | 1 | 0 | 0 |

Through the boosters source, op 4 of row 0 (level 1) gives word 2 = 3, word 4 = 0x2e4c0001, word 7 = 0xc0c0,
word 9 = the index, word 11 = −1, word 12 = 0x3f800000, ea[20] = 1, `counters[1]` = 1.

### 12.9 Weapon list (visible rows 4, row map 2, 5, 7, 0; entry k id 0x500 + k, entry 5 id 0x40000505 locked)

| Request | Word 0xe (before 0x777) | ea[114] | Other |
|---|---|---|---|
| op 4 | 0x777 | 0 | game source called; `s`+760 untouched |
| gate closed, op 11 | 0x777 | 0 | – |
| op 11, row 0, 0x1720a1ed | 0x502 | 1 | `s`+760 = base, symbol 0xa94f33c0 |
| op 11, row 0, 0xa1443de7 | 0 | 1 | – |
| op 11, row 1, 0xa1443de7 / 0x1720a1ed | 1 / 0x40000505 | 1 | – |
| op 11, row 2, 0x1234 | 0x777 | 0 | – |
| op 11, row 4 or 0xffffffff | 0x777 | 0 | – |
| op 11, u8 at 0x17d9994 = 1, row 0, 0x1720a1ed | 0x502 | 1 | symbol 0xe77d8fba |
| op 11, no table / entries null | 0x777 | 0 | – |
| op 11, row 0, 0xa1443de7, native 25 null | 1 | 1 | – |
| tag 0x4c414e43 | – | – | result 0 |

## 13. Helper build constraints

- The code is appended to `u3x_fixes.cpp` (freestanding C++20, flags in `CONVENTIONS.h`: no library, no exceptions,
  no RTTI, no jump tables, no SSE, no heap). Write the decimal and comma formatting yourself; no `snprintf`.
- Every function `U3X_FN`; the helper's texts and the two icon names in `U3X_RO` arrays; no string literal anywhere
  else. No floats (0x43000000 is stored as an integer). No static table of game values: ids are single constants,
  icon ids come from names at run time.
- The four entry points are `extern "C"` with the exact signatures of section 2. Put internals in your own namespace
  (not `g23a` or `g23b`, which the remaining functions of this group keep using) inside an anonymous namespace.
- The text buffer at `s` + 0x2c80 is shared; write at most 251 bytes there and nothing outside it.

## 14. Kept functions

These functions of the group stayed as they were (`../reimpl2/G23/part_a.cpp`, `part_b.cpp`). Section 3 describes
`u3x_booster_list`, `u3x_booster_def` and `u3x_booster_unlocked`; these are the others:

| Function | What it does |
|---|---|
| `int u3x_unlock_status(uintptr_t base, void *s, uint32_t user, uint32_t id, uint32_t mod)` | The unlock status (0 = owned, 1, 2, 3 = not owned in different ways) of item `id` with modification bits `mod`, asked from the unlock manager (natives 24 and 35); 3 while one of the two is missing. |
| `uint32_t u3x_booster_level_icon(uint32_t level)` | The UI icon of the coloured disc behind a booster of level 0, 1 or 2: the string id of "general/net/boosters-", the digit and "/background". 0 for any other level. |
| `int u3x_k46_draw(uintptr_t base, const uint64_t *r, uint32_t *counters)` | Draws that disc under a booster's icon, see below. Always 0, so the game draws the icon itself afterwards. |
| `void u3x_k49_booster(uintptr_t base, void *s, uint8_t *list, uint32_t slot, uint32_t user, int32_t row)` | The sound of a click on a booster row. |
| `void u3x_k49_kickback(uintptr_t base, void *s, uint32_t user, int coop, int32_t row)` | The sound of a click on a kickback row. |

**String ids.** The id of a name is the 32-bit CRC of its characters with polynomial 0x04c11db7, most significant bit
first, start value 0 and no final inversion (`u3h_crc_sid`): "123456789" gives 0x89a1897f. So the code holds the names
of the pictures and no table of icon ids.

**The disc.** It runs at the entry of the game's item draw. The item is a picture (type 3) whose word at +8 carries the
level mark (0x2e4c in the upper half, the level in the lowest byte, set by `u3x_booster_icons`). The disc's texture is
looked up in the UI texture table; when it is there, the game's own item draw (0x641560) is called with a copy of the
item that has the disc's icon and no mark, and with every other argument as the game gave it, the float argument in
xmm0 too: the function must not use a vector register before that call. The game's item is not changed. A missing disc
counts (`counters[2]`: no icon, `counters[3]`: no texture), a drawn one counts in `counters[0]`. Bit 12 of eb[1]
switches it off.

**The click sounds** follow the unlock status of the row (`u3x_click_sound`, played with `u3h_k49_snd`). The paid slot
(slot 3) plays the "chosen" sound only when the booster is unlocked and is not the one already waiting there. Row 0 of
the kickbacks ("None") always plays the "chosen" sound; a row that does not exist plays nothing.

### 14.1 The string id rule

Many descriptions of this folder use it. The string id of a name (`u3h_crc_sid`) is the 32-bit CRC of its characters
without the end mark: polynomial 0x04C11DB7, most significant bit first (not reflected), start value 0, no final
inversion, no length appended. Checks: the nine characters "123456789" give 0x89a1897f; the name
"general/net/menu-icons/icon-check" gives 0x08208d0a. The names are short, so a bit-by-bit computation is enough and
no table is needed.
