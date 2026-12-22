# G27. Multiplayer treasures lists and the "found in" line

The code: `../reimpl2/G27/redone.cpp`, written from this text only. Section 10 describes the functions of the group
that stayed as they were.

Behaviour description: what the code must achieve. Any shape (other branches,
other helpers, other order of work) is fine as long as every rule and example holds. Offsets are hexadecimal when
written with 0x; "image X" means the address `base + X`; values are little-endian; "word n" of a request is the
32-bit value at byte offset 4·n.

## 1. Purpose

The PS4 game kept two menu pages of the multiplayer treasures: the **sets page** (page id 0xda577fac: the treasure
sets of the selected tab, with a four-cell preview of the highlighted set's treasures) and the **treasure list page**
(page id 0xecfa738a: every treasure of one chosen set). PS4's list source for the sets is empty, and its own list
source for the treasures (image 0x759ba0) has to be told which treasures to show. This group answers the requests
of both lists, as PS3 1.19 did:

- `u3x_treasures_source`: the sets list (set name, "owned / total", the "found in" line, preview names, descriptions
  and "owned" checks, tab picture, selection, refresh, number of preview cells, the click that opens the treasure
  list page) and the title of the treasure list page.
- `u3x_treasure_items_source`: title and refresh of the treasure list page; everything else goes to the game's own
  source.
- `u3x_x66_found`: the "found in" line (game type, map, difficulty where the set's first treasure is found).
- `u3x_x66_subst`: fills a text template's placeholders.

All of it runs on the game thread that updates and draws the menus; no locking, no timing.

## 2. What the new code must provide

Four functions with external C linkage, each marked `U3X_FN`, names and signatures exactly:

| Declaration | Called by |
|---|---|
| `extern "C" int u3x_treasures_source(uintptr_t base, int32_t *ev, void *s);` | the C part's one-line wrapper, for every list request of the menus |
| `extern "C" int u3x_treasure_items_source(uintptr_t base, int32_t *ev, void *s);` | the C part's one-line wrapper, for every list request of the menus |
| `extern "C" void u3x_x66_found(uintptr_t base, int32_t *ev, void *s);` | this group only (stays exported) |
| `extern "C" void u3x_x66_subst(char *o, char *end, const char *t, const char *a, const char *b, const char *c);` | this group only (stays exported) |

- `base`: game image base. `s`: the helper's menu state object (fields in 4.1). `ev`: one list request (4.2).
- The two sources return 1 when the request belongs to their list (its source tag matches, 4.2), otherwise 0 with
  nothing touched. A 0 lets the caller pass the request on to the next list source.
- Internal helpers are free (any number, any names). The file already has a namespace `g27` (it holds the kept
  accessors of section 3), so put new helpers in a namespace of another name, or make them file-private.

## 3. Existing project functions the new code may call

Exact declarations; declare them `extern "C"` in the part. They stay as they are.

| Declaration | Outcome |
|---|---|
| `int u3h_gate_closed(uintptr_t base, int32_t *ev);` | 0 while multiplayer is active. Otherwise it answers the request itself (empty text, a counter) and returns non-zero. Has side effects: call it exactly once per request whose tag matched, and only then. |
| `const char *u3h_text(uintptr_t base, void *s, uint32_t id);` | The game's localized text for text id `id`; never null (an unknown id gives some text of the game's table, or ""). The pointer stays valid (it points into the game's text data). No side effect. |
| `int32_t u3h_icon_index(uintptr_t base, uint32_t id);` | Index of UI icon `id` in the game's UI texture table, or a negative value when the icon is missing. No side effect. |
| `void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);` | Makes the request an icon answer for icon `id` (writes the request's image words). |
| `int u3h_show(uintptr_t base, void *s, uint32_t page, int silent);` | Shows menu page `page` through the state object's show-page function. Result not needed. |
| `uint8_t *u3h_player_profile(uintptr_t base);` | The menu user's profile object, or null. No side effect. |
| `uint32_t u3h_crc_sid(const char *name);` | The string id of a name. Pure. |
| `uint8_t *u3x_sym_table(void *s, uint32_t id);` | The data of a game script symbol (a table header, 4.3), or null when the symbol is missing. No side effect. |
| `uint8_t *u3x_treasure_entry(void *s, uint32_t index);` | Address of treasure entry `index` of the treasure table, or null when the table is missing or `index` is not below its count. No side effect. |
| `void u3x_treasure_build_sets(void *s, int32_t group);` | Rebuilds the set rows of the list state (4.1): every set-table entry of group `group`, in table order (at most 256). Touches nothing else. |
| `void u3x_treasure_build_items(void *s, uint32_t set);` | Rebuilds the treasure rows of the list state: every treasure-table entry of set `set`, in table order (at most 256). Touches nothing else; a missing table gives 0 rows. |
| `uint8_t *u3x_treasure_set_entry(void *s, int32_t row);` | The set-table entry that set row `row` stands for, or null (row negative, not below the row count, table missing). No side effect. |
| `uint8_t *u3x_treasure_tab(uintptr_t base, void *s);` | The selected tab of the sets page (a tab, 4.3), or null. No side effect. |

From `CONVENTIONS.h`: `rd`, `at`, `game_call`, `ext_ea()`, `U3X_FN`, `U3X_RO`.

How often and in what order the side-effect-free functions above are called is free. Effects that count: the text
answer, the request words, the list state, the two text buffers, the image fields of 4.4, and the calls of
`u3h_gate_closed`, `u3h_set_icon` (through its effect on the request), `u3h_show` and the game function 0x759ba0.

## 4. Records and layouts

### 4.1 The state object `s`

| Offset | Type | Meaning |
|---|---|---|
| 648 | pointer | the show-page function; only tested for null here (`u3h_show` uses it) |
| 760 | u64 | the image base, stored by the sets source (rule S2) |
| 0x2b00 | 231 bytes | text buffer of the "found in" line (shared with another list) |
| 0x2c80 | 251 bytes | shared text buffer; the "owned / total" text is composed here |
| 0x3a00 | 0x310 bytes | the list state (below) |

The list state at `s` + 0x3a00 (layout fixed; other code reads it):

| Offset | Type | Meaning |
|---|---|---|
| 0 | 256 × u8 | set rows: the set-table index of each row of the sets list |
| 0x100 | u32 | number of set rows |
| 0x104 | 256 × u16 | treasure rows: the treasure-table index of each treasure row |
| 0x304 | u32 | number of treasure rows (call it N) |
| 0x308 | s32 | the selected (highlighted) set row |
| 0x30c | u32 | the chosen set id (the set the treasure list page shows) |

The treasure rows serve both the preview of the sets page and the treasure list page.

### 4.2 A list request `ev`

| Field | Meaning |
|---|---|
| word 0 | operation |
| word 1 | row (in); the answer of operations 5 and 6 (out) |
| word 0xe | answer of operation 11 |
| word 0xf | answer of operation 0x14 |
| word 0x13 | the value asked by operation 11 |
| word 0x14 | the image slot asked by operation 4 |
| word 0x15 | the text slot asked by operation 2 |
| word 0x16 | the sub-question of operation 0x14 |
| word 0x17 | the clicked row of operation 0x16 |
| word 0x24 | page marker: 1 = the page itself asks (for its title), not one of its lists |
| pointer at byte 0x40 | the text answer. "Answer T" = this pointer becomes T |
| pointer at byte 0x98 | source descriptor (may be null); its u32 at +0x1c is the source tag |

Source tags: 0x4c414ed4 = the sets list (and the page source of the treasure list page); 0x4c414ed5 = the
treasures of the chosen set.

The helper's state words `ext_ea()`: bit 3 (value 8) of `ext_ea()[0]` set = page-level sources are switched off.

### 4.3 Script tables (through `u3x_sym_table`; header: u32 count at +0, pointer to the entries at +8)

| Table (symbol) | Entry size | Fields used |
|---|---|---|
| sets (0xf1f296cb) | 0xc | +0 u32 set id; +4 u32 name text id; +8 s32 group (1, 2 or 3) |
| treasures (0xb114fe00) | 0x68 | +0 u32 name text id; +0x18 u32 description text id; +0x2c u32 set id; +0x34 u32 map id; +0x38 s32 game type; +0x3c s32 difficulty. The entry's position in the table is the treasure's index |
| maps (0x0dec97a4) | 0x98 | +0 u32 map id; +4 u32 map name text id |
| rule sets (0xf985c7b6) | 0x58 | +0 u32 game type name text id. Entry number = game type. The count at +0 is signed |

A tab (from `u3x_treasure_tab`): +0 u32 tab text id (identifies the tab), +4 u32 UI icon id of the tab.

### 4.4 Game data

| Image offset | Type | Meaning |
|---|---|---|
| 0x1b6aa38 | pointer | the game's treasure list: the treasure table (header address) it shows rows of |
| 0x1b6aa40 | 256 × u16 | the game's treasure list: treasure index of each row |
| 0x1b6ac40 | u32 | the game's treasure list: number of rows |
| 0x759ba0 | function `void (int32_t *request)` | the game's own source of the treasures list; call as `game_call<void>(base + 0x759ba0, ev)` |

Profile object (`u3h_player_profile`): one byte per treasure at +0xacc + index. **Owned(i)**: the profile is not
null, i is below 0x400, and that byte is non-zero.

## 5. Ids and texts

| Kind | Value | Meaning |
|---|---|---|
| tab text id | 0x49d4b22d | tab of group 2 |
| tab text id | 0x5baab3cd | tab of group 3 (every other tab: group 1) |
| text slot | 0 / 1 / 4 | set name / "owned / total" / "found in" line |
| text slot | 0x0843d4ad / 0x0a56c0ab | preview treasure's name / description |
| image slot | 0xf5a294f3 | the tab's picture |
| image slot | 0x21981e34 | the "owned" check of a preview treasure |
| value id | 0xbcf5ea24 | number of preview cells |
| text id | 0xdcdd1012 | "found in" template with a map: `[TEXT]` game type, `[TEXT2]` map, `[TEXT3]` difficulty |
| text id | 0x2b3ffa5b | "found in" template without a map: `[TEXT]` |
| text id | 0x35561665 | complete "found in" line for game type 21 |
| text id | 0xd5fc28f0 | name used for game type 20 (no map) |
| text id | 0x85a5bbbe | name used for other game types without a map |
| text id | 0x14956c33 | difficulty text for difficulty 1 and 2 |
| text id | 0x87d40e88 | difficulty text for difficulty 3 and 4 |
| page id | 0xecfa738a | the treasure list page (the click opens it) |

The "owned" check icon is "general/net/menu-icons/icon-check", id 0x08208d0a. Either use the id as a constant or
keep the name as read-only text and take its id from `u3h_crc_sid` (same value).

The helper's own texts (read-only, `U3X_RO`): an empty text, "/", the icon name, and whatever the substitution needs.
"The empty text" below = any NUL-only text in read-only helper data.

"Show icon X": when `u3h_icon_index(base, X)` is 0 or more, the request becomes the icon answer for X
(`u3h_set_icon`); when it is negative, the request stays unchanged.

## 6. Rules

### 6.1 `u3x_x66_subst`: placeholder substitution

The output text is written from `o` on: at most `end − o` characters, then a NUL right after the last one. When `end`
is not above `o`, the output is the empty text (only a NUL at `o`). Text beyond the limit is dropped, also inside
a piece.

The template `t` is copied with its placeholders replaced (case matters):

- `[TEXT]` becomes piece `a`.
- `[TEXT2` plus the character after it becomes piece `b` (for `[TEXT2]` that character is the closing bracket).
- `[TEXT` plus any other selector character (`3`, `9`, `x`, `[`, ...) plus the character after it becomes piece `c`.
- In the last two forms the character after the selector is dropped whatever it is.
- Everything else is copied as it is.

Pieces are copied as they are (a piece is never searched for placeholders). `a`, `b`, `c` are never null.
A template that ends within a placeholder: see the rows with `\0` in 8.1 (the game's two templates never do
this).

### 6.2 `u3x_x66_found`: the "found in" line

The line always describes the **first** treasure row of the list state (whatever request row asks).

- No treasure rows (N = 0), or `u3x_treasure_entry` gives null for the first row's index: nothing happens (answer
  and buffer unchanged).
- Its **map** = the first map-table entry (table order) whose map id equals the treasure's map id. No map table, a
  null entries pointer or no such entry = no map.
- Its **rule set** = rule-set entry number g (g = the treasure's game type) when the rule-set table exists, has entries and
  0 ≤ g < its count (signed); otherwise there is none.
- **With a map**: the template is text 0xdcdd1012; piece a = the rule set's name text (the empty text without a rule
  set) cut to its first 63 characters; piece b = the map's name text cut to its first 63 characters; piece c = the
  difficulty text (0x14956c33 for difficulty 1 or 2, 0x87d40e88 for 3 or 4, the empty text for any other value).
  The line is the substitution (6.1) into `s` + 0x2b00 with room for 230 characters; answer = `s` + 0x2b00.
- **No map, game type 21**: answer = text 0x35561665 itself; the buffer is not written.
- **No map, any other game type**: template = text 0x2b3ffa5b; piece a = the name text: 0xd5fc28f0 for game type
  20, the rule set's name for game type 17 or 18 when there is a rule set, otherwise 0x85a5bbbe. This name is not
  cut. Pieces b and c are the empty text. Substitution into `s` + 0x2b00, room 230; answer = `s` + 0x2b00.

### 6.3 `u3x_treasures_source`: the sets list

Gates, in effect:

- S1 Descriptor null or tag not 0x4c414ed4: return 0, nothing touched (no gate call).
- S2 Otherwise the result is 1. `u3h_gate_closed` non-zero: nothing else (the base is not stored). Gate open:
  `s` + 760 = `base`, then:
- S3 Set table or treasure table missing: operation 6 answers word 1 = −1; every other operation: nothing.
- S4 Page request (word 0x24 is 1 and bit 3 of `ext_ea()[0]` is clear): only operation 1 is answered: answer = the
  name of the chosen set (6.5) when it has one; otherwise and for every other operation nothing. With bit 3 set, or
  word 0x24 other than 1, the request is a list request (below).

List requests, by operation (r = word 1; any operation not listed: nothing):

| Operation | Outcome |
|---|---|
| 2 | row text by text slot (word 0x15), see below |
| 4 | row picture by image slot (word 0x14), see below |
| 5 | word 1 = selected set row |
| 6 | word 1 = number of set rows − 1 (−1 for none) |
| 9 | refresh, see below |
| 10 | selected set row = r (stored as given, any value) |
| 11 | only when word 0x13 is 0xbcf5ea24: word 0xe = 4 when N is 1, 2 or 3, otherwise N |
| 0x14 | only when word 0x16 is 1: word 0xf = −1 |
| 0x16 | click, see below |

**Preview row of r**: the preview has four cells; with fewer than four treasures they fill the last cells. So with
N < 4, request row r shows treasure row r − (4 − N); with N ≥ 4, treasure row r. A negative result = an empty cell;
a result ≥ N = no cell.

**Row text (operation 2)**:

| Text slot | Outcome |
|---|---|
| 0 | the set entry of row r (`u3x_treasure_set_entry`); when there is one: answer = its name text |
| 1 | the set entry of row r; none: nothing. Otherwise: total = number of treasure-table entries with that set id; own = how many of them are owned (by their table index). `s` + 0x2c80 = own in decimal, "/", total in decimal (no padding, no separators); answer = `s` + 0x2c80 |
| 4 | the "found in" line (6.2) |
| 0x0843d4ad | preview row p of r: empty cell → answer = the empty text; no cell → nothing; otherwise the treasure of treasure row p (`u3x_treasure_entry`); when it exists: answer = its name text, else nothing |
| 0x0a56c0ab | same with the description text |
| other | nothing |

**Row picture (operation 4)**:

| Image slot | Outcome |
|---|---|
| 0xf5a294f3 | when `u3x_treasure_tab` gives a tab: show icon (the tab's icon id); otherwise nothing |
| 0x21981e34 | when preview row p of r is a real cell (0 ≤ p < N) and Owned(treasure index of row p): show icon (the check, 5). Otherwise nothing. Only the profile byte decides: the treasure table is not consulted |
| other | nothing |

**Refresh (operation 9)**: no tab → nothing (list state unchanged). Otherwise the set rows are rebuilt for the tab's
group (5); then, when the selected set row (kept as it is) has a set entry in the new rows, the treasure rows are
rebuilt for that set; otherwise N becomes 0 (row contents left as they are).

**Click (operation 0x16)**: the set entry of row word 0x17; none → nothing. Otherwise the chosen set id becomes the
entry's set id and the treasure rows are rebuilt for it; then, when the pointer at `s` + 648 is not null,
`u3h_show(base, s, 0xecfa738a, 0)`. Required order: chosen set and treasure rows are stored before `u3h_show` runs
(the page it opens reads them). The selected row does not change; chosen set and rows change even when the page
cannot be shown.

### 6.4 `u3x_treasure_items_source`: the treasures of the chosen set

- I1 Descriptor null or tag not 0x4c414ed5: return 0, nothing touched (no gate call).
- I2 Otherwise the result is 1. `u3h_gate_closed` non-zero: nothing else. This source never writes `s` + 760 and
  never looks at `ext_ea()`.
- I3 Operation 1 (title): answer = the chosen set's name (6.5) when word 0x24 is 1, the set table exists and the set
  has a name; otherwise the empty text. (The treasure table does not matter here.)
- I4 Operation 9 (refresh): when the treasure table is missing, nothing. Otherwise the treasure rows are rebuilt
  for the chosen set, and the game's list (4.4) gets: the pointer at image 0x1b6aa38 = the treasure table header
  (the `u3x_sym_table` result); the u16 words from image 0x1b6aa40 = the treasure rows in row order (words beyond N
  left as they are); the u32 at image 0x1b6ac40 = N.
- I5 Every other operation: the game function 0x759ba0 is called once with `ev` (also when the treasure table is
  missing); nothing else.

### 6.5 Name of a set (used by both titles)

The name of set id X = the name text of the **last** set-table entry (table order) whose set id is X; none (or no
set table, or a null entries pointer) = no name.

## 7. Edge cases

- A table whose entries pointer is null (count non-zero) has no entries: no set name, no map, and "owned / total"
  of a set gives "0/0".
- Rows: the specified domain is request rows from −16 to N + 16 (preview) and any row for the other slots through
  `u3x_treasure_set_entry`. Rows near the ends of the 32-bit range (e.g. −2^31 with N < 4) are not specified.
- Operation 10 stores any row (also negative or beyond the list); later requests then find no set entry.
- A refresh keeps the selected row even when the new tab has fewer sets; the preview is then empty (N = 0).
- After the treasure list page was used, the treasure rows hold the chosen set's treasures until the sets list is
  refreshed again (one shared list state).
- The "found in" line is answered for every request row (always the first treasure row).
- The two titles: a page request of the sets source with no name leaves the answer unchanged; the items source
  answers the empty text then.

## 8. Examples

All examples were worked out with stand-ins for the game. Texts in quotes; `UNCHANGED` = the answer pointer is not written.

### 8.1 Substitution (a = "Team Deathmatch", b = "Yemen", c = "Crushing", room = `end − o`)

Templates are given as bytes; `\0` is a NUL byte; bytes after the first `\0` are memory behind the template.

| Template bytes | Room | Output |
|---|---|---|
| `Found in nothing` | 230 | "Found in nothing" |
| `[TEXT] on [TEXT2] ([TEXT3])` | 230 | "Team Deathmatch on Yemen (Crushing)" |
| `[TEXT]/[TEXT]` | 230 | "Team Deathmatch/Team Deathmatch" |
| `x[TEXT9]y` | 230 | "xCrushingy" |
| `x[TEXTx]y` | 230 | "xCrushingy" |
| `[TEXT2xyz` | 230 | "Yemenyz" |
| `[TEXT3 abc` | 230 | "Crushingabc" |
| `[TEX] [text] [ TEXT]` | 230 | "[TEX] [text] [ TEXT]" |
| `[TEXT[TEXT]` | 230 | "CrushingEXT]" |
| `[[TEXT]` | 230 | "[Team Deathmatch" |
| `<[TEXT]>` with a = "[TEXT2]" | 230 | "<[TEXT2]>" |
| `a[TEXT]b[TEXT2]c[TEXT3]d` with a = b = c = "" | 230 | "abcd" |
| (empty) | 230 | "" |
| `abcdefghij` | 4 | "abcd" |
| `abcd` | 4 | "abcd" |
| `ab[TEXT]cd` | 5 | "abTea" |
| `abc` | 0 | "" |
| 300 × `z` | 230 | 230 × "z" |
| `ab[TEXT]\0XYZ` | 230 | "abTeam Deathmatch" |
| `ab[TEX\0XYZ` | 230 | "ab[TEX" |
| `ab[TEXT\0XYZ` | 230 | "abCrushingYZ" |
| `ab[TEXTx\0XYZ` | 230 | "abCrushingXYZ" |
| `ab[TEXT2\0XYZ` | 230 | "abYemenXYZ" |
| `ab[TEXT\0\0XYZ` | 230 | "abCrushingXYZ" |

### 8.2 "Found in" line

Texts: rule set 2 = "Team Deathmatch", 17 = "Plunder", 18 = "Co-op Arena"; map 0x77 has two map entries, named
"Yemen" (first) and "Yemen2"; 0xdcdd1012 = "[TEXT] on [TEXT2] ([TEXT3])"; 0x2b3ffa5b = "Found in [TEXT]";
0x35561665 = "Found in the Co-op Adventure"; 0xd5fc28f0 = "Co-op Hunter"; 0x85a5bbbe = "any mode"; 0x14956c33 =
"Normal"; 0x87d40e88 = "Crushing"; the rule-set table has 22 entries.

| Map id | Game type | Difficulty | Other | Answer |
|---|---|---|---|---|
| 0x77 | 2 | 1 / 2 | | "Team Deathmatch on Yemen (Normal)" (buffer) |
| 0x77 | 2 | 3 / 4 | | "Team Deathmatch on Yemen (Crushing)" (buffer) |
| 0x77 | 2 | 0 / 5 | | "Team Deathmatch on Yemen ()" (buffer) |
| 0x77 | −1 / 22 | 1 | | " on Yemen (Normal)" (buffer) |
| 0x77 | 2 | 3 | no rule-set table | " on Yemen (Crushing)" (buffer) |
| 0x77 | 2 | 3 | game type and map names of 80 × "R" / "M" | 63 × "R" + " on " + 63 × "M" + " (Crushing)" |
| 0x99 (none) | 2 / −5 / 30 | any | | "Found in any mode" (buffer) |
| 0x99 | 20 | any | | "Found in Co-op Hunter" (buffer) |
| 0x99 | 21 | any | | "Found in the Co-op Adventure" (the text itself, buffer untouched) |
| 0x99 | 17 / 18 | any | | "Found in Plunder" / "Found in Co-op Arena" (buffer) |
| 0x99 | 17 | any | no rule-set table | "Found in any mode" (buffer) |
| 0x77 | 2 / 21 | 3 | no map table | "Found in any mode" / "Found in the Co-op Adventure" |
| 0x99 | 2 | 1 | 0x85a5bbbe = 80 × "N" | "Found in " + 80 × "N" (not cut) |
| 0x99 | 2 | 1 | 0x2b3ffa5b = 250 × "q" + "[TEXT]" | 230 × "q" |
| 0x99 | 2 | 1 | 0x2b3ffa5b = "Found in [TEXT] [TEXT2][TEXT3]!" | "Found in any mode !" |
| any | any | any | N = 0, or first treasure index not in the table | UNCHANGED |

### 8.3 Sets list

Data: sets (index: id, group, name) 0: 100, 1, "Set A"; 1: 200, 2, "Set B"; 2: 300, 1, "Set C"; 3: 400, 3; 4: 500,
1; 5: 200, 2, "Set B2". Ten treasures, index 0..9, of sets 100, 100, 100, 100, 100, 300, 300, 400, 999, 999; the
profile owns indices 0, 2, 6. Set rows = 0..5 (row i = set index i).

| Request | Answer |
|---|---|
| op 2, slot 1, rows 0..5 | "2/5", "0/0", "1/2", "0/1", "0/0", "0/0" |
| op 2, slot 1, row 0, no profile | "0/5" |
| op 2, slot 1, row 6 (no such row) | UNCHANGED |
| op 2, slot 1, a set of 1200 treasures, indices 0..0x3ff owned when divisible by 3, index 0x400 byte set | "342/1200" |
| op 2, slot 0, rows 0 / 1 / 5 | "Set A" / "Set B" / "Set B2" |
| op 2, unknown slot 9 | UNCHANGED |
| page title (op 1, word 0x24 = 1), chosen set 200 | "Set B2" |
| page title, chosen set 12345 | UNCHANGED |
| op 6, word 0x24 = 1, bit 3 clear | word 1 unchanged |
| op 6, word 0x24 = 1, bit 3 set / word 0x24 = 2 (3 set rows) | word 1 = 2 |
| op 1, word 0x24 = 1, bit 3 set | UNCHANGED |
| op 6, 0 set rows | word 1 = −1 |
| op 6, treasure table or set table missing | word 1 = −1 |
| ops 1, 2, 5, 9, 10, treasure table missing | nothing changes |
| op 10, word 1 = −7 | selected row = −7 |
| op 0x14, word 0x16 = 1 / 0 | word 0xf = −1 / unchanged |
| op 11, other value id | word 0xe unchanged |

Preview (treasure rows = treasure indices 0..N−1; name slot 0x0843d4ad; name of index i shown as `n<i>`; "+chk" =
the check icon is shown for operation 4 slot 0x21981e34 on that row; "–" = UNCHANGED, no check):

| N | row −1 | 0 | 1 | 2 | 3 | 4 | 5 | 6 | op 11 (word 0xe) |
|---|---|---|---|---|---|---|---|---|---|
| 0 | "" | "" | "" | "" | "" | – | – | – | 0 |
| 1 | "" | "" | "" | "" | n0 +chk | – | – | – | 4 |
| 3 | "" | "" | n0 +chk | n1 | n2 +chk | – | – | – | 4 |
| 4 | "" | n0 +chk | n1 | n2 +chk | n3 | – | – | – | 4 |
| 6 | "" | n0 +chk | n1 | n2 +chk | n3 | n4 | n5 | – | 6 |
| 256 | | | | | | | | | 256 |

More rows: a preview row whose treasure index (50) is beyond the 10-entry table → name UNCHANGED; with the profile
byte of index 50 set its check is shown (icon 0x08208d0a). Index 0x400 with a non-zero byte behind it → no check. Check icon missing from
the UI table → request unchanged.

Refresh with three tabs (text ids 0x11111111 icon 0xaaaa, 0x49d4b22d icon 0xbbbb, 0x5baab3cd icon 0xcccc), selected
row 0:

| Selected tab | Set rows after | N after | Tab picture (op 4, slot 0xf5a294f3) |
|---|---|---|---|
| 0x11111111 | [0, 2, 4] | 5 (set 100) | icon 0xaaaa |
| 0x49d4b22d | [1, 5] | 0 (set 200) | icon 0xbbbb |
| 0x5baab3cd | [3] | 1 (set 400) | icon 0xcccc |
| 0x5baab3cd, selected row 9 | [3] | 0 | |
| no tab (tab table missing), state 2 set rows, N = 3 | unchanged | 3 | nothing |

Click: set rows [0, 2, 4], selected 1, word 0x17 = 1 → chosen set 300, N = 2, `u3h_show(base, s, 0xecfa738a, 0)`,
selected still 1. Word 0x17 = 3 → nothing (chosen set unchanged, no show). Pointer at `s` + 648 null → chosen set
and rows change, no show.

Gates: null descriptor or tag 0x4c414ed3 → 0; sets tag on the items source → 0; gate closed → 1, word 1 and
`s` + 760 unchanged; gate open → `s` + 760 = base (also when the tables are missing).

### 8.4 Treasures list

| Request | Outcome |
|---|---|
| op 1, word 0x24 = 1, chosen set 200 | "Set B2" (also with bit 3 of `ext_ea()[0]` set, also with the treasure table missing) |
| op 1, word 0x24 = 0 | "" |
| op 1, word 0x24 = 1, chosen set 12345 | "" |
| op 1, word 0x24 = 1, set table missing | "" |
| op 9, chosen set 100 | image 0x1b6aa38 = treasure table header, rows 0, 1, 2, 3, 4 from 0x1b6aa40, count 5 at 0x1b6ac40 |
| op 9, treasure table missing | nothing written (count stays) |
| op 2 / op 4 (also with the treasure table missing) | game function 0x759ba0 called once with `ev` |
| any op, gate closed | 1, nothing else; `s` + 760 never written by this source |

## 9. Helper build constraints

- The part is appended to `u3x_fixes.cpp` and compiled freestanding: `--target=x86_64-unknown-elf -std=c++20 -O2
  -ffreestanding -fno-builtin -fPIC -fvisibility=hidden -mno-red-zone -mno-sse -fno-stack-protector -fno-exceptions
  -fno-rtti -fno-jump-tables -nostdlibinc`.
- Every function `U3X_FN` (section `.text.ext`, not inlined); entry points `extern "C"`.
- No global or static variables (none is needed; the file would require `U3X_BSS` for any).
- Every constant and text in `U3X_RO` arrays; no string literals anywhere else. No static tables of game values
  (single ids as constants are fine).
- No `float` / `double` (none is needed here), no library calls (no `strlen`, `memcpy`, `snprintf`), no heap, no
  exceptions, no RTTI.
- Only the shared tools of `CONVENTIONS.h` and the functions of section 3.

## 10. Kept functions

`u3x_treasure_build_sets`, `u3x_treasure_build_items`, `u3x_treasure_set_entry` and `u3x_treasure_tab` stayed as they
were (`../reimpl2/G27/part.cpp`). Section 3 says what they do. The rows of both lists hold indexes into the game's
tables (one byte per set, two per treasure); building a list changes neither the selected row nor the chosen set. The
selected tab is that of the page 0xda577fac for the kind of session (LAN or not) the player is in.
