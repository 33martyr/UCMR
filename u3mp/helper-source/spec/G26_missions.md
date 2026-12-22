# G26. Co-op missions list and taking a mission

The code: `../reimpl2/G26/redone.cpp`, written from this text only. Section 11 describes the functions of the group
that stayed as they were.

Behaviour description. Rules are stated as outcomes; the code may have any shape (other
branches, other helper functions, other order of work) as long as every rule and example holds. Numbers prefixed 0x
are hexadecimal; "word n" of a request is the 32-bit word at byte offset 4·n; all values are little-endian.

## 1. Purpose

The PS4 game kept the co-op missions menu page (page id 0xdfdb36fa) and its dialogs, but its list source for that page
is empty and the handler of the "take this mission" button is gone. The helper supplies both:

- **The missions list** answers every request the menu makes for that page's list: which of the three mission sets is
  shown (chosen by the page's tab), the texts of each row (name, required level, cost, reward, duration, goal, goal
  count, time left), the row's status icon, the selected row, the number of rows, four value queries, and the click
  that opens the "cancel" or the "take" dialog.
- **Taking a mission** makes one row of a set the player's active mission. The helper's C part calls it when the
  player confirms the "take" dialog, and saves the profile itself afterwards.

## 2. What the new code must provide

Both functions are `extern "C"`, exported under these exact names and signatures (the C part calls them):

| Function | Signature | Caller |
|---|---|---|
| list source | `int u3x_missions_source(uintptr_t base, int32_t *ev, void *s)` | the C part's chain of list sources, for every list request; a result of 0 passes the request on to the next source |
| take a mission | `int u3x_take_mission(uint8_t *owner, uint8_t *profile, const uint8_t *set, uint32_t row, uint8_t (*can)(uint8_t *owner, uint8_t *mission, int flag), int (*done)(uint8_t *profile, uint32_t id), int64_t (*clock)(int64_t *out))` | the C part's handler of dialog button 0xea1f40c5 |

Everything else (row helpers, digit formatting, the level rule) is internal and free in shape and name.

The C caller of `u3x_take_mission` passes: `owner` = `u3x_mission_obj(base)`; `profile` = `u3x_mission_profile(base)`
(it does not call when that is null); `set` = `u3x_mission_set(base, s, the shown-set field of the mission object)`
(it does not call when that is null); `row` = the selected-row field of the mission object; `can` = native 39 of the
state object (may be null); `done` = a function equivalent to `u3x_mission_finished` (never null); `clock` = the
platform's `time` function or null. So the two mission-object fields the list writes (section 4.2) are part of the
interface.

## 3. Existing project functions the new code may call

Declare the ones you use in your own `extern "C"` block (a repeated declaration is harmless). Do not reimplement them.

**C part exports:**

| Declaration | Meaning |
|---|---|
| `int u3h_gate_closed(uintptr_t base, int32_t *ev);` | 0 while multiplayer is active. Otherwise it answers the request itself (an empty text answer) and returns non-zero. Has effects: call it exactly once per request that carries this list's tag, and not for other requests. |
| `uint32_t u3h_active_page(uintptr_t base);` | id of the menu page on top of the game's page stack; 0 when there is none. No side effect. |
| `uint32_t u3h_current_tab(uintptr_t base, void *s);` | id of the tab now shown on the active page; 0 when there is none. No side effect. |
| `const char *u3h_text(uintptr_t base, void *s, uint32_t id);` | the localized text of a text id; never null. No side effect. |
| `void u3h_text_num(uintptr_t base, void *s, char *buf, uint32_t size, uint32_t id, int32_t value);` | empties `buf`, then (when the game's number-text function, native 38, is present) has the game write the localized text `id` with `value` filled in, at most `size` bytes including the NUL. With native 38 absent, `buf` stays empty. |
| `void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);` | makes the request a plain icon answer for UI icon `id` when that icon is in the game's UI texture table; otherwise leaves the request untouched. |
| `void u3h_show_dialog(uintptr_t base, void *s, uint32_t body, uint32_t title, uint32_t action, int32_t buttons, uint32_t extra, uint32_t close);` | fills the game's message dialog with these text / action ids and opens it. |
| `uint32_t u3h_crc_sid(const char *name);` | the string id of a name (pure; depends on the characters only). |

**Group G26 functions that stay as they are** (same part of `u3x_fixes.cpp`):

| Declaration | Contract |
|---|---|
| `uint8_t *u3x_mission_obj(uintptr_t base);` | the mission object of the user the missions page acts for. Never null. No side effect. |
| `uint8_t *u3x_mission_profile(uintptr_t base);` | that user's profile object, or null. No side effect. |
| `uint8_t *u3x_mission_set(uintptr_t base, void *s, int32_t set);` | mission set number `set` (0, 1, 2) from the game's mission table, or null when the table is not loaded or `set` is out of range. No effect on anything this spec checks. |
| `int u3x_mission_finished(const uint8_t *pr, uint32_t id);` | 1 when `pr` is not null, `id` < 0x400 and the profile marks mission `id` completed; else 0. Pure. |
| `int32_t u3x_player_level(uintptr_t base, void *s, uint8_t *pr);` | the "start level" of rule 6.6: debug override − 1 when the override is non-zero (no native call), else the rank word of `pr` as a signed number (one native 21 call), or 0 when `pr` or native 21 is null. |
| `int32_t u3x_mission_seconds_left(const uint8_t *pr);` | seconds left (0 .. 86400) of the active mission's 24-hour window; 0 when there is no profile or no start time. |
| `void u3x_mission_time_text(uintptr_t base, void *s, int32_t t, char *o);` | writes the localized "h hours m minutes" text of `t` seconds into `o` (at least 64 bytes); `o` is left empty when native 38 is absent. |
| `void u3x_x79_num(char *o, int32_t v);` | "number fix": when the text in `o` contains no digit "0".."9", rewrites it in place as `v` in decimal, one space, then the first 40 characters of the old text (at most 53 bytes written); a text with any digit is left unchanged. |

Shared tools from `reimpl2/CONVENTIONS.h`: `rd<T>`, `at<T>`, `U3X_FN`, `U3X_RO`. Writing a field:
`*reinterpret_cast<T *>(pointer + offset) = value`.

## 4. Records and layouts

### 4.1 The request `ev` (one list request)

| Field | Type | Meaning |
|---|---|---|
| word 0 | u32 | operation (compare all 32 bits: 0x10002 is not operation 2) |
| word 1 | s32 | row index (in); the answer of operations 5 and 6 (out) |
| word 0xe | s32 | the answer of a value query (operation 11) |
| word 0x13 | u32 | id of the value asked (operation 11) |
| word 0x14 | s32 | image slot asked (operation 4); this list answers slot 0 only |
| word 0x15 | u32 | text slot asked (operation 2) |
| byte 0x40 | pointer | the text answer (`const char *`) |
| byte 0x98 | pointer | the source descriptor; its u32 at +0x1c is the source tag. This list's tag: 0x4c414ed9 |

The icon answer words are written only through `u3h_set_icon`.

### 4.2 The mission object (from `u3x_mission_obj`)

| Offset | Type | Meaning |
|---|---|---|
| 0x100c | s32 | the set the page shows (the list writes it; the take handler reads it) |
| 0x1010 | s32 | the selected row (the list writes it; the take handler reads it) |

### 4.3 The state object `s`

| Offset | Type | Meaning |
|---|---|---|
| 760 | u64 | the image base; the list stores `base` here |
| 768 + 8·k | pointer | "native k": a game function, may be null. Used here: k = 21 and k = 39 |
| 0x2c80 | chars | the text buffer shared with the other lists (251 characters plus NUL); text answers composed here stay valid until the next request |
| 0x3904 | s32 | the **shown set** (0, 1 or 2; 0 at start). Only this group uses it |

Natives used (pointer types as stored in the state object):

| k | Type | Call | Result |
|---|---|---|---|
| 21 | `uint32_t (*)(uint8_t *profile)` | (profile) | the rank word of the profile; the list takes all 32 bits as a signed level (no masking). No effect the game can see while this list runs, so how often it is called is free. |
| 39 | `uint8_t (*)(uint8_t *owner, uint8_t *mission, int flag)` | (mission object, mission entry, 0) | the game's "this mission can be taken" test; non-zero = allowed. |

### 4.4 Mission set and mission entry (from `u3x_mission_set`)

Set: u32 at +8 = number of missions (`count`); pointer at +0x18 = the missions, 0x4c bytes each (may be null).

| Entry offset | Type | Meaning |
|---|---|---|
| 0 | u32 | mission id |
| 4 | u32 | text id of the name |
| 8 | u32 | text id of the goal text (one number placeholder) |
| 0x10 | u32 | goal kind; 0x5c494554 = show the goal count through a text |
| 0x14 | s32 | goal count |
| 0x18 | s32 | duration number (shown with the "minute / minutes" texts) |
| 0x20 | s32 | required level, counted from 1 |
| 0x24 | s32 | reward (cash) |
| 0x44 | u32 | cost (cash) |

### 4.5 The profile (from `u3x_mission_profile`)

| Offset | Type | Meaning |
|---|---|---|
| 0x74c | u32 | cash |
| 0xf4c | s32 | progress of the active mission |
| 0x1864 | u32 | id of the active mission; 0 = none |
| 0x1868 | u32 | start time of the active mission (low 32 bits of the clock when taken) |

Completed missions are read only through `u3x_mission_finished`.

### 4.6 Game data

| Image offset | Type | Meaning |
|---|---|---|
| 0x17d7abc | s32 | debug level override; non-zero = level + 1 (read through `u3x_player_level`, or directly) |
| 0x17d5c60 | u8 | LAN byte; non-zero in LAN play |

## 5. Texts and ids

### 5.1 The helper's own texts (read-only helper data, `U3X_RO`)

Two colour escapes, each exactly 12 characters (they contain the "|" character, so they are given outside a table):

- GREEN = `|@Cff7cce96|` : requirement met; also always used for the reward.
- RED = `|@Cfffe7c66|` : requirement not met.

In the tables below, "GREEN + `10`" means the text GREEN followed directly by `10`, i.e. `|@Cff7cce96|10`.

| Text | Use |
|---|---|
| `$` | in front of cost and reward |
| `general/net/menu-icons/icon-check` | texture name of the "completed" icon |
| `general/net/message-star/default` | texture name of the "active" icon |
| `general/net/menu-icons/icon-locked` | texture name of the "locked" icon |

Icon ids are the string ids of these names (`u3h_crc_sid`). The code holds the names, never the id numbers. For
checking only: the three ids are 0x08208d0a (check), 0xe2315f64 (star), 0x7bebc95f (locked).

### 5.2 Ids

- Missions page id: 0xdfdb36fa. Tabs: 0x102fc82e = set 1, 0x35fa8d17 = set 2, any other value (also 0) = set 0.
- Text slots (word 0x15): 0 name; 0xbee56a68 required level; 0xed9203d6 cost; 0xa6ed5ba5 reward; 0x8dc65186
  duration; 0x7046d624 goal; 0x4bdd7c07 goal count; 0xdda1fdb4 time left.
- Value ids (word 0x13): 0xe0bf7062 "is the active mission"; 0x4bdd7c07 goal count; 0x63f35e57 progress; 0x464129ab
  "is completed".
- Number texts: 0x9d59ec8a "minute" (singular), 0x38e8ba93 "minutes" (plural), 0x4afc6214 goal count as a text.

### 5.3 Dialogs (`u3h_show_dialog` arguments after `base, s`)

| Dialog | body, title, action, buttons, extra, close |
|---|---|
| cancel the active mission | 0x84538677, 0x0260a263, 0xe6452a77, 0x075bc82d, 0x1bc6f0e5, 0 |
| take a mission, none active | 0x6748cb03, 0x0260a263, 0xea1f40c5, 0x075bc82d, 0x1dd02cc2, 0 |
| take a mission, another one active | 0x2aac16e8, 0x0260a263, 0xea1f40c5, 0x075bc82d, 0x1dd02cc2, 0 |

## 6. Rules: `u3x_missions_source`

**6.1 Claiming the request.** A request whose descriptor pointer is null, or whose tag is not 0x4c414ed9, is not this
list's: return 0 and change nothing. Every other request returns 1.

**6.2 Gate.** For a tagged request, `u3h_gate_closed(base, ev)` is asked first. When it is non-zero, nothing else
happens (return 1).

**6.3 Every request past the gate:**
- `s` + 760 = `base`.
- The set: while the active page is the missions page, the current tab picks the wanted set (5.2). When the wanted
  set differs from the shown set, the selected row becomes 0 and the shown set becomes the wanted set. On any other
  page the shown set stays as it was (the list keeps showing the last tab's set).
- The mission object's shown-set field (+0x100c) = the shown set.

**6.4 No set.** When `u3x_mission_set` gives null for the shown set: operation 6 answers word 1 = −1; every other
operation does nothing. Nothing else changes (the text buffer is left as it was).

**6.5 On every request that has a set:** the text buffer is an empty text afterwards (first byte 0) unless the
operation composes a text into it, whatever the operation (also 5, 6, 10, 11, unlisted ones, and a text slot that
sets no answer).

**6.6 The player's values.** `active` = profile's active id, or 0 without a profile. `cash` = profile's cash, or 0
without a profile. `level`:
- start = override − 1 when the override (4.6) is non-zero, else the rank word (signed) when there is a profile and
  native 21, else 0 (this is `u3x_player_level`);
- when there is a profile and native 21, the level is the larger (signed) of start and the rank word;
- in LAN play (LAN byte non-zero) a level below 74 becomes 74.

"Override − 1" and "level + 1" below are 32-bit wrapping arithmetic.

**6.7 The row's mission.** The request's row (word 1, signed) names a mission when the set's missions pointer is not
null and 0 ≤ row < count (count unsigned). Operations 2, 4 and 11 do nothing without it.

**6.8 "Too low".** A mission is too low for the player when its required level is greater than level + 1 (signed).

**6.9 Operations** (anything not listed does nothing beyond 6.3 and 6.5):

| Operation | Effect |
|---|---|
| 2 | row text (6.10) |
| 4 | row icon (6.11), only for image slot 0 |
| 5 | word 1 = the selected row (after 6.3) |
| 6 | word 1 = count − 1 in 32 bits (−1 for an empty set) |
| 10 | the selected row = word 1, stored as given (negative or beyond the set too) |
| 11 | value query (6.12) |
| 0x16 | click (6.13) |

**6.10 Row text.** By text slot; the text answer (byte 0x40) is set only where the table says so. "Buffer" = the text
buffer of `s`; composed texts end with a NUL. Wherever a row below says "buffer = ...", the text answer is the
buffer's address (`s` + 0x2c80).

| Slot | Text answer |
|---|---|
| name (0) | exactly the pointer `u3h_text(base, s, name id)` returns |
| required level | buffer = RED when too low, else GREEN; then the required level in signed decimal (no separators) |
| cost | buffer = RED when cash < cost (unsigned), else GREEN; then "$"; then the cost, unsigned decimal with thousands commas |
| reward | buffer = GREEN, "$", the reward in signed decimal with thousands commas (minus sign before the digits: "$-1,500") |
| duration | n = duration number; buffer = `u3h_text_num` with size 0x40, text 0x9d59ec8a when n is 1 else 0x38e8ba93, value n; then the number fix `u3x_x79_num(buffer, n)` |
| goal | buffer = `u3h_text_num` with size 0x100, the goal text id, value goal count |
| goal count | goal kind 0x5c494554: buffer = `u3h_text_num` with size 0x80, text 0x4afc6214, value goal count. Any other kind: buffer = goal count in signed decimal (no separators) |
| time left | only when the mission's id equals `active`: buffer = `u3x_mission_time_text` of `u3x_mission_seconds_left(profile)` seconds. Otherwise the answer is not set |
| any other | the answer is not set |

The sizes 0x40 / 0x100 / 0x80 are passed as given (they reach the game's text function).

**6.11 Row icon.** The first that applies, shown with `u3h_set_icon` and the icon's string id:
completed (`u3x_mission_finished(profile, id)`) → check; else id equals `active` → star; else too low → locked;
else nothing. Any other image slot: nothing.

**6.12 Value query.** Word 0xe, by value id; any other id leaves word 0xe untouched:

| Value id | Word 0xe |
|---|---|
| 0xe0bf7062 | 1 when the mission's id equals `active`, else 0 |
| 0x4bdd7c07 | the goal count |
| 0x63f35e57 | the profile's progress when the id equals `active` and `active` is not 0; else 0 |
| 0x464129ab | `u3x_mission_finished(profile, id)` |

**6.13 Click.** The click acts on the **selected row** (the mission object's +0x1010 taken as unsigned), never on
word 1. Nothing when the set's missions pointer is null or the selected row is not below count. Otherwise, for the
selected mission:
- its id equals `active`: the "cancel" dialog; native 39 is not asked;
- else native 39 is asked once with (mission object, selected mission, 0). Nothing when native 39 is null or its low
  8 bits are 0; otherwise the "take" dialog, the "another one active" variant when `active` is not 0, else the "none
  active" variant.

The click itself stores nothing.

## 7. Rules: `u3x_take_mission`

Returns 0 and changes nothing when any of these holds: `profile`, `set` or `can` is null; the set's missions pointer
is null; `row` is not below count (both unsigned); the low 8 bits of `can(owner, mission, 0)` are 0;
`done(profile, id)` is non-zero (all 32 bits count). `can` is asked at most once and only for a valid row.

Otherwise the mission is taken and the result is 1:
- profile active id (+0x1864) = the mission's id;
- profile progress (+0xf4c) = 0;
- when `clock` is not null: profile start time (+0x1868) = low 32 bits of `clock(nullptr)`; without a clock the start
  time keeps its old value.

The cost is not taken from the cash, the level is not checked (that is `can`'s job), and the profile is not saved
(the caller does it).

## 8. Edge cases

| Situation | Outcome |
|---|---|
| descriptor null / tag 0 | return 0, nothing touched |
| gate closed | return 1; `s` + 760 and the mission object unchanged |
| set lookup null, operation 6 | word 1 = −1; shown-set field still written; text buffer untouched |
| set lookup null, operation 5 | word 1 unchanged; text buffer untouched |
| row −1, or row = count | operations 2, 4, 11 do nothing (text answer and word 0xe untouched) |
| missions pointer null, count 3 | operations 2, 4, 11, 0x16 do nothing; operation 6 still answers 2 |
| no profile | `active` 0, `cash` 0, level from the override or 0 (then the LAN floor); a mission with id 0 counts as active |
| mission id 0, no active mission | star icon (unless completed), time-left text shown (of `u3x_mission_seconds_left(profile)`, 0 without a profile), "is active" value 1, progress value 0, click opens "cancel" |
| completed mission that is also active | check icon (not the star) |
| mission id 0x400 or above | never completed |
| level 0x7fffffff (rank word or override 0x80000000) | level + 1 wraps: every required level except −2147483648 is too low |
| image slot 0x100 | operation 4 does nothing |
| operation 0x10002 | unlisted: only 6.3 and 6.5 happen |
| selected row −1 or ≥ count, click | nothing (no dialog, no native 39) |

## 9. Examples

### 9.1 Level (rule 6.6). Requirement R is "too low" when R > level + 1.

| Override | Native 21 | Profile | Rank word | LAN | Level |
|---|---|---|---|---|---|
| 0 | present | yes | 9 | 0 | 9 |
| 0 | present | yes | 0x4a | 0 | 74 |
| 0 | present | yes | 0x1004a | 0 | 65610 |
| 0 | present | yes | 0x80000005 | 0 | −2147483643 |
| 0 | present | yes | 0x80000005 | 1 | 74 |
| 0 | present | yes | 9 | 1 | 74 |
| 0 | present | yes | 80 | 1 | 80 |
| 5 | present | yes | 9 | 0 | 9 |
| 20 | present | yes | 9 | 0 | 19 |
| −5 | present | yes | 9 | 0 | 9 |
| 20 | null | yes | – | 0 | 19 |
| 20 | present | no | – | 0 | 19 |
| 0 | null | yes | – | 0 | 0 |
| 0 | present | no | – | 0 | 0 |
| 0 | null | no | – | 1 | 74 |
| 76 | present | yes | 0 | 1 | 75 |

### 9.2 Row texts (level 9, cash 1000 unless stated). "Callee wrote" = what `u3h_text_num` / `u3h_text` put out.

| Slot | Mission fields | Callee wrote | Text answer |
|---|---|---|---|
| name | name id 0x1005 | `u3h_text` returns pointer P | P |
| required level | required 10 | – | GREEN + `10` |
| required level | required 11 | – | RED + `11` |
| required level | required 1000 | – | RED + `1000` |
| required level | required −5 | – | GREEN + `-5` |
| required level (level 0x7fffffff) | required 10 | – | RED + `10` |
| required level (level 0x7fffffff) | required −2147483648 | – | GREEN + `-2147483648` |
| cost | cost 0 | – | GREEN + `$0` |
| cost | cost 999 | – | GREEN + `$999` |
| cost | cost 1000 | – | GREEN + `$1,000` |
| cost | cost 1001 | – | RED + `$1,001` |
| cost (cash 999) | cost 1000 | – | RED + `$1,000` |
| cost (no profile) | cost 1000 | – | RED + `$1,000` |
| cost | cost 4294967295 | – | RED + `$4,294,967,295` |
| reward | 0 / 999 / −999 | – | GREEN + `$0` / GREEN + `$999` / GREEN + `$-999` |
| reward | 1000000 / −1000000 | – | GREEN + `$1,000,000` / GREEN + `$-1,000,000` |
| reward | 2147483647 / −2147483648 | – | GREEN + `$2,147,483,647` / GREEN + `$-2,147,483,648` |
| duration | n = 1 | (size 0x40, id 0x9d59ec8a, 1) → `minute` | `1 minute` |
| duration | n = 45 | (size 0x40, id 0x38e8ba93, 45) → `minutes` | `45 minutes` |
| duration | n = 0 / −1 | (id 0x38e8ba93) → `minutes` | `0 minutes` / `-1 minutes` |
| duration | n = 5 | (size 0x40, id 0x38e8ba93, 5) → `5 Min.` (has a digit) | `5 Min.` (unchanged) |
| duration | n = 1 | native 38 absent → empty | `1 ` (number and one space) |
| goal | goal id 0x2005, count 3 | (size 0x100, id 0x2005, 3) → G | G |
| goal count | kind 0x5c494554, count 3 | (size 0x80, id 0x4afc6214, 3) → `x3` | `x3` |
| goal count | other kind, count −12 / 12345 / −2147483648 | – (no call) | `-12` / `12345` / `-2147483648` |
| time left | id 7, active 7, started 3720 s ago | `u3x_mission_time_text` gets t = 82680 | what it wrote |
| time left | id 5, active 7 | – | answer not set |
| time left | id 0, no profile | `u3x_mission_time_text` gets t = 0 | what it wrote |
| 0x12345 | any | – | answer not set |

### 9.3 Row icons (level 9; mission ids and required levels as given)

| Id | Required | Active | Completed | Image slot | Icon |
|---|---|---|---|---|---|
| 5 | 10 | 0 | no | 0 | none |
| 5 | 10 | 5 | no | 0 | star |
| 5 | 10 | 5 | yes | 0 | check |
| 7 | 30 | 0 | no | 0 | locked |
| 7 | 30 | 7 | no | 0 | star |
| 0 | 1 | 0 | no | 0 | star |
| 0 | 1 | 3 | no | 0 | none |
| 0x3ff | 75 | 0 | yes | 0 | check |
| 0x3ff | 75 | 0 | no | 0 | locked |
| 5 | 10 | 5 | no | 1 | none |
| 7 | 30 | 0 | no | 0, icon missing from the UI table | none |
| 0x400 | −5 | 0 | – | 0 | none |

### 9.4 Value queries (word 0xe before = 0x7777)

| Id | Active | Progress | Completed | No profile | 0xe0bf7062 | 0x4bdd7c07 (goal) | 0x63f35e57 | 0x464129ab | other id |
|---|---|---|---|---|---|---|---|---|---|
| 5 (goal 3) | 5 | 2 | no | – | 1 | 3 | 2 | 0 | 0x7777 |
| 7 (goal −12) | 5 | 2 | no | – | 0 | −12 | 0 | 0 | 0x7777 |
| 0 (goal 12345) | 0 | 2 | no | – | 1 | 12345 | 0 | 0 | 0x7777 |
| 0 (goal 12345) | – | – | – | yes | 1 | 12345 | 0 | 0 | 0x7777 |
| 0x3ff (goal 1000) | 0 | 0 | yes | – | 0 | 1000 | 0 | 1 | 0x7777 |

### 9.5 Set, selection and counts (sets: 0 = 5 missions, 1 = empty, 2 = 2 missions)

| Situation | Request | Result |
|---|---|---|
| missions page, tab 0, shown 0, selected 3 | op 5 | word 1 = 3 |
| missions page, tab 0 | op 6 | word 1 = 4 |
| missions page, tab 0x102fc82e, shown 0 | op 6 | shown 1, object +0x100c = 1, word 1 = −1 |
| missions page, tab 0x35fa8d17, shown 0, selected 1 | op 6 | shown 2, selected 0, word 1 = 1 |
| missions page, tab 0x35fa8d17, shown 2, selected 1 | op 5 | selected stays 1, word 1 = 1 |
| missions page, tab 0x999, shown 2, selected 1 | op 5 | shown 0, selected 0, word 1 = 0 |
| other page, shown 2, selected 1 | op 6 | shown 2, object +0x100c = 2, selected 1, word 1 = 1 |
| table has 1 set, tab 0x35fa8d17 | op 6 | word 1 = −1, object +0x100c = 2, text buffer untouched |
| any | op 10, row −7 | selected = −7 |
| any | op 9 | text buffer emptied, nothing else |

### 9.6 Click (set 0: ids 5, 7, 0, 0x3ff, 0x400; word 1 = 0 unless stated)

| Selected | Active | Native 39 | Result |
|---|---|---|---|
| 0 (id 5) | 5 | – | cancel dialog; native 39 not asked |
| 0 (id 5) | 0 | allows | take, none active |
| 0 (id 5) | 7 | allows | take, another active |
| 0 (id 5) | 7 | low byte 0 (e.g. 0x100) | nothing |
| 0 (id 5) | 0 | null | nothing |
| −1 or 5 | 0 | allows | nothing; native 39 not asked |
| 1 (id 7), word 1 = 3 | 0 | allows | take, none active (asked with mission id 7) |
| 2 (id 0) | 0 | – | cancel dialog |

### 9.7 Take (set 0 as in 9.6; profile before: active 99, progress 4, start 555)

| Row | can | Completed | clock | Result | active / progress / start after |
|---|---|---|---|---|---|
| 1 (id 7) | allows | no | 1700000000 | 1 | 7 / 0 / 1700000000 |
| 1 | low byte 0 | no | any | 0 | 99 / 4 / 555 |
| 1 | allows | yes (id 7) | any | 0 | 99 / 4 / 555 |
| 1 | allows | no | null | 1 | 7 / 0 / 555 |
| 1 | allows | no | 0x1234567890 | 1 | 7 / 0 / 0x34567890 |
| 4 (id 0x400) | allows | (never) | 1 | 1 | 0x400 / 0 / 1 |
| 5 (= count) | allows | – | any | 0 | unchanged |
| any; `profile`, `set` or `can` null | – | – | any | 0 | unchanged |

## 10. Helper build constraints

- The code is appended to `u3x_fixes.cpp` (freestanding C++20, built with the flags in `CONVENTIONS.h`: no library,
  no exceptions, no RTTI, no jump tables, no SSE, no heap). No `snprintf` or other library calls: write the decimal
  and thousands-comma formatting yourself.
- Every function `U3X_FN`; every constant text and the three texture names in `U3X_RO` arrays; no string literal
  anywhere else (the file's default sections are not allowed to receive code or data). No floats. No static table of
  game values (the ids above are single constants; icon ids come from names at run time).
- The two entry points are `extern "C"` with the exact signatures of section 2. Put internals in your own namespace
  (not `g26`, which the remaining G26 functions of section 3 keep using) inside an anonymous namespace.
- The text buffer at `s` + 0x2c80 is shared; write nothing outside it. The texts this group composes itself are at
  most 28 bytes with the NUL; game texts are bounded by the size passed to `u3h_text_num` / written by
  `u3x_mission_time_text` (at most 64 bytes).

## 11. Kept functions

These functions of the group stayed as they were (`../reimpl2/G26/part.cpp`). Section 3 says what they answer. More on
three of them:

- `u3x_mission_seconds_left`: the window is 24 hours (86400 seconds) from the start time in the profile (u32 at +0x1868),
  by the clock of the PC in seconds. A clock that reads earlier than the start gives the whole window; 0 without a
  profile, a start time or a clock.
- `u3x_mission_time_text`: the text depends on which numbers are needed and on singular and plural. With h hours and m
  minutes, "one" = exactly 1:

  | Hours | Minutes | Text id | Numbers |
  |---|---|---|---|
  | 0 | one | 0x9d59ec8a | m |
  | 0 | any other | 0x38e8ba93 | m |
  | one | 0 | 0x669b8ea8 | h |
  | more | 0 | 0x5879aefb | h |
  | one | one | 0x7ce24100 | h, m |
  | one | more | 0x422d0b5d | h, m |
  | more | one | 0xe8f6e6ab | h, m |
  | more | more | 0x6093ed1f | h, m |

  The texts with one number go through the number fix `u3x_x79_num`, because some of them hold no digit.
- `u3x_player_level`: a debug override (image 0x17d7abc, value = level + 1) comes before the profile's rank word.
