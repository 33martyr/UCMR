# G22. Rank level, XP thresholds, profile box, Records legacy picture, post-match challenges

The code: `../reimpl2/G22/redone.cpp`, written from this text only. Section 10 describes the functions of the group
that stayed as they were.

Behaviour description. Rules are stated as outcomes; the code may have any shape (other
branches, other helper functions, other order of work) as long as every rule and example holds. Numbers prefixed 0x
are hexadecimal; "word n" of an `int32_t` request is the 32-bit word at byte offset 4·n; all values are little-endian.
"Image X" means the address `base + X`.

## 1. Purpose

PS3 1.19 raised the Legacy (prestige) cap from 3 to 5 and made the XP curve depend on the profile's legacy level. The
PS4 game has neither. Other parts of the helper already provide the legacy-scaled threshold and level functions
(section 3). This group puts them to use:

- **Thunk answers.** The builder replaces six level / threshold functions of the PS4 game with thunks; the helper
  answers each one (current level, level of an XP amount, tier, XP gate, rank word of a profile, two thresholds).
- **Profile box.** The three numbers and three texts of the profile box that depend on XP thresholds.
- **Records list.** The icon of the Legacy row becomes the "prestige back" picture of the player's legacy level; every
  other request of that list goes to the game's own list source.
- **Post-match challenges.** One challenge counter of a user, the win challenge of each game type, and the co-op map
  counters plus the co-op difficulty challenges.

## 2. What the new code must provide

All are `extern "C"`, `U3X_FN`, with exactly these names and signatures:

| Function | Signature | Called by |
|---|---|---|
| current level | `int32_t u3x_lg_cur_level(uintptr_t base, void *s, uint32_t user)` | nothing outside this group; it stays exported (other files declare it) |
| thunk answers | `int u3x_legacy_kind(uintptr_t base, void *s, uint64_t *ev, int kind)` | the C part's profile event entry, only for `kind` 60..65 and only with `base` ≠ 0 |
| profile box | `int u3x_lg_profile_box(uintptr_t base, void *s, int32_t *event)` | the C part's profile box source, for every tagged request except operations 21 and 1; a result of 0 lets the game's own box source run |
| Records list | `int u3x_records_source(uintptr_t base, int32_t *event, void *s)` | the C part's chain of list sources, for every list request; a result of 0 passes the request on to the next source |
| challenge counter | `void u3x_pm_challenge(uintptr_t base, void *s, uint32_t u, uint32_t id, int32_t v, int bit)` | the post-match handler (per user), another group's net-command effect, and this group |
| win challenge | `void u3x_pm_365c5c(uintptr_t base, void *s, uint32_t u, int32_t mine, int32_t theirs)` | the post-match handler, after a won match |
| co-op challenges | `void u3x_pm_365da8(uintptr_t base, void *s, uint32_t u, uint32_t map, int32_t a3)` | the post-match handler, after a completed co-op game |

Everything else (menu user, box XP, number texts, map counters) is internal and free in shape and name.

Arguments as the callers pass them:

- `user`, `u`: local user index, 0 or 1.
- `ev` (thunk answers): four u64 words. Words 0..2 are the first three integer arguments of the replaced game function,
  word 3 receives the answer. Only the low 32 bits of an argument word count, except kind 64's ev[0], which is a full
  64-bit profile pointer; an answer is stored zero-extended to 64 bits.
- `event`: one data-source request (section 4.4).
- `id`: challenge stat number; `v`: amount (may be negative); `bit`: 0 = add `v`, non-zero = set the bit of the current
  map.
- `mine`, `theirs`: the two teams' scores, sign-extended from 16 bits.
- `map`: the u32 at +0xb8 of the current net game's definition record (not masked). `a3`: a 16-bit match value,
  zero-extended.
- The post-match handler has already read and written user `u`'s record before it calls `u3x_pm_365c5c` or
  `u3x_pm_365da8`, so the profile of `u` exists and its record is not in the reset state of 3.1 (a null test is allowed
  but never needed).

## 3. Existing project functions the new code may call

Declare the ones you use in your own `extern "C"` block (a repeated declaration is harmless). Do not reimplement them.
"Pure" = no effect on anything the game or this spec can observe; how often and in which order a pure function is
called is free.

**C part exports:**

| Declaration | Contract |
|---|---|
| `uint8_t *u3h_lg_profile(uintptr_t base, uint32_t user);` | profile object of `user` (pointer at image 0x17dd610 plus `user`·0x7b00), or null when that pointer is null. Pure. |
| `const char *u3h_text(uintptr_t base, void *s, uint32_t id);` | the localized text of a text id; never null. Pure. |
| `void u3h_set_text(int32_t *ev, const char *t);` | stores `t` as the request's text answer (the pointer at byte 0x40). |
| `int u3h_gate_closed(uintptr_t base, int32_t *ev);` | 0 while multiplayer is active (u8 at image 0x17d5c61 ≠ 0). Otherwise it answers the request itself (empty text) and returns non-zero. Has effects: call it exactly once per request that carries the Records tag, never for other requests. |

**Kept G22 functions and other groups' functions** (in `u3x_fixes.cpp`):

| Declaration | Contract |
|---|---|
| `uint8_t *u3x_lg_rec(uintptr_t base, void *s, uint8_t *p);` | **the record getter**: returns `p` + 0x248, the profile's multiplayer record. When the profile is loaded (u32 at `p` + 0x7ae8 = 3), the multiplayer-active byte (image 0x17d5c61) is 0 and the net error byte (image 0x17d5c80) is non-zero, it first resets the record to its defaults and sets the load state to 2 (so a second call does nothing). Every record value this group reads or changes is taken through it. |
| `int32_t u3x_lg_thresh(void *s, int32_t level, int32_t legacy);` | XP threshold of `level` (index limited to the table: below 0 gives the first entry, above the last gives the last) at `legacy` (scaled ×2.5 at legacy 4, ×5 at legacy 5, unscaled otherwise); 0 when the XP table (script symbol 0xc85e199d) is missing. Diagnostics only otherwise. |
| `int32_t u3x_lg_from_xp(uintptr_t base, void *s, int32_t xp, int32_t legacy);` | level (0-based) of `xp` on the curve of `legacy`; 0 when the XP table is missing; capped at 50 on demo titles. Diagnostics only otherwise. |
| `int32_t u3x_xp_percent(int32_t low, int32_t high, int32_t xp);` | progress in percent between two thresholds (0 when `xp` < `low` or `high` = `low`). Pure. |
| `uint32_t u3x_rank_bits(const uint8_t *rec, uint32_t star_old);` | bit 31 = 1 when the low five bits of the u32 at `rec` + 0x1624 are all set, else bit 0 of `star_old`; bit 30 = 1 when the u32 at `rec` + 0x1f1c ≠ 0; other bits 0. Pure. |
| `uint32_t u3x_rank_word(int32_t level, uint32_t legacy, uint32_t badge_bits);` | `badge_bits` OR (`level` AND 0xffff) OR ((`legacy` AND 0x3fff) << 16). Pure. |
| `void u3x_legacy_back_name(char *out, char *end, int32_t legacy);` | writes "ranks/prestige-back-" followed by `legacy` in signed decimal, NUL-terminated, never writing past `end` (needs `end` − `out` ≥ 31 for every value). Pure apart from `out`. |
| `void u3x_image_answer(int32_t *ev, void *texture);` | makes the request an image answer of `texture`. |
| `uint8_t *u3x_sym_table(void *s, uint32_t id);` | data of a script symbol, or null. Pure. |
| `const uint8_t *u3x_challenge_entry(const uint8_t *table, int32_t number);` | the entry of challenge `number` in the challenge definitions, or null (also for a null table). Pure. Entry + 0x20: u32, non-zero = the challenge is active. |
| `int u3x_n32_records(uintptr_t base);` | non-zero while the Records list shows its online rows plus one extra row although the LAN byte is set ("extra-row mode"). Pure. |
| `int u3x_n32_call(uintptr_t base, int32_t *ev, void *s, void (*native)(int32_t *));` | answers a Records request in extra-row mode (it calls `native` itself where needed); 1 = answered, 0 = not its request (it then did nothing). |
| `uint8_t *u3x_pm_ngentry(uintptr_t base, void *s);` | definition record of the current net game, or null. Pure. Record + 0xb8: u32 whose low six bits are the map index. |
| `int32_t u3x_pm_type(uintptr_t base, void *s);` | game type of the current net game; 0 when there is none. Pure. |
| `int u3x_pm_coop(uintptr_t base, void *s);` | non-zero when the current net game is a co-op game. Pure. |

Shared tools from `reimpl2/CONVENTIONS.h`: `rd<T>`, `at<T>`, `game_call<R>`, `ext_ea()`, `U3X_FN`, `U3X_RO`.

## 4. Records and layouts

### 4.1 Profile object (from `u3h_lg_profile`) and its multiplayer record

| Profile offset | Type | Meaning |
|---|---|---|
| 0x248 | 0x2828 bytes | the multiplayer record (always reached through `u3x_lg_rec`) |
| 0x7ae8 | u32 | load state; 3 = loaded |
| 0x7afc | u8 | non-zero: no challenge counting for this profile |

| Record offset | Type | Meaning |
|---|---|---|
| 0x4fc | s32 | "box XP": the XP the profile box shows and the XP gate tests |
| 0x500 | s32 | "level XP": the XP the level is computed from |
| 0x1618 | s32 | legacy level |
| 0x1624 | u32 | co-op adventure bits ("co-op word") |
| 0x1630 + 4·m | u32 | games completed on co-op map m, m = 0x00..0x1f |
| 0x1cdc + 4·(m − 0x20) | u32 | the same for m = 0x20..0x3f |
| 4·n + 8 | u32 | counter of challenge stat n, n = 0x755..0x795 (record + 0x1d5c .. 0x1e5c) |
| 0x1f1c | u32 | non-zero: the profile shows the ND paw |

All counters are 32-bit and wrap.

### 4.2 Game data

| Image offset | Type | Meaning |
|---|---|---|
| 0x17bde75 | u8 | non-zero: the menu acts for user 1 |
| 0x17bf714 | u32 | otherwise the menu's user index. **Menu user** = 1 when the u8 at 0x17bde75 ≠ 0, else this word |
| 0x17d5c60 | u8 | LAN byte |
| 0x17d5c61 | u8 | multiplayer-active byte |
| 0x17d5c98 | s32 | net word: non-zero lets challenges count outside co-op |
| 0x17d1a84 | u8 | non-zero: challenges do not count |
| 0x17d1aa8 | u32 | co-op difficulty step ("X") |
| 0x17d7abc | s32 | debug level override; non-zero = level + 1 |
| 0x17c3a45 | u8 | tier flag (kind 62) |
| 0x17f3180 + 4·user | u32 | "new item" flags of a user |
| 0x13a65f0 | 3 rows of 16 bytes | Records rows in LAN mode: row + 8 = u32 action id, row + 12 = u32 "new" mask |
| 0x13a6620 | 5 rows of 16 bytes | Records rows online, same layout |
| 0x1b31128 | object | texture dictionary (first argument of native 20) |
| 0x1b676f0 | text | the static buffer the game's formatter writes |

Game functions (called with `game_call`):

| Image offset | Call | Meaning |
|---|---|---|
| 0x11f2e30 | `(uint32_t id)` → pointer or null | script symbol value lookup. Pure. |
| 0xf32080 | `(char *buffer, int32_t size, int32_t value)` | writes `value` as plain decimal text |
| 0xf31e60 | `(char *buffer, int32_t size, int32_t value)` | writes `value` with the game's thousands separators |
| 0x62aa60 | `(const char *format, ...)` | printf-style formatting into the static buffer at image 0x1b676f0. Variadic: call it through a variadic function type |
| 0x76e460 | `(int32_t *request)` | the game's own Records list source |

State object `s`: the pointer at `s` + 928 is "native 20", the game's texture lookup `void *(*)(void *dictionary, const
char *name)`: returns the texture or null; a miss queues the texture's load (so a later call can succeed). The pointer
may be null.

### 4.3 Thunk words `ev` (u64 each)

| Kind | Replaces | In | Out |
|---|---|---|---|
| 60 | current level | ev[1] = user | ev[3] |
| 61 | level of an XP amount | ev[1] = XP (s32), ev[2] = legacy (s32; −1 = the menu user's) | ev[3] |
| 62 | tier | – | ev[3] |
| 63 | XP gate | ev[1] = user, ev[2] = amount (u32) | ev[3] |
| 64 | rank word of a profile | ev[0] = profile object pointer, all 64 bits (never null) | ev[3] |
| 65 | two thresholds | ev[0] = level (s32) | ev[1], ev[2] (ev[3] untouched) |

### 4.4 Data-source request `event`

| Field | Type | Meaning |
|---|---|---|
| word 0 | s32 | operation (compare all 32 bits: 0x10004 is not operation 4) |
| word 1 | s32 | profile box: text id (operation 2). Records: row index, taken as u32 |
| word 0xe | s32 | profile box: the answer of a value request (operation 0xb) |
| word 0x13 | u32 | profile box: id of the value asked (operation 0xb) |
| word 0x14 | s32 | Records: image slot (operation 4); only slot 0 is ours |
| word 0x15 | s32 | profile box: text sub index (operation 2); only 0 is ours |
| byte 0x40 | pointer | the text answer |
| byte 0x98 | pointer | the source descriptor; its u32 at +0x1c is the source tag. Records tag: 0x4c414ec7 |

### 4.5 Diagnostic words (u32 `ext_ea()[k]`, wrapping)

| Word | Rule |
|---|---|
| ea[1] | read only: bit 0 set = the Legacy 4/5 feature is off for the profile box |
| ea[28] | +1 per call of `u3x_lg_cur_level` from outside the group. Level evaluations inside the other entry points may add to it or not (free) |
| ea[29], ea[30], ea[31] | written by `u3x_lg_from_xp` / `u3x_lg_thresh`; their values after a request are free |
| ea[32] | +1 per profile box request answered (result 1) |
| ea[33] | +1 per Legacy row picture answered |
| ea[34] | +1 per kind 65 answer |
| ea[35] | +1 per kind 64 answer |
| ea[57] | +1 per challenge attempt (every call of `u3x_pm_challenge`, and every attempt made by the two post-match functions), and +0x10000 per attempt that updates a counter |

No other ea / eb word is written by this group.

## 5. Texts and ids

Helper texts (in `U3X_RO` arrays): the two formats `|@Cffcece7c|%s` and `|@Cffcece7c|%s %s` (a colour escape, the
number, and for the second a space and the label).

| Id | Meaning |
|---|---|
| 0x4c4594db | profile box value: percent inside the level |
| 0xdaf38e1e | profile box value: box XP below this level's threshold |
| 0x771d7cb7 | profile box value: nothing left to the next level |
| 0x38ece8ef | profile box text: this level's threshold |
| 0x05134917 | profile box text: next level's threshold |
| 0xe607d83d | profile box text: XP to go |
| 0x9f5e40e4 | text id of the label "XP" |
| 0x235a194e | text id of the "maximum" text |
| 0xa0bacf62 | action id of the Legacy row in the Records rows |
| 0x6426ff70 | script symbol of the tier value |
| 0xb630d01c | script symbol of the challenge definitions |

## 6. Rules

### 6.1 Common terms

- **Record values.** Every value read from a record is the value after `u3x_lg_rec` was applied to that profile, so a
  record that meets the reset condition is reset first and its default values are used. A loaded profile's record is
  reached (and so reset when the condition holds) by exactly these requests; no other request of this group may
  reset a record (the direct counter writes of 6.7 and 6.8 also take the record through the getter, on records the
  caller has already reached):

  | Request | Profile reached |
  |---|---|
  | `u3x_lg_cur_level` with override 0 | `user`'s |
  | kind 60 | as `u3x_lg_cur_level` |
  | kind 61 with legacy −1 | the menu user's |
  | kind 63 with amount ≠ 0 | `user`'s |
  | kind 64 | the given profile |
  | kind 65 | the menu user's |
  | profile box request that is answered (result 1) | the menu user's |
  | challenge attempt that passes all conditions of 6.6 | `u`'s |

  (Kind 62 and the Records list run only while the multiplayer-active byte is set, when no reset can happen.) A
  challenge attempt that passes all conditions reaches the record also in bit mode when there is no net game record.
  How often the getter is applied is free.
- **Legacy of a profile**: record + 0x1618. **Box XP of a profile**: 0 when the profile is not loaded, else record
  + 0x4fc.
- **Current level of a user** (= `u3x_lg_cur_level`): override − 1 (32-bit wrap) when the debug override is non-zero;
  else 0 when the user has no profile; else `u3x_lg_from_xp(base, s, XP, legacy of the profile)` where XP = the level
  XP when the profile is loaded, 0 when it is not.
- **T(n)** = `u3x_lg_thresh(s, n, legacy of the menu user's profile)`; n + 1 wraps at 32 bits.

### 6.2 `u3x_lg_cur_level`

Returns the current level of `user`; ea[28] += 1 on every call.

### 6.3 `u3x_legacy_kind`

Kinds 60..65: answer as below, return 1. Any other kind: return 0, nothing changes.

| Kind | Answer |
|---|---|
| 60 | ev[3] = current level of user (low 32 bits of ev[1]) |
| 61 | ev[3] = `u3x_lg_from_xp(base, s, XP, L)`; XP = low 32 bits of ev[1]; L = low 32 bits of ev[2], except that −1 means the legacy of the menu user's profile (0 when there is none) |
| 62 | ev[3] = 1 while the multiplayer-active byte is 0. Otherwise the tier symbol's value is looked up (0x11f2e30 with 0x6426ff70): when found, ev[3] = the u32 it points to; when not, ev[3] = 2 if the current level of user 0 is below 10 (signed) and the tier flag ≠ 0, else 1 |
| 63 | ev[3] = 1 when amount (low 32 bits of ev[2]) = 0. Otherwise, with B = box XP of user's profile (0 without a profile), both as u32: ev[3] = 0 when amount > B, or when B < `u3x_lg_thresh(s, current level of user, 0)` (unscaled threshold, compared as u32); else 1. The current level is needed only when amount ≠ 0 and amount ≤ B |
| 64 | with P = the profile at ev[0]: level = `u3x_lg_from_xp(base, s, level XP of P, legacy of P)`, where the level XP is used **whatever the load state**. ev[3] = level AND 0xffff, OR (legacy AND 0x3fff) << 16, OR bit 30 when the paw word ≠ 0, OR bit 31 when the low five bits of the co-op word are all set **or** bits 24..28 of it are all set. (Equal to `u3x_rank_word(level, legacy, u3x_rank_bits(record, 1 when bits 24..28 are all set, else 0))`.) ea[35] += 1 |
| 65 | ev[1] = T(low 32 bits of ev[0]), ev[2] = T(that + 1), with T at the legacy of the menu user's profile (0 when there is none); ev[3] unchanged. ea[34] += 1 |

Words not listed as written keep their values.

### 6.4 `u3x_lg_profile_box`

Returns 0 with no effect when any of these holds (the tests are independent; make them in any order):

- the menu user has no profile;
- operation 2 and word 1 is not 0x38ece8ef, 0x05134917 or 0xe607d83d;
- operation 2 and word 0x15 ≠ 0;
- operation 0xb and word 0x13 is not 0x4c4594db, 0xdaf38e1e or 0x771d7cb7;
- word 0 is neither 0xb nor 2;
- bit 0 of ea[1] is set.

Otherwise it answers, ea[32] += 1, returns 1. L = current level of the menu user, XP = box XP of the menu user's
profile (s32).

Value requests (answer in word 0xe):

| Value id | Answer |
|---|---|
| 0x4c4594db | `u3x_xp_percent(T(L), T(L + 1), XP)` |
| 0xdaf38e1e | 1 when XP < T(L) compared as **u32**, else 0 |
| 0x771d7cb7 | 1 when T(L + 1) ≤ XP compared as **s32**, else 0 |

Text requests (answer through `u3h_set_text`). "Number text" = the game's number function writing into a buffer of
0x20 bytes, called with (buffer, 0x20, value); "formatted" = the game's formatter called with the format, the number
text and (for the two-placeholder format) `u3h_text(base, s, 0x9f5e40e4)` as the label; the answer is then the
pointer image 0x1b676f0.

| Text id | Answer |
|---|---|
| 0x38ece8ef | plain number text (0xf32080) of T(L), formatted with `|@Cffcece7c|%s` |
| 0x05134917 | grouped number text (0xf31e60) of T(L + 1), formatted with `|@Cffcece7c|%s %s` |
| 0xe607d83d | when T(L + 1) ≤ XP (s32): the pointer `u3h_text(base, s, 0x235a194e)`, and neither number function nor formatter is called. Otherwise the grouped number text of T(L + 1) − XP (32-bit wrapping difference, as s32), formatted with `|@Cffcece7c|%s %s` |

Each answered text request makes exactly one number-function call and one formatter call, except the "maximum" case
(none).

### 6.5 `u3x_records_source`

- Descriptor pointer null, or its tag ≠ 0x4c414ec7: return 0, nothing else (no gate call).
- Otherwise `u3h_gate_closed` is called once; non-zero: return 1, nothing else.
- Otherwise the request is answered and the result is 1, in one of three ways:

**Legacy row picture** — when all of these hold (the tests are independent, except that the "new" mask test needs the
table row of the second test; make them in any order otherwise):

- the menu user has a profile;
- the request's row (below) is a row of the table and its action id is 0xa0bacf62;
- the menu user's "new item" flags AND that table row's "new" mask = 0;
- word 0 = 4 and word 0x14 = 0.

Row lookup: E = `u3x_n32_records(base)` (extra-row mode). Table = the LAN rows (3) when the LAN byte ≠ 0 and E = 0, else the
online rows (5). Request row r = word 1 as u32:

| E | r | Table row |
|---|---|---|
| 0 | 0 .. count − 1 | r |
| 0 | ≥ count (also any "negative" r) | none |
| ≠ 0 | 0..3 | r |
| ≠ 0 | 4 | none |
| ≠ 0 | 5 | 4 |
| ≠ 0 | ≥ 6 | none |

Then, with legacy = legacy of the menu user's profile and name = "ranks/prestige-back-" + legacy in signed decimal:
when native 20 is not null it is called once with (image 0x1b31128, name), for **every** legacy value (a miss queues
the load). When it returned a texture and 1 ≤ legacy ≤ 5: `u3x_image_answer(event, texture)` and ea[33] += 1.
Otherwise the request is left exactly as it came. Neither `u3x_n32_call` nor the game source is called.

**Extra-row mode** — not a Legacy row picture, E ≠ 0, and `u3x_n32_call(base, event, s, game source)` returns non-zero:
nothing else (the game source is not called by this function).

**Game source** — every other case: the game source (image 0x76e460) is called once with the request. (In extra-row mode
`u3x_n32_call` was asked first and declined.)

### 6.6 `u3x_pm_challenge`

ea[57] += 1 on every call. The attempt updates a counter only when all of these hold (the tests are independent,
except that the entry test needs the definitions; make them in any order otherwise):

- the u8 at image 0x17d1a84 is 0;
- the net word (image 0x17d5c98) ≠ 0, or `u3x_pm_coop(base, s)` ≠ 0;
- 0x755 ≤ `id` ≤ 0x795;
- user `u` has a profile and its u8 at +0x7afc is 0;
- the challenge definitions (`u3x_sym_table(s, 0xb630d01c)`) exist, and `u3x_challenge_entry(definitions, id − 0x755)`
  is an entry whose u32 at +0x20 ≠ 0.

When they hold, the counter is the u32 at record + 4·`id` + 8 of `u`'s profile:

| `bit` | Effect | ea[57] |
|---|---|---|
| 0 | counter += `v` (32-bit wrap; `v` may be negative) | += 0x10000 |
| ≠ 0, `u3x_pm_ngentry` null | counter unchanged | unchanged |
| ≠ 0, net game record present | m = low six bits of its u32 at +0xb8; when m < 32, bit m of the counter is set; m = 32..63 sets nothing. `v` is ignored | += 0x10000 (also when m ≥ 32) |

When any condition fails nothing changes except ea[57] += 1.

### 6.7 `u3x_pm_365c5c` (win)

T = `u3x_pm_type(base, s)` (0 when there is no current net game). Each listed stat gets one challenge attempt (6.6)
with `v` = 1, `bit` = 0; the attempts are independent, so their order is free.

| T | Stats attempted |
|---|---|
| 0 | 0x76f |
| 1 | 0x77c |
| 2 | 0x768; also 0x776 when `mine` = 5 and `theirs` = 0 |
| 10 | 0x777 |
| 0xf | 0x780 |
| 0x13 | none; instead the counter of stat 0x75c (record + 0x1d78) of `u` += 1 directly, with none of the conditions of 6.6 and no ea[57] change |
| any other | none |

### 6.8 `u3x_pm_365da8` (co-op)

- Map counter of `u` (unsigned `map`): < 0x20 → record + 0x1630 + 4·`map` += 1; 0x20..0x3f → record + 0x1cdc +
  4·(`map` − 0x20) += 1; ≥ 0x40 → nothing.
- With T = `u3x_pm_type(base, s)` and X = the co-op difficulty step (u32, compared unsigned), these challenge attempts
  are made (order free):

| T | a3 = 0: add-mode attempts (`v` = 1) | X = 4, any a3: bit-mode attempt |
|---|---|---|
| 0xb | 0x75d when X ≥ 2; 0x769 when X ≥ 3; 0x773 when X ≥ 4 | 0x77f |
| 0x11 | 0x76a when X ≥ 3; 0x77b when X ≥ 4 | 0x771 |
| 8 | 0x75e when X ≥ 2 | none |
| any other | none | none |

With a3 ≠ 0 there are no add-mode attempts.

## 7. Edge cases

| Situation | Outcome |
|---|---|
| override 0x80000000 | current level 0x7fffffff (kind 60: ev[3] = 0x7fffffff) |
| override −3 | current level −4 (kind 60: ev[3] = 0xfffffffc) |
| XP table missing | every level 0, every threshold 0; kind 63 answers 1 once amount ≤ box XP |
| kind 61, ev[2] = 0x00000001ffffffff | low 32 bits are −1: the menu user's legacy is used |
| kind 61 with legacy −1 and no profile | legacy 0 |
| kind 63, box XP −1 (= 0xffffffff as u32), amount 0xffffffff | amount ≤ box XP; answer from the threshold test |
| kind 63 on a profile that is not loaded | box XP 0: any amount ≠ 0 gives 0 |
| kind 64 on a profile that is not loaded | the level XP is still used |
| kind 64, legacy −1 | legacy field 0x3fff |
| kind 65, ev[0] = 0x7fffffff | ev[1] = T(0x7fffffff) (last threshold), ev[2] = T(−0x80000000) (first threshold) |
| profile box, menu user's profile not loaded | XP = 0 and the level XP counts as 0 |
| Records: native 20 null on a Legacy row | return 1, request unchanged, game source not called |
| Records: Legacy row, legacy 0, 6, 12 or −1 | lookup made with that name ("…-0", "…-6", "…-12", "…--1"); request unchanged |
| Records: operation 0x10004 or image slot 1 on the Legacy row | game source |
| challenge `id` 0x754 or 0x796 | only ea[57] += 1 |
| bit mode, map word 0x43 | bit 3 set (only the low six bits count) |
| win with no current net game | type 0: stat 0x76f attempted |
| co-op `map` 0xffffffff or 0x40 | no map counter; the challenges still run |

## 8. Examples

Worked out with stand-ins for the game. XP table for all examples unless stated: thresholds
0, 1000, 3000, 6000, 10000, 15000 (6 levels). At legacy 4 they are 0, 2500, 7500, ...; at legacy 5 0, 5000, 15000, ...
Profiles are loaded and no reset condition holds unless stated.

### 8.1 Current level (`u3x_lg_cur_level`, kind 60)

| Override | Profile | Load state | Level XP | Legacy | Result |
|---|---|---|---|---|---|
| 0 | yes | 3 | 0 | 0 | 0 |
| 0 | yes | 3 | 999 | 0 | 0 |
| 0 | yes | 3 | 1000 | 0 | 1 |
| 0 | yes | 3 | 14999 | 0 | 4 |
| 0 | yes | 3 | 15000 | 0 | 5 |
| 0 | yes | 3 | 99999 | 0 | 5 |
| 0 | yes | 3 | 2499 | 4 | 0 |
| 0 | yes | 3 | 2500 | 4 | 1 |
| 0 | yes | 3 | 4999 | 5 | 0 |
| 0 | yes | 3 | 5000 | 5 | 1 |
| 0 | yes | 3 | 5000 | 3 | 2 |
| 0 | yes | 2 | 5000 | 4 | 0 |
| 0 | none | – | – | – | 0 |
| 1 | yes | 3 | 5000 | 0 | 0 |
| 7 | yes | 3 | 5000 | 0 | 6 |
| 0 | yes, reset condition | 3 | 5000 | 5 | 0 (record reset, load state now 2) |

### 8.2 Thunk answers

| Kind | Inputs | ev[3] (others) |
|---|---|---|
| 60 | ev[1] = 0xffffffff00000001, user 1 level XP 6500 | 3 |
| 61 | ev[1] = 5000, ev[2] = 0 | 2 |
| 61 | ev[1] = 5000, ev[2] = 4 | 1 |
| 61 | ev[1] = 0xabcd00001388, ev[2] = 0xffffffffffffffff, menu user legacy 4 | 1 |
| 61 | ev[1] = 5000, ev[2] = 0xffffffff, no profile | 2 |
| 61 | ev[1] = 0xffffffff (XP −1), ev[2] = 0 | 5 |
| 62 | MP byte 0 | 1 |
| 62 | MP byte 1, symbol value 7 | 7 |
| 62 | MP byte 1, symbol value 0 | 0 |
| 62 | MP byte 1, no symbol, user 0 level 9, flag 1 | 2 |
| 62 | MP byte 1, no symbol, user 0 level 10, flag 1 | 1 |
| 62 | MP byte 1, no symbol, level 0, flag 0 | 1 |
| 63 | amount 0 | 1 |
| 63 | amount 500, box XP 400 | 0 |
| 63 | amount 500, box XP 500, level XP 500 (level 0) | 1 |
| 63 | amount 500, box XP 999, level XP 1000 (level 1, threshold 1000) | 0 |
| 63 | amount 500, box XP 1000, level XP 1000 | 1 |
| 63 | amount 500, box XP 2400, level XP 2600, legacy 4 (level 1; unscaled threshold 1000) | 1 |
| 63 | amount 500, box XP 14000, level XP 999999 (level 5, threshold 15000) | 0 |
| 63 | amount 500, box XP −1, level XP 1000 | 1 |
| 63 | amount 500, box XP 999, level XP 1000, no XP table | 1 |
| 63 | amount 500, load state 2 | 0 |
| 63 | amount 500, no profile | 0 |
| 64 | level XP 6500, legacy 0, co-op 0, paw 0 | 0x3 |
| 64 | load state 2, level XP 6500, legacy 3 | 0x30003 |
| 64 | level XP 15000, legacy 5 | 0x50002 |
| 64 | level XP 75000, legacy 5 | 0x50005 |
| 64 | level XP 6500, legacy 2, co-op 0x1f | 0x80020003 |
| 64 | level XP 6500, legacy 2, co-op 0x1f000000 | 0x80020003 |
| 64 | level XP 6500, legacy 2, co-op 0x0f00000f | 0x20003 |
| 64 | level XP 6500, legacy 2, co-op 0x3e, paw 7 | 0x40020003 |
| 64 | level XP 6500, legacy 0x4001 | 0x10003 |
| 64 | level XP 6500, legacy −1 | 0x3fff0003 |
| 64 | level XP 6500, legacy 2, reset condition | 0 (record reset) |
| 65 | ev[0] = 2, legacy 0 | unchanged (ev[1] = 0xbb8, ev[2] = 0x1770) |
| 65 | ev[0] = 2, legacy 4 | unchanged (ev[1] = 0x1d4c, ev[2] = 0x3a98) |
| 65 | ev[0] = 2, legacy 5 | unchanged (ev[1] = 0x3a98, ev[2] = 0x7530) |
| 65 | ev[0] = 5, legacy 0 | unchanged (ev[1] = 0x3a98, ev[2] = 0x3a98) |
| 65 | ev[0] = 0xffffffff, legacy 0 | unchanged (ev[1] = 0, ev[2] = 0) |
| 65 | ev[0] = 0x123400000003, legacy 5 | unchanged (ev[1] = 0x7530, ev[2] = 0xc350) |
| 65 | ev[0] = 2, no profile | unchanged (ev[1] = 0xbb8, ev[2] = 0x1770) |
| 65 | ev[0] = 2, menu byte 0x17bde75 = 1 (user 1 legacy 4, user 0 legacy 0) | unchanged (ev[1] = 0x1d4c, ev[2] = 0x3a98) |
| 59 or 66 | – | result 0, ev unchanged |

### 8.3 Profile box (menu user 0). Number texts as written by a stand-in that groups with ","; "MAX" = the pointer of text 0x235a194e

| Level XP | Legacy | Box XP | Load state | T(L) | T(L+1) | 0x4c4594db | 0xdaf38e1e | 0x771d7cb7 | 0x38ece8ef | 0x05134917 | 0xe607d83d |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 1500 | 0 | 1500 | 3 | 1000 | 3000 | 25 | 0 | 0 | `\|@Cffcece7c\|1000` | `\|@Cffcece7c\|3,000 XP` | `\|@Cffcece7c\|1,500 XP` |
| 1500 | 0 | 2000 | 3 | 1000 | 3000 | 50 | 0 | 0 | same | same | `\|@Cffcece7c\|1,000 XP` |
| 1000 | 0 | 1000 | 3 | 1000 | 3000 | 0 | 0 | 0 | same | same | `\|@Cffcece7c\|2,000 XP` |
| 1500 | 0 | 999 | 3 | 1000 | 3000 | 0 | 1 | 0 | same | same | `\|@Cffcece7c\|2,001 XP` |
| 1500 | 0 | 3000 | 3 | 1000 | 3000 | 100 | 0 | 1 | same | same | MAX |
| 1500 | 0 | −5 | 3 | 1000 | 3000 | 0 | 0 | 0 | same | same | `\|@Cffcece7c\|3,005 XP` |
| 2500 | 4 | 2600 | 3 | 2500 | 7500 | 2 | 0 | 0 | `\|@Cffcece7c\|2500` | `\|@Cffcece7c\|7,500 XP` | `\|@Cffcece7c\|4,900 XP` |
| 5000 | 5 | 6000 | 3 | 5000 | 15000 | 10 | 0 | 0 | `\|@Cffcece7c\|5000` | `\|@Cffcece7c\|15,000 XP` | `\|@Cffcece7c\|9,000 XP` |
| 15000 | 0 | 15000 | 3 | 15000 | 15000 | 0 | 0 | 1 | `\|@Cffcece7c\|15000` | `\|@Cffcece7c\|15,000 XP` | MAX |
| 1500 | 0 | 1500 | 2 | 0 | 1000 | 0 | 0 | 0 | `\|@Cffcece7c\|0` | `\|@Cffcece7c\|1,000 XP` | `\|@Cffcece7c\|1,000 XP` |

Signedness (thresholds as given, XP = box XP):

| T(L) | T(L+1) | XP | 0x4c4594db | 0xdaf38e1e | 0x771d7cb7 | 0xe607d83d (number given to 0xf31e60) |
|---|---|---|---|---|---|---|
| 0 | 12000 | −2147483643 | 0 | 0 | 0 | −2147471653 |
| −2147483548 | −2147483548 | 2147483642 | 0 | 1 | 1 | MAX (no call) |
| 0 | 12000 | 11999 | 99 | 0 | 0 | 1 |
| 0 | 12000 | 12000 | 100 | 0 | 1 | MAX (no call) |
| 0 | 2147483647 | −2147483647 | 0 | 0 | 0 | −2 |

Other profile box cases:

| Situation | Result |
|---|---|
| ea[1] = 1 | 0; word 0xe unchanged; ea[32] unchanged |
| ea[1] = 2 | answered normally |
| operation 2, word 0x15 = 1 | 0 |
| operation 0xb with a text id in word 0x13; operation 2 with a value id in word 1; operation 0x10002 | 0 |
| no profile | 0, ea[32] unchanged |
| menu word 0x17bf714 = 1, user 1 level XP 6500, box XP 8000 | percent 50 (T(3) = 6000, T(4) = 10000) |
| reset condition, level XP 6500, box XP 8000, legacy 4 | percent 0 (record reset first: level 0, XP 0); load state 2 |
| override 3 and reset condition, level XP 6500, legacy 4 | text 0xe607d83d = `\|@Cffcece7c\|6,000 XP` (level 2, legacy 0 after the reset, XP 0); load state 2 |

### 8.4 Records list (rows as set up: online rows 3 and 4 and LAN row 2 carry 0xa0bacf62; online row r mask 1 << r, LAN row r mask 0x10 << r; user 0 legacy 3 unless stated)

| Request / situation | Result | Gate calls | `u3x_n32_call` | Game source | Native 20 name | Answer |
|---|---|---|---|---|---|---|
| tag 0x4c414ec8 or null descriptor | 0 | 0 | 0 | 0 | – | – |
| gate closed | 1 | 1 | 0 | 0 | – | – |
| op 4, slot 0, online row 3 | 1 | 1 | 0 | 0 | `ranks/prestige-back-3` | picture |
| op 4, slot 1, row 3 | 1 | 1 | 0 | 1 | – | – |
| op 2, row 3 | 1 | 1 | 0 | 1 | – | – |
| row 3, legacy 0 / 6 / 12 / −1 | 1 | 1 | 0 | 0 | `…-0` / `…-6` / `…-12` / `…--1` | unchanged |
| row 3, legacy 5 | 1 | 1 | 0 | 0 | `ranks/prestige-back-5` | picture |
| row 3, texture not found | 1 | 1 | 0 | 0 | `ranks/prestige-back-3` | unchanged |
| row 3, native 20 null | 1 | 1 | 0 | 0 | – | unchanged |
| row 3, user 0 new flags 8 | 1 | 1 | 0 | 1 | – | – |
| row 3, user 0 new flags 0x10 | 1 | 1 | 0 | 0 | `ranks/prestige-back-3` | picture |
| menu user 1 (legacy 2), user 1 flags 8 | 1 | 1 | 0 | 1 | – | – |
| menu user 1 (legacy 2), user 0 flags 8 | 1 | 1 | 0 | 0 | `ranks/prestige-back-2` | picture |
| row 3, no profile | 1 | 1 | 0 | 1 | – | – |
| online row 2 (not Legacy), row 5, row −1 | 1 | 1 | 0 | 1 | – | – |
| LAN byte 1, row 2 | 1 | 1 | 0 | 0 | `ranks/prestige-back-3` | picture |
| LAN byte 1, row 3 | 1 | 1 | 0 | 1 | – | – |
| LAN byte 1, row 2, user 0 flags 0x40 | 1 | 1 | 0 | 1 | – | – |
| E ≠ 0, row 3 | 1 | 1 | 0 | 0 | `ranks/prestige-back-3` | picture |
| E ≠ 0, row 4 (n32 declines) | 1 | 1 | 1 | 1 | – | – |
| E ≠ 0, row 5 (table row 4, which carries the Legacy action in this setup) | 1 | 1 | 0 | 0 | `ranks/prestige-back-3` | picture |
| E ≠ 0 and LAN byte 1, row 3 | 1 | 1 | 0 | 0 | `ranks/prestige-back-3` | picture |
| E ≠ 0, op 2, n32 answers | 1 | 1 | 1 | 0 | – | – |
| E ≠ 0, op 2, n32 declines | 1 | 1 | 1 | 1 | – | – |
| E = 0, op 2 | 1 | 1 | 0 | 1 | – | – |
| op 0x10004, row 3 | 1 | 1 | 0 | 1 | – | – |

"Picture" = `u3x_image_answer(event, texture)` and ea[33] += 1. "Unchanged" = the request words are as they came.

### 8.5 Challenge counter (all conditions hold unless stated; stat 0x765 active, 0x768 present but mask 0, 0x766 absent)

| Call | Counter after | ea[57] after (from 0) |
|---|---|---|
| id 0x765, v 5, add, counter 10 | 15 | 0x10001 |
| id 0x765, v −3, add, counter 10 | 7 | 0x10001 |
| id 0x765, v 2, add, counter 0xffffffff | 1 | 0x10001 |
| id 0x768 (mask 0) | unchanged | 1 |
| id 0x766 (no entry) | unchanged | 1 |
| no definitions | unchanged | 1 |
| u8 at 0x17d1a84 = 1 | unchanged | 1 |
| net word 0, not co-op | unchanged | 1 |
| net word 0, co-op | +1 | 0x10001 |
| profile u8 +0x7afc = 1 | unchanged | 1 |
| no profile | – | 1 |
| id 0x754 / 0x796 | – | 1 |
| id 0x795 (active) | +1 | 0x10001 |
| bit mode, map word 0 / 5 / 0x1f, counter 0x100 | 0x101 / 0x120 / 0x80000100 | 0x10001 |
| bit mode, map word 0x20 / 0x3f, counter 0x100 | 0x100 | 0x10001 |
| bit mode, map word 0x43 / 0xffffffc1, counter 0x100 | 0x108 / 0x102 | 0x10001 |
| bit mode, no net game record | unchanged | 1 |
| add 5, counter 10, reset condition | 5 (record reset first; load state 2) | 0x10001 |
| add 5, counter 10, reset condition, u8 at 0x17d1a84 = 1 | 10 (no reset; load state 3) | 1 |

### 8.6 Win (`u3x_pm_365c5c`, every stat active)

| T | mine | theirs | Counters +1 | ea[57] after (from 0) |
|---|---|---|---|---|
| 2 | 5 | 0 | 0x768, 0x776 | 0x20002 |
| 2 | 5 | 1 | 0x768 | 0x10001 |
| 2 | 4 | 0 | 0x768 | 0x10001 |
| 2 | −5 | 0 | 0x768 | 0x10001 |
| 0 | – | – | 0x76f | 0x10001 |
| 1 | – | – | 0x77c | 0x10001 |
| 0xf | – | – | 0x780 | 0x10001 |
| 10 | – | – | 0x777 | 0x10001 |
| 0x13 | – | – | 0x75c (record + 0x1d78), also with every condition of 6.6 failing; 0xffffffff wraps to 0 | 0 |
| 3, 0xb | – | – | none | 0 |
| no net game | – | – | 0x76f | 0x10001 |

### 8.7 Co-op (`u3x_pm_365da8`, every stat active; "bits" = bit mode result on the counter)

| T | X | a3 | map | Challenge counters changed | Map counter +1 at |
|---|---|---|---|---|---|
| 0xb | 0 or 1 | 0 | 0 | none | record + 0x1630 |
| 0xb | 2 | 0 | 0 | 0x75d +1 | record + 0x1630 |
| 0xb | 3 | 0 | 0 | 0x75d, 0x769 +1 | record + 0x1630 |
| 0xb | 4 | 0 | 5 | 0x75d, 0x769, 0x773 +1; 0x77f bit 5 | record + 0x1644 |
| 0xb | 5 | 0 | 0 | 0x75d, 0x769, 0x773 +1 | record + 0x1630 |
| 0xb | 0xffffffff | 0 | 0 | 0x75d, 0x769, 0x773 +1 | record + 0x1630 |
| 0xb | 4 | 1 | 5 | 0x77f bit 5 | record + 0x1644 |
| 0xb | 3 | 1 | 0 | none | record + 0x1630 |
| 0xb | 4 | 0 | 0x28 | 0x75d, 0x769, 0x773 +1; 0x77f nothing (map 40 ≥ 32); ea[57] += 0x40004 | record + 0x1cfc |
| 0x11 | 2 | 0 | 0 | none | record + 0x1630 |
| 0x11 | 3 | 0 | 0 | 0x76a +1 | record + 0x1630 |
| 0x11 | 4 | 0 | 7 | 0x76a, 0x77b +1; 0x771 bit 7 | record + 0x164c |
| 0x11 | 5 | 0 | 0 | 0x76a, 0x77b +1 | record + 0x1630 |
| 0x11 | 4 | 2 | 7 | 0x771 bit 7 | record + 0x164c |
| 8 | 1 | 0 | 0 | none | record + 0x1630 |
| 8 | 2 or 4 | 0 | 0 | 0x75e +1 | record + 0x1630 |
| 8 | 4 | 1 | 0 | none | record + 0x1630 |
| 3 or 0 | 4 | 0 | 0 | none | record + 0x1630 |
| 3 | 0 | 0 | 0x1f / 0x20 / 0x3f | none | record + 0x16ac / 0x1cdc / 0x1d58 |
| 3 | 0 | 0 | 0x40 / 0xffffffff | none | none |

## 9. Helper build constraints

- The code is appended to `u3x_fixes.cpp` (freestanding C++20, flags in `CONVENTIONS.h`: no library, no exceptions,
  no RTTI, no jump tables, no SSE, no heap, no floats).
- Every function `U3X_FN`; the two format texts in `U3X_RO` arrays; no string literal anywhere else. No static table
  of game values: the stat numbers and game types of 6.7 / 6.8 are plain constants in the code.
- The seven entry points are `extern "C"` with the exact signatures of section 2. Put internals in your own namespace
  inside an anonymous namespace; do not use the namespace `g22` (the kept G22 functions of section 3 still use it).
- The formatter at image 0x62aa60 is variadic: call it through a variadic function pointer type.
- The number buffer is 0x20 bytes on the stack; the text answer of a formatted text is the game's static buffer, not
  the stack buffer.

## 10. Kept functions

These functions of the group stayed as they were (`../reimpl2/G22/part.cpp`). Section 3 says what `u3x_lg_rec`,
`u3x_lg_thresh`, `u3x_lg_from_xp` and `u3x_rank_bits` answer; here is what is not said there, and the badge functions.

**Record getter `u3x_lg_rec`.** The reset it can make: with the profile loaded, multiplayer not active and the net
error byte (image 0x17d5c80) set, the record becomes a new one: version word 0x56, the 0x2824 bytes behind it zero, the
cash (record + 0x504) the first word of the script data 0xc27df04c when it is there, and the eight default items and
settings the game itself gives a new record. These eight (place in the profile object and value) are read from the game's
own program when they are needed: eight entries of 12 bytes from image 0x662812, each with the place at +4 and the value
at +8. The load state becomes 2, so a second call changes nothing.

**Demo titles `int u3x_lg_beta(uintptr_t base)`.** 1 when the game runs under one of its demo or beta title ids. The
three title texts (image 0x145b9a4, 0x145b9ae, 0x145b9b8) and the two content id words (image 0x66265a, 0x662661) it
compares with are the game's own; the running title's are at image 0x17b9ca0 and 0x17b9d10.

**Counters.** `u3x_lg_from_xp` counts in ea[29] and notes the legacy level in ea[31]; `u3x_lg_thresh` counts requests at
legacy 4 and 5 in ea[30].

### 10.1 The rank badge

A rank word holds the level in bits 0 to 15, the legacy level in bits 16 to 29, the "ND paw" mark in bit 30 and the co-op
star in bit 31. The game draws the plain rank picture only; these functions add the legacy back, the star and the paw.

| Function | What it does |
|---|---|
| `void u3x_rank_tag(uintptr_t base, void *s, int32_t *ev, uint32_t v)` | Marks the picture answer of a badge so that the draw knows its rank word: ev[6] = 0x4c303142, ev[7] = `v`. Only for a word with legacy 1 to 5, a star or a paw. It also asks for the textures the badge will need ("ranks/prestige-back-" with the level's digit, "ranks/ndpaw-icon") and finds the star's icon (0x0242a063). |
| `void *u3x_rank_back(uintptr_t base, void *s, uint32_t level)` | The back texture of legacy level 1 to 5, or null while it is not loaded. |
| `void u3x_texture_sharp(void *t)` | A texture with the bit 1 mark gets the plain filter mode (the 4-bit field in bits 16 to 19 of its sampler word goes from above 1 to 1), so that the badge is drawn sharp. |
| `int u3x_rank_draw(uintptr_t base, void *s, const uint64_t *r)` | Draws a picture in place of the game's quad draw (registers: context, second argument, texture, four vertices of 0x40 bytes, item layout, colour, frame pointer). Always 1. |

`u3x_rank_draw` draws an unmarked picture as the game does (game function 0x63dc40). A marked one is drawn in this order,
each layer over the one before: the legacy back over the whole square (levels 1 to 5, once it is loaded), the rank
picture, the star icon in the lower-right quarter (through the game's own item layout and draw,
0x640ac0 and 0x641560), the paw in the lower-left quarter. The game's vertices are not
changed. Bit 20 of eb[2] switches the marking and the extra layers off.
