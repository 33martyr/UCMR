# G19. Friends: list rows, friend header, players history, players met, friend events

The code: `../reimpl2/G19/redone.cpp`, written from this text only. Section 10 describes the functions of the group
that stayed as they were. The history the helper stores itself and the first fetch of a run (6.2) came to the code
after its test.

Behaviour description of six entry points of the friends module in `u3x_fixes.cpp`. Rules
are outcomes. Structure, order of work, helper split and names are free unless a rule says an order is required
(each such rule says why the game, the account service or the player can see it).

Numbers with 0x are hexadecimal. "Image X" means the address `base + X`. All values are little-endian.
"u8 / u32 / u64 / s16 / s32 / s64" are unsigned / signed integers of that width; a "pointer" is 8 bytes. An "id" is a
player id: a NUL-terminated text in a 0x24-byte area. "Empty id" = its first byte is 0.

## 1. Purpose

The PS4 game kept the Friends page and the Friend Actions page, but their data sources are empty, and it lost the
code that records the players of a match. This group:

- answers the game's **list requests** for two menu controls: the **Friends list** (row texts, row icons, focus row,
  last row index) and the **friend header** (name, what the friend plays, what the friend does, four pictures) of
  the player picked on the Friend Actions page;
- sends the **new players of a match** to the account service's players history;
- reads the **players-met list** back from that history;
- hands the **remote players of a starting match** to the players-met logic;
- takes the account service's **friend events** (a friend went offline / changed presence, the friend list must be
  rebuilt).

Everything runs on the thread that runs the helper's hooks; no function is re-entered and nothing here starts a
thread. No float value is computed anywhere (one u32 pattern 0x3f800000 is stored).

## 2. What the new code must provide

All six are `extern "C"`, marked `U3X_FN`, with exactly these names and signatures. The C part, the kept C++ code and
the helper's relocation profile (`profile-helper.json`) refer to them by name, so names must not change.

| Declaration | Called by (unchanged) | When |
|---|---|---|
| `int u3x_friend_list(uintptr_t base, int32_t *ev, void *s);` | the C part's chain of list sources, for every list request | every list request; result 1 = "this request was mine", 0 = "not mine" |
| `int u3x_friend_header(uintptr_t base, int32_t *ev, void *s);` | the same chain (after other sources) | as above |
| `void u3x_history_thread(uintptr_t base, void *s);` | `u3x_players_met_add` (kept C++) after it filled the new-players list and set the upload marker to 1 | new players of a match |
| `void u3x_players_met_fetch(uintptr_t base, void *s);` | the Players Met tab's source (C part and kept C++) on a refresh request | Players Met tab refresh |
| `void u3x_match_players(uintptr_t base, void *s);` | the C part, when a match is set up | match start |
| `void u3x_friend_events(uintptr_t base);` | the C part's per-frame friends tick (after its own pending list fetch, only while friends are on and the list is set up) | every frame |

Parameters: `base` = game image base. `s` = the helper's state object, opaque here, only handed on. `ev` = one list
request (4.2).

Internal helpers are free (names, number, shape). Put them in a namespace of your own (for example `g19r`), not in
the global namespace. Static data of your own (section 5.2: the stored focus row and the noted-operations mask) lives
for the whole helper session and starts at 0.

## 3. Existing project functions the new code may call

Already declared `extern "C"` in scope where the new code is placed. Do not redefine them. For a stand-alone test
build, a test header may repeat these declarations. "Pure" = no side effects; how often a pure function is called is
free.

| Declaration | What it does |
|---|---|
| `int u3h_gate_closed(uintptr_t base, int32_t *ev);` | 0 while multiplayer is active. Otherwise it answers the request itself (stores an empty text as the text answer, counts in its own counter) and returns non-zero. Not pure |
| `void u3h_so_note(const char *a, const char *name, int32_t v, const char *b);` | writes one line to the online log: `a`, then `name` when not null, then `v` in decimal when v >= 0, then `b` when not null |
| `const char *u3h_text(uintptr_t base, void *s, uint32_t id);` | the localized text of a text id (never null). Pure |
| `char *u3h_fr_buffer(void);` | the next of four rotating 0x100-byte text buffers (a returned buffer is handed out again at the fourth call after it) |
| `uint8_t *u3h_fr_ent(uintptr_t base, uint32_t i);` | address of friend entry i (entries pointer + i x 0x240); no checks. Pure |
| `uint8_t *u3h_fr_find(uintptr_t base, const uint8_t *name);` | the friend entry (among the first "count" entries) whose id equals `name`, or null; **always null while the list is busy** (NF +0xc8 non-zero). Pure |
| `int u3h_fr_in_title(uint8_t *e);` | non-zero when the friend plays this game: entry state 1, or state 2 with a presence title equal to this game's title (ASCII case ignored). Pure |
| `uint8_t *u3h_fr_pdata(uintptr_t base, uint8_t *e);` | the friend's 0x60-byte presence data record (4.4) when the entry carries one of this game, else null. Pure |
| `void u3h_fr_refresh(uintptr_t base);` | re-reads the flagged friends and sorts the list |
| `void u3h_set_icon_plain(uintptr_t base, int32_t *ev, uint32_t id);` | fills the request's image answer with icon `id` (it writes the image answer words itself) |
| `uint8_t *u3x_sym_table(void *s, uint32_t id);` | the data of a script symbol, or null. Pure |
| `void u3x_friend_party_suffix(uintptr_t base, void *s, char *buf, uint8_t size);` | `buf` (0x80 bytes) becomes the party suffix: " - " followed by the text 0xba8db526 with `size` filled in ("[n] players in party") when `size` >= 2, else an empty text. Pure apart from writing `buf` |
| `const char *u3x_friend_join(const char *a, const char *b);` | takes **one** rotating buffer and returns it holding `a` followed by `b`, cut to its first 255 characters |
| `uint32_t u3x_friend_activity(uint8_t a);` | the list's activity text id: 0 -> 0x84041d79, 1 -> 0xbd1d2c53, 2 -> 0xcf292b57, 3 -> 0xea3bb70e, any other value -> 0. Pure |
| `void u3x_friend_icon(int32_t *ev, int32_t v);` | the image answer of kind 0x22 with value `v` (4.2) |
| `int32_t u3x_friend_state_icon(uintptr_t base, uint8_t *e);` | the friend's state icon number: 2 in the own party session, else 1 when the entry state is not 0, else 0. Pure |
| `uint32_t u3x_page_tab_text(uintptr_t base, void *s);` | the text id of the selected tab of the page on top of the menu, 0 when unknown. Pure |
| `int u3x_invite_tab_rows(uintptr_t base, int32_t *ev, void *s);` | answers a list request of this control while the Invites tab is selected; returns the source result |
| `void u3x_ofetch_want(const char *name);` | asks for player `name`'s statistics record to be fetched ahead (it copies the name; an empty name is ignored) |
| `int32_t u3h_pm_add(uintptr_t base, const uint8_t *name, const char *title);` | adds player `name` to the account service's players history with description `title`; negative = failed |
| `int32_t u3h_pm_count(uintptr_t base);` | number of entries in the platform's players history; negative = there is none (always so on the PC) |
| `int32_t u3h_pm_get(uintptr_t base, uint32_t i, uint8_t *id);` | writes history entry i's id into the 0x24-byte area `id`; negative on failure (it may then leave `id` untouched) |
| `int32_t u3x_history_count(void *s);` | number of entries in the players history the helper stores itself, kept between runs; negative = not available |
| `int32_t u3x_history_entry(void *s, uint32_t i, uint8_t *id);` | writes the id of that history's entry i, newest player first, into the 0x24-byte area `id`; a failed read may leave `id` untouched |
| `int32_t u3h_fr_event(uintptr_t base, uint8_t *id);` | takes the next friend event from the service's queue and writes its friend id into the 0x24-byte area `id`: 0 = went offline, 1 = presence changed, other non-negative = a kind this group ignores, negative = no event waiting |
| `int u3h_take_rebuild(void);` | non-zero once after the service asked for the friend list to be rebuilt; **the call consumes the request** |
| `void u3x_friend_list_thread(uintptr_t base);` | the pending friend-list fetch: when the list count is 0 it fetches the list from the service; in every case it ends with the busy marker (NF +0xc8) at 0. Not pure: call it only where a rule below says so |
| `void u3x_friend_add(uintptr_t base, const uint8_t *id, const uint8_t *presence);` | flags a listed friend with this id for a refresh, or appends a new friend (with `presence` null: flagged for a refresh) |
| `void u3x_players_met_add(uintptr_t base, void *s, const uint8_t *names, uint32_t n, int flag);` | hands over `n` ids (0x24 bytes each, back to back). Nothing when n is 0. `flag` 0: each id that is not empty, not a friend, not already in the players-met list and fits the capacity is appended to the players-met list (its u32 at entry +0x24 = 0). `flag` not 0 (new players of a match): nothing while the upload marker (NF +0xe0) is non-zero; otherwise the new-players number becomes 0, each id that is not empty, not a friend, not in the players-met list and fits the new-players capacity is appended (NF +0x20 becomes 1 for each), and when at least one was appended the upload marker becomes 1 and `u3x_history_thread` runs. "Friend" = list not busy and `u3h_fr_find` non-null |

Shared tools from `CONVENTIONS.h`: `at<T>(address)`, `rd<T>(pointer, offset)`,
`game_call<R>(address, args...)`, `ext_ea()` (u32 diagnostic words ea[]), `ext_eb()` (u32 words eb[]), `U3X_FN`,
`U3X_RO`, `U3X_BSS`, `F_ONE`.

Game functions (call as `game_call<R>(base + offset, args...)`):

| Image offset | Arguments | Result | Meaning |
|---|---|---|---|
| 0xf33010 | (`void *` image 0x17026b8 (the text database), `char *` buffer, `uint32_t` 0x80, `uint32_t` 0x93ac6446, `int64_t` seconds, `int64_t` 0) | none | writes the text "Match ends in [time]" with `seconds` filled in into the buffer (at most 0x80 bytes with the NUL). Other effects not known: call it only as section 5.3 allows |
| 0x741600 | (`int32_t` difficulty number) | `const char *` | the name of a difficulty. Pure |

"Seconds now" function: a pointer stored as a u64 at byte offset 16 of the `ext_eb()` words (eb[4] and eb[5]). Type
`int64_t (*)(void *)`, called with a null argument, returns the current time in seconds. The pointer may be null;
then "now" is 0. Side effects not known: call it only as section 5.3 allows.

## 4. Records and layouts

### 4.1 The friend object NF (image 0x17caeb0)

| Offset | Type | Meaning |
|---|---|---|
| 0x00 | u32 | count: number of listed friends |
| 0x08 | pointer | friend entries (0x240 bytes each); null = list not set up |
| 0x10 | u32 | players-met number |
| 0x14 | u32 | players-met capacity |
| 0x18 | pointer | players-met entries (0x28 bytes each: id 0x24 bytes, then a u32) |
| 0x20 | u8 | "history changed": non-zero = the players-met list must be read back |
| 0xc8 | u64 | list busy marker: non-zero = the list fetch is pending and the list must not be used |
| 0xd0 | u64 | players-met fetch marker: non-zero = a fetch is running |
| 0xe0 | u64 | history upload marker: non-zero = an upload is running |
| 0xe8 | u32 | new-players capacity |
| 0xec | u32 | new-players number |
| 0xf0 | pointer | new-players ids (0x24 bytes each) |

All markers are tested as whole u64 values (0x100000000 counts as set).

Friend entry: +0x01 the friend's id (text); +0x1b0 s32 state (0 offline, 1 in this game, 2 online elsewhere; other
values count as "online, not 0"); +0x1c0 a second name (NUL-terminated text, usually empty).

### 4.2 The list request `ev`

An array of s32 words; "word n" is at byte offset 4 x n.

| Byte offset | Word | Meaning |
|---|---|---|
| 0x00 | 0 | operation: 1 title, 2 row text, 4 row image, 5 get focus row, 6 get last row index, 8 "is shown", 9 refresh, 10 row focused; other values exist |
| 0x04 | 1 | in: row index (operation 2 of the header: the header line 0 / 1); out: the answer of operations 5, 6, 8 |
| 0x08 .. 0x33 | 2 .. 12 | image answer (below) |
| 0x40 | (pointer) | text answer: pointer to a NUL-terminated text |
| 0x50 | 0x14 | image slot id (operation 4) |
| 0x54 | 0x15 | column number (operation 2 of the Friends list) |
| 0x98 | (pointer) | the source descriptor; its u32 at +0x1c is the source tag |

"The image answer of kind K with value V": word 2 = K, words 4 and 5 = 0, word 6 = V, words 7 and 8 = 0, word 9 = -1,
word 10 = 0, word 11 = -1, word 12 = 0x3f800000. Word 3 and all other words stay as they are.

"The text answer becomes T": the pointer at byte 0x40 is set to T. The game reads the text after the call returns, so
T must stay valid: a text inside the friend entry or the image, a `u3h_text` result, a `U3X_RO` constant, the result
of `u3x_friend_join`, or a rotating buffer from `u3h_fr_buffer`, never a local buffer.

Source tags: 0x4c414eae = the Friends list; 0x4c414e13 = the friend header.

### 4.3 Script tables (through `u3x_sym_table(s, symbol)`)

| Symbol | Layout |
|---|---|
| 0x3b9a067d net games | +0 s32 record count, +8 pointer to the records; a record is 0xd0 bytes: +4 u32 map id, +8 u32 text id of the rules' name, +0xc s32 game type |
| 0xf985c7b6 rule sets | +0 s32 entry count, +8 pointer; an entry is 0x58 bytes, one per game type (index = type): +0 u32 text id of the game type's name, +8 u32 icon id of the game type |
| 0x0dec97a4 maps | +0 s32 entry count, +8 pointer; an entry is 0x98 bytes: +0 u32 map id, +4 u32 text id of the map's name |

**Net game record of a presence record**: i = the low 16 bits of the s32 at presence +0x14, read as s16. There is
no record when the table is missing, i < 0, or i >= the record count; otherwise record i. (Example: 0x10001 gives
record 1, 0x7fff0002 record 2, -1 none.)

**Rule-set values of a record**: with t = the record's game type: when the rule-set table exists and t is below its
entry count (signed compare), the type-name text id and icon id of entry t; otherwise ("unknown type") both are 0.
Game types are never negative (a negative type is out of domain; any result is acceptable).

**Map entry of a record**: the first map entry (lowest index) whose map id equals the record's map id; none when
the table is missing or no entry matches.

### 4.4 Presence data record (0x60 bytes, from `u3h_fr_pdata`), fields used

| Offset | Type | Meaning |
|---|---|---|
| 0x04 | u8 | activity: 0 menus, 1 matchmaking, 2 in a match, 3 match ended |
| 0x05 | u8 | party size |
| 0x14 | s32 | net game index (4.3) |
| 0x18 | s32 | difficulty number (co-op) |
| 0x20 | s64 | match end time in seconds; 0 = none |

### 4.5 Other game data

| Image offset | Type | Meaning |
|---|---|---|
| 0x17c3871 | 0x24 bytes | id of the player picked on the Friend Actions page |
| 0x17d6010 | text | the own player name |
| 0x17d5c60 | u8 | LAN byte: non-zero = LAN / not online |
| 0x17d5c61 | u8 | multiplayer byte: non-zero = multiplayer is active |
| 0x17dd584 | u8 | non-zero = own party locked (session) |
| 0x17c3570 | u8 | non-zero = "party locked" setting |
| 0x17cb060 (NGM) | object | +0x370 pointer and +0x378 pointer: the player records of the two local players (either may be null); +0x390: 10 player records of 0x9c0 bytes each (record i at NGM +0x390 + i x 0x9c0); a record's id (0x24 bytes) at record +0x5b8 |

### 4.6 Diagnostic words (u32 `ext_ea()[k]`; counters are +1 per event and wrap)

| Word | Use |
|---|---|
| ea[1] | read only: bit 5 (0x20) set = friends are off |
| ea[72] | a history add that did not fail (result >= 0) |
| ea[73] | a history add that failed (result < 0) |
| ea[74] | a players-met fetch ran |
| ea[75] | a match's player list was handed over |
| ea[76] | a friend event of kind 0 or 1 was handled |
| ea[85] | a Friends list request was answered (own source, gate open) |
| ea[86] | a friend header request was answered (own source, gate open) |

No other ea / eb word is written by this group.

### 4.7 Texts

Text ids (shown through `u3h_text`):

| Id | Meaning |
|---|---|
| 0x51663192 | Online |
| 0x6ea711d6 | Offline |
| 0xf461ef26 | Campaign (plays this game) |
| 0xfd2de693 | the game's title |
| 0x953825d0 | playing another game |
| 0x40d3b7a2 / 0x052ac89a | own party is locked / open |
| 0x84041d79 | in the lobby |
| 0xea3bb70e | the match has ended |
| 0x93ac6446 | "Match ends in [time]" (through game function 0xf33010 only) |
| 0x6e83df53 / 0x885ef7e9 | tab texts: Friends / Invites (compared with `u3x_page_tab_text`, not shown) |

The activity ids of the list (0x84041d79, 0xbd1d2c53, 0xcf292b57, 0xea3bb70e) and the party-size text 0xba8db526 are
used through `u3x_friend_activity` and `u3x_friend_party_suffix`.

Literal texts this group writes (each a `U3X_RO` array; quotes not included):

- the empty text (one NUL byte);
- log line head `Friends list: op ` (ends in one space) and tail ` asked (first time)` (starts with one space);
- match-line pieces `- ` (dash, space), ` / ` (space, slash, space), and the three characters line feed (0x0a), `-`,
  space;
- the colour markup put before a second name, exactly these 31 characters (the last one is a space):

```
|@C0xa0a0a0||FB||@R0xffffffff| 
```

## 5. Rules: the two list sources

### 5.1 Common to both sources

- A request whose descriptor pointer is null or whose tag is not the source's own: result 0, and nothing at all
  happens (the gate is not asked: it would write the text answer).
- Own source: `u3h_gate_closed(base, ev)` is asked once, before anything else. Non-zero: result 1, nothing else.
- Otherwise the source's counter (ea[85] list, ea[86] header) counts once and the result is 1 (except the Invites
  case of 5.2, which returns the Invites result).
- **Rotating buffers**: an answer built from several texts takes exactly one rotating buffer (`u3h_fr_buffer` or
  one `u3x_friend_join` call); a request whose answer is not such a built text takes none. Reason: an earlier
  answer still shown by the game lives in a rotating buffer and is overwritten by the fourth buffer taken after it.
- Built texts are cut to their first 255 characters (the 0x100 buffer keeps a NUL).

### 5.2 Friends list: `u3x_friend_list(base, ev, s)`

Let tab = `u3x_page_tab_text(base, s)`; Friends tab = 0x6e83df53, Invites tab = 0x885ef7e9.

- **Log line**: when tab is the Friends tab and the operation (word 0) is in 0 .. 31 and was not noted before in this
  helper session: `u3h_so_note("Friends list: op ", null, op, " asked (first time)")` and the operation is noted.
  So each operation number is logged once, the first time it reaches the Friends tab. Operations outside 0 .. 31 are
  never logged. Nothing is logged on other tabs.
- **Invites tab**: the request goes to `u3x_invite_tab_rows(base, ev, s)` and its result is returned. Nothing else.
- **Any other tab but Friends** (including tab 0): operation 6 sets word 1 to -1; every other operation does
  nothing. Result 1.
- **Friends tab**, by operation:

| Operation | Outcome |
|---|---|
| 1 | text answer = an empty text |
| 5 | word 1 = the stored focus row |
| 6 | word 1 = the last row index: 0 while the list is busy; else count - 1 taken as s32, and 0 when that is below 0 (count 0 or 1 -> 0; count 9 -> 8; count 0x80000000 -> 0x7fffffff; count 0x80000001 or more -> 0) |
| 8 | word 1 = 1 |
| 9 | `u3h_fr_refresh(base)` once |
| 10 | the stored focus row = word 1 (any value, no check). When the row is valid (below): `u3x_ofetch_want(id of that friend)` |
| 2 | row text of a valid row, by column (word 0x15), see below; nothing for an invalid row |
| 4 | for a valid row and slot (word 0x14) 0xf5a294f3: `u3x_friend_icon(ev, u3x_friend_state_icon(base, e))`; any other slot or an invalid row: nothing |
| anything else | nothing |

"Valid row" (r = word 1): all of these hold (the tests are independent; make them in any order): the entries pointer
is not null, 0 <= r < count, the list is not busy. e = entry r.

Row text columns (operation 2, valid row):

| Column | Text answer |
|---|---|
| 0 | the friend's id inside the entry (e + 1) |
| 1 | the status (below) |
| 2 | when the second name (e + 0x1c0) is empty: unchanged. Otherwise a built text: the 31-character colour markup of 4.7 followed by the second name |
| other | unchanged |

Status (column 1). st = entry state, D = `u3h_fr_pdata(base, e)`. The first line that applies decides:

| Condition | Text answer |
|---|---|
| st = 1, D not null, D activity in 0 .. 3 | built text: the activity text (`u3x_friend_activity`) followed by the party suffix of D's party size (`u3x_friend_party_suffix`), i.e. `u3x_friend_join(text, suffix)` |
| `u3h_fr_in_title(e)` non-zero | `u3h_text` of 0xf461ef26 ("Campaign") |
| st not 0 | `u3h_text` of 0x51663192 ("Online") |
| st = 0 | `u3h_text` of 0x6ea711d6 ("Offline") |

### 5.3 Friend header: `u3x_friend_header(base, ev, s)`

e = `u3h_fr_find(base, image 0x17c3871)`. It is null when the picked player is no friend and also while the list
is busy; then the header shows the own player.

**No friend (e null):**

| Request | Text answer |
|---|---|
| operation 1 | the own name (image 0x17d6010, its address) |
| operation 2, word 1 = 0 | `u3h_text` 0xfd2de693 (the game's title) |
| operation 2, word 1 = 1 | `u3h_text` 0x40d3b7a2 (locked) when the byte at image 0x17dd584 or the byte at image 0x17c3570 is non-zero, else 0x052ac89a (open) |
| anything else (also operation 4) | nothing |

**Friend e.** st = entry state, D = `u3h_fr_pdata(base, e)`, G = the net game record of D (4.3; none when D is
null):

| Request | Outcome |
|---|---|
| operation 1 | text answer = the friend's id (e + 1) |
| operation 4, slot 0xb81e2263 | image answer kind 0, value 0 |
| operation 4, slot 0x0a071025 | G present: image answer kind 0x24, value = G's map id; else nothing |
| operation 4, slot 0x57135906 | G present: `u3h_set_icon_plain(base, ev, icon id of G's rule set)` (0 for an unknown type); else nothing |
| operation 4, slot 0x8e39ed40 | `u3x_friend_icon(ev, u3x_friend_state_icon(base, e))` |
| operation 4, other slot | nothing |
| operation 2, word 1 = 0 | the game line (below) |
| operation 2, word 1 = 1 | the activity line (below) |
| anything else | nothing |

The pictures do not depend on the state: a friend with a presence record in any state gets them.

Game line (word 1 = 0), first that applies: (D not null and st = 1) or `u3h_fr_in_title(e)` non-zero -> `u3h_text`
0xfd2de693 (the title); st not 0 -> `u3h_text` 0x953825d0 ("playing another game"); st = 0 -> nothing.

Activity line (word 1 = 1). Nothing unless D is not null and st = 1. Then by D's activity (byte 4):

| Activity | Text answer |
|---|---|
| 0 or 1 | built text: `u3h_text` 0x84041d79 followed by the party suffix of D's party size (both values show the lobby text here) |
| 3 | built text: `u3h_text` 0xea3bb70e followed by the party suffix |
| 2 | the match line (below) |
| other | nothing |

Match line (activity 2). Nothing when G is none or G has no map entry (4.3). Otherwise a built text made of, with
map = `u3h_text` of the map entry's name id, type = `u3h_text` of G's type-name id (id 0 for an unknown type),
t = G's game type taken as a whole u32:

| t | Built text |
|---|---|
| 4, 11, 16 (co-op) | `- ` map ` / ` type ` / ` difficulty |
| 8, 9, 13, 17, 18 | `- ` map ` / ` type |
| any other (also above 18) | `- ` map ` / ` type ` / ` rules `\n- ` time |

- difficulty = the text game function 0x741600 returns for the s32 at D +0x18 (used as it is);
- rules = `u3h_text` of G's rules-name id (record +8);
- `\n` is one line feed (0x0a);
- time = the time text: empty when D's end time (+0x20) is 0. Otherwise the seconds still to go, end minus now
  (64-bit, now from the "seconds now" function, 0 when its pointer is null), limited to the range 0 .. 216000 (a
  past end shows 0, anything above 60 hours shows 216000); time = what game function 0xf33010 writes for that value
  into a 0x80-byte buffer that is an empty text before the call.
- The party suffix is not part of the match line.

The "seconds now" function and 0xf33010 are called only while building a match line whose end time is not 0; within
that, how often they are called is free (the time text is needed only for the last form).

## 6. Rules: players history, players met, match players, friend events

"Friend" below = the list is not busy and `u3h_fr_find(base, id)` is not null; while the list is busy nobody counts
as a friend.

### 6.1 `u3x_history_thread(base, s)`

- For each new player i = 0 .. N - 1 (N = new-players number at NF +0xec, ids from NF +0xf0) whose id is not empty
  and who is not a friend: `u3h_pm_add(base, id, title)` with title = `u3h_text(base, s, 0xfd2de693)`. A negative
  result counts ea[73], any other ea[72].
- Required order: slot order 0, 1, 2, ... (the account service stores the history in the order of the adds, and
  the Players Met tab shows it in that order after the next fetch).
- It runs whatever the upload marker holds on entry (its caller sets it to 1 first). End state (sorted by address,
  store order free):

| Field | End value |
|---|---|
| NF +0xe0 (u64) | 0 |
| NF +0xec (u32) | 0 |
| ea[72] / ea[73] | + the number of adds that did not fail / failed |

### 6.2 `u3x_players_met_fetch(base, s)`

- The first fetch of a run always reads the history: while no fetch has finished yet (ea[74] is 0) the byte NF +0x20
  becomes 1 first, also when a fetch is running. The stored history may hold players of earlier runs, and no match of
  this run has set the byte yet.
- Nothing when either holds (independent tests, any order): the byte NF +0x20 is 0; NF +0xd0 is non-zero.
- "The history" is the platform's (`u3h_pm_count` / `u3h_pm_get`) when its count is 0 or more. Where there is none (a
  negative count, as on the PC) it is the one the helper stores itself (`u3x_history_count` / `u3x_history_entry`; a
  negative count of that one counts as 0). The two are never mixed.
- Otherwise the players-met list is rebuilt from the history: the players-met number starts at 0; n = the smaller of
  the history's count and the capacity NF +0x14; for i = 0 .. n - 1 a 0x24-byte id area is
  made all zero, filled with the id of entry i (the result of the read is ignored) and offered to the list through
  `u3x_players_met_add(base, s, ..., 0)` (one id per call or several ids in one call: same outcome).
- Required: entries fetched in index order (the list shows them in that order; a duplicate keeps its first place),
  and the area zero before every get (a get that fails without writing gives an empty id, which is not listed; a get
  that reports failure but wrote an id is listed).
- End state (sorted by address, store order free; the value of NF +0xd0 during the call is free):

| Field | End value |
|---|---|
| NF +0x10 (u32) | the number of ids listed |
| NF +0x18 entries | the listed ids in fetch order, each entry's u32 at +0x24 = 0 (written by `u3x_players_met_add`) |
| NF +0x20 (u8) | 0 |
| NF +0xd0 (u64) | 0 |
| ea[74] | +1 |

### 6.3 `u3x_match_players(base, s)`

- Nothing at all (no call, no counter) when any of these holds (independent tests, any order): the LAN byte is
  non-zero; the entries pointer (NF +0x08) is null; friends are off (ea[1] bit 0x20).
- Otherwise:
  - When the list is busy, `u3x_friend_list_thread(base)` runs first. Required order: the friend test of the hand-over
    must see the fetched list, or friends would be sent to the history. When it is not busy it is not called.
  - The player ids are handed to `u3x_players_met_add(base, s, ids, n, 1)`: when the multiplayer byte is non-zero,
    the 0x24-byte id of every player record 0 .. 9 whose address is neither NGM +0x370's nor NGM +0x378's pointer,
    in record order, **empty ids included** (n = 8, 9 or 10). Required: record order (the new-players capacity cuts
    the list from the end; history adds follow this order), and empty ids are not filtered out first (a hand-over of
    only empty ids still resets the new-players number to 0). When the multiplayer byte is 0: no id (n = 0, which
    changes nothing; making the call or not is free).
  - ea[75] +1 (also with no id).

### 6.4 `u3x_friend_events(base)`

- `u3h_take_rebuild()` is called exactly once per call, before any event is taken. Non-zero while the list is not
  busy: the list is marked for a rebuild (sorted by address, store order free):

| Field | Value |
|---|---|
| NF +0x00 (u32 count) | 0 |
| NF +0xc8 (u64 busy marker) | 1 |

  Non-zero while busy: the request is dropped (nothing changes).
- Then up to 64 events, each with a 0x24-byte id area made all zero before `u3h_fr_event(base, area)`:
  - negative: stop;
  - 0 or 1: when the list is busy, `u3x_friend_list_thread(base)` first; then `u3x_friend_add(base, area, null)`;
    ea[76] +1;
  - any other value: ignored, but it uses one of the 64 turns.
- Required order: the rebuild before the events and the pending list fetch before each add (a friend of an event
  must land in the rebuilt list, not be wiped by it), events in the order taken (list order and first-wins
  duplicates). At most 64 `u3h_fr_event` calls per call (the rest wait for the next frame).

## 7. Edge cases

| Function | Input | Outcome |
|---|---|---|
| list / header | descriptor null, or other tag | result 0; gate not asked; no counter |
| list / header | gate closed | result 1; no counter; nothing else |
| list | Friends tab, op 6, busy marker 0x100000000 | word 1 = 0 |
| list | other tab (no tab row: tab 0), op 6 | word 1 = -1 |
| list | other tab, op 5 / op 10 | word 1 unchanged / focus row unchanged |
| list | Friends tab, op 10 row 7 with count 3 | focus row 7, no `u3x_ofetch_want`; op 5 then answers 7 |
| list | op 10 row -3 | focus row -3; op 5 answers -3 |
| list | op 2 / 4, list busy, row -1, row = count, entries null | nothing (text and image untouched) |
| list | ops 3, 7 on a valid row | nothing |
| list | column 2, second name of 0xef chars | built text cut to 255 characters |
| list | status, st 1, activity 4..255 | "Campaign" (in-title holds for state 1) |
| list | status, st 2 with presence data, no title match | "Online" |
| list | status, st -1 | "Online" |
| header | picked id is a friend but the list is busy | own-player answers |
| header | presence index -1, = record count, table missing | no record: net game and game type slots untouched |
| header | game type = rule-set count, or 0x10004, or rule table missing | icon 0; type name of text id 0; 0x10004 is not co-op (long form) |
| header | map table missing / map id not in table | activity line untouched |
| header | map id in two entries | the lower entry's name |
| header | end time 0 | long form ends in `\n- ` with nothing after it |
| header | end - now = 0 or negative | time for 0 seconds |
| header | end - now = 400000 | time for 216000 seconds |
| header | seconds-now pointer null, end 3600 | time for 3600 seconds |
| header | activity 4 or 5 | nothing |
| history | upload marker 1 on entry, no new players | no add; NF +0xe0 = 0, NF +0xec = 0 |
| history | add returns 5 | ea[72] +1 |
| fetch | NF +0x20 = 0x80 | fetch runs |
| fetch | both histories have count -1 | list emptied (number 0), flag 0, ea[74] +1, no get |
| fetch | platform count -1, stored history m00 m01 | gets from the stored one: list m00 m01, flag 0, ea[74] +1 |
| fetch | ea[74] = 0, flag 0, NF +0xd0 = 0 | the fetch runs |
| fetch | ea[74] = 0, flag 0, NF +0xd0 = 1 | flag 1; nothing else |
| fetch | capacity 0 | number 0, no get, ea[74] +1 |
| match players | multiplayer byte 0, new-players number was 5 | number stays 5; ea[75] +1 |
| match players | all ids empty, new-players number was 5 | number 0; NF +0x20 and +0xe0 unchanged; no add; ea[75] +1 |
| match players | all ids empty, upload marker 1 | nothing changes but ea[75] +1 |
| events | event writes no id | `u3x_friend_add` with an empty id |
| events | first event result -5 | stop; no add; the next event stays queued |

## 8. Examples

Stand-ins used: `u3h_text` returns the names below; unnamed ids show as `T<hex id>`; the "[n] players in party"
text is shown as `n players in party`; game function 0xf33010 writes `Ends in <v>s`; 0x741600 returns `Diff<d>`;
"now" = 1000000. Names: 0x51663192 Online, 0x6ea711d6 Offline, 0xf461ef26 Campaign, 0xfd2de693 UNCHARTED 3,
0x953825d0 OtherGame, 0x40d3b7a2 PartyLocked, 0x052ac89a PartyOpen, 0x84041d79 Lobby, 0xbd1d2c53 Matchmaking,
0xcf292b57 InMatch, 0xea3bb70e MatchEnded. "buf" = a built text in a rotating buffer (one buffer taken).

### 8.1 Friends list (Friends tab, count 3, friends fr0 fr1 fr2, statics 0 at start, in this order)

| Request | word 1 / text / image | Log line |
|---|---|---|
| op 5 (first time) | word 1 = 0 | `Friends list: op 5 asked (first time)` |
| op 5 again | word 1 = 0 | none |
| op 40, op -1 | nothing | none |
| op 31 | nothing | `... op 31 ...` |
| Invites tab, op 2 / op 6 | `u3x_invite_tab_rows` answers | none |
| Players Met tab, op 6 | word 1 = -1 | none |
| op 1 | text "" | first time: logged |
| op 8 | word 1 = 1 | first time: logged |
| op 9 | `u3h_fr_refresh` once | first time: logged |
| op 6, count 0 / 1 / 9 / 0x7fffffff / 0x80000000 / 0x80000001 / 0xffffffff | 0 / 0 / 8 / 0x7ffffffe / 0x7fffffff / 0 / 0 | - |
| op 6, busy, count 9 | 0 | - |
| op 10 row 1, then op 5 | `u3x_ofetch_want("fr1")`; op 5 -> 1 | - |
| op 4 row 0 (state 0) / row 1 (state 1) / row 2 (in session), slot 0xf5a294f3 | image kind 0x22, value 0 / 1 / 2 | - |
| op 2 row 1 column 0 | text "fr1" (the entry's own bytes) | - |
| op 2 row 1 column 2, second name "Second" | buf: the colour markup of 4.7, then `Second` (37 chars) | - |

Status column (column 1):

| Entry | Text |
|---|---|
| state 0 (with or without presence data) | Offline |
| state 2, no title match (with or without presence data) | Online |
| state 2, title match | Campaign |
| state 1, no presence data | Campaign |
| state 1, activity 0, party 0 / 1 / 2 / 4 | buf `Lobby` / `Lobby` / `Lobby - 2 players in party` / `Lobby - 4 players in party` |
| state 1, activity 1, party 4 | buf `Matchmaking - 4 players in party` |
| state 1, activity 2, party 2 | buf `InMatch - 2 players in party` |
| state 1, activity 3, party 1 | buf `MatchEnded` |
| state 1, activity 4 / 7 / 255, any party | Campaign (no buffer) |
| state 1, activity 0, party 2, lobby text of 0xfa chars | buf: the 250 chars, then ` - 2 ` (255 chars) |

### 8.2 Friend header

No friend (picked id "stranger"; own name "me_own"): op 1 -> "me_own" (image 0x17d6010); op 2 line 0 -> UNCHARTED 3;
line 1 -> PartyOpen, with 0x17dd584 = 1 -> PartyLocked, with 0x17c3570 = 0x80 -> PartyLocked; line 2, op 4, op 9 ->
nothing.

Friend fr1 (net games: 6 records, record i has map id 0x500 + i % 3 and rules name 0x4000 + i; rule set t has
name 0x2000 + t and icon 0x3000 + t (20 entries); maps: 0x500, 0x501, 0x502 named 0x1000, 0x1001, 0x1002):

| Situation | Outcome |
|---|---|
| no presence data, slot 0xb81e2263 | image kind 0, value 0 |
| no presence data, slots 0x0a071025 / 0x57135906 | nothing |
| no presence data, slot 0x8e39ed40, state 1 | image kind 0x22, value 1 (in session: 2) |
| index 1 (record type 7), slot 0x0a071025 | image kind 0x24, value 0x501 |
| index 1, slot 0x57135906 | `u3h_set_icon_plain(..., 0x3007)` |
| index 0x10001 | as index 1 |
| index 0x7fff0002 (record 2, type 0) | map picture 0x502; icon 0x3000 |
| index -1 / 6 / table missing | both slots untouched |
| type 20 / 0x10004 / rule table missing | icon 0 |
| line 0: data + state 1; no data + state 1; state 2 + title | UNCHARTED 3 |
| line 0: state 2 (with or without data); state 5 | OtherGame |
| line 0: state 0 | nothing |
| line 1: no data; state 2 with data | nothing |
| line 1: activity 0 or 1, party 1 / 3 | buf `Lobby` / `Lobby - 3 players in party` |
| line 1: activity 3, party 3 | buf `MatchEnded - 3 players in party` |
| line 1: activity 4 or 5 | nothing |

Match line (activity 2, party 3, index 1, difficulty 2, end = now + 600 unless given):

| Record type / situation | Built text |
|---|---|
| 0, 3, 12, 19 | `- T1001 / T20tt / T4001\n- Ends in 600s` (tt = the type in hex: 00, 03, 0c, 13) |
| 100 or 0x10004 (unknown) | `- T1001 / T0 / T4001\n- Ends in 600s` |
| 4 / 11 / 16 | `- T1001 / T2004 / Diff2` (T200b, T2010) |
| 4, difficulty -7 | `- T1001 / T2004 / Diff-7` |
| 8 / 9 / 13 / 17 / 18 | `- T1001 / T2008` (T2009, T200d, T2011, T2012) |
| type 0, end 0 | `- T1001 / T2000 / T4001\n- ` |
| type 0, end now - 5 / now / now + 1 / now + 215999 / now + 216000 / now + 400000 / -5 | time for 0 / 0 / 1 / 215999 / 216000 / 216000 / 0 seconds |
| type 0, end 3600, seconds-now pointer null | time for 3600 seconds |
| rule table missing | `- T1001 / T0 / T4001\n- Ends in 600s` |
| map name of 0xfc chars | `- ` + the 252 chars + ` ` (255 chars) |
| index -1, index 6, net game table missing, map table missing, map id 0x777 | nothing (no buffer) |

### 8.3 Players history and players met (friends fr0 fr1 fr2, players-met capacity 50, new-players capacity 16; ea[74] not 0; the platform has a history)

| Function / situation | Adds (in order) | End state |
|---|---|---|
| history: no new players | none | +0xe0 0, +0xec 0 |
| history: pA, "", fr1, pB (marker 1) | pA, pB | ea[72] +2; +0xe0 0, +0xec 0 |
| history: pA, fr1, list busy | pA, fr1 | ea[72] +2 |
| history: pA, pB, add result -2 | pA, pB | ea[73] +2 |
| fetch: +0xd0 = 1 (number 2, flag 1, count 3) | - | unchanged, no get |
| fetch: flag 0 (number 2) | - | unchanged |
| fetch: count 3 | gets 3 | list m00 m01 m02; flag 0; ea[74] +1 |
| fetch: count 60 | gets 50 | 50 entries m00 .. m49 |
| fetch: count 4, get 1 fails writing nothing | gets 4 | m00 m02 m03 |
| fetch: count 5 = m00 m01 m00 fr2 m04 | gets 5 | m00 m01 m04 (busy list: m00 m01 fr2 m04) |

Match players (records rp0 .. rp9 unless given; adds = history adds):

| Situation | Outcome |
|---|---|
| friends off / entries null / LAN | nothing, no counter |
| local pointers at records 0 and 3 | adds rp1 rp2 rp4 .. rp9; NF +0x20 = 1; ea[72] +8; ea[75] +1 |
| no local pointers | adds rp0 .. rp9 |
| no local pointers, new-players capacity 6 | adds rp0 .. rp5 |
| records rp0, fr2, rp2, rest empty; list busy | list fetch first, then adds rp0, rp2 |
| records rp0, rp1 (already met), rp0 | adds rp0, rp0 |

### 8.4 Friend events

| Situation | Outcome |
|---|---|
| no rebuild, no event | `u3h_take_rebuild` once; nothing else |
| rebuild, idle, no event | count 0, busy 1; no list fetch, no add |
| rebuild while busy | nothing changes |
| rebuild + one event kind 1 "fx" | list fetch, then add("fx", null); count 0 before the fetch; ea[76] +1 |
| kinds 0, 1, 2, 7, 1 | adds e0, e1, e1b; ea[76] +3 |
| 70 waiting: kind 2 except #63 kind 0 "last", #64 kind 1 | add("last") only; 6 events left in the queue |

## 9. Helper build constraints

- Compiled with: `--target=x86_64-unknown-elf -std=c++20 -O2 -ffreestanding -fno-builtin -fPIC -fvisibility=hidden
  -mno-red-zone -mno-sse -fno-stack-protector -fno-exceptions -fno-rtti -fno-jump-tables -nostdlibinc`. No library:
  only `<stdint.h>`.
- Every function carries `U3X_FN`; the six entry points are `extern "C"`.
- No `float` / `double` anywhere; the scale word is the u32 pattern `F_ONE`.
- No string literals: every text constant (the log texts, the empty text, `- `, ` / `, the line feed, the colour
  markup) goes into a `U3X_RO` array. No static tables of game values: ids, offsets and the two game-type sets are
  immediates in code.
- Mutable statics (focus row, noted-operations mask) carry `U3X_BSS` (zero at load).
- There is no `memset` / `memcpy`: zero the 0x24-byte id areas and the 0x80-byte time buffer with explicit loops,
  never with `= {}` or struct copies the compiler may turn into such calls; check the object file has no undefined
  `memset` / `memcpy`.
- Local buffers (0x80 suffix, 0x80 time text, 10 x 0x24 ids) on the stack are fine.

## 10. Kept functions

These functions of the group stayed as they were (`../reimpl2/G19/part_1.cpp`, `part_2.cpp`):

| Function | What it does |
|---|---|
| `void u3x_friend_party_suffix(uintptr_t base, void *s, char *buf, uint8_t size)` | Empties the 0x80 bytes of `buf`; for a party of 2 or more it writes ` - ` and the "players in party" text (id 0xba8db526 with the number). |
| `const char *u3x_friend_join(const char *a, const char *b)` | `a` followed by `b` in the next rotating text buffer (`u3h_fr_buffer`), cut to its size. |
| `uint32_t u3x_friend_activity(uint8_t a)` | The text id of an activity: 0 = 0x84041d79, 1 = 0xbd1d2c53, 2 = 0xcf292b57, 3 = 0xea3bb70e, anything else 0. |
| `void u3x_friend_icon(int32_t *ev, int32_t v)` | The picture answer of kind 0x22 with value `v`. |
| `int32_t u3x_friend_state_icon(uintptr_t base, uint8_t *e)` | 2 for a friend in the player's own party session, 1 for another friend who is not offline, else 0. |
| `uint32_t u3x_page_tab_text(uintptr_t base, void *s)` | The text id of the tab shown on the menu page, see below. |
| `void u3x_players_met_add(uintptr_t base, void *s, const uint8_t *names, uint32_t n, int flag)` | Adds players to the players-met list or to the new players of a match, see below. |

**The tab's text.** The script table 0xf1514340 holds one row per page and kind of session. The row whose page id is
the page shown and whose LAN value is the LAN byte decides: its selected tab's text id is the result. No table or no
such row: 0.

**`u3x_players_met_add`.** `names` holds `n` ids of 0x24 bytes. With `flag` 0 they are players read back from the
history: each one goes to the end of the players-met list (entries of 0x28 bytes, the u32 behind the id 0) unless its id
is empty, it is a friend, the list is full, or it is in the list already. With `flag` not 0 they are the players of a
match that starts: nothing happens while an upload is running (NF +0xe0 non-zero); otherwise the new-players list
starts empty and takes each one that has an id, is no friend and is not in the players-met list, while there is room
(an id given twice is taken twice). Each one taken sets the mark "history changed" (NF +0x20). When at least one was
taken, the upload marker NF +0xe0 becomes 1 and `u3x_history_thread` sends them.

The stored history of the PC (`u3x_history_count`, `u3x_history_entry`) and the Players Met tab that reads it are other
parts of the helper.
