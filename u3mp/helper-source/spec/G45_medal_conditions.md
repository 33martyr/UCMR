# G45. Medal conditions over the kill history

The code: `../reimpl2/G45/redone.cpp`, written from this text only. Section 10 describes the functions of the group
that stayed as they were.

Behaviour description: what the code must achieve. Any shape (other branches,
other helpers, other order of work) is fine as long as every rule and example holds. Offsets are hexadecimal when
written with 0x; "image X" means the address `base + X`; values are little-endian; s8 / s32 / u8 / u16 / u32 are
signed or unsigned integers of that width.

## 1. Purpose

For every kill in a multiplayer match the helper's kill record (another group) fills a kill history and then runs a
set of medal checks over it: "this player made two kills with the same explosive within one second", "the kill ended
the victim's streak", "every opponent is down", and so on. Each check that applies sends a **report** (an event id,
an amount and a player) to the game's stat system, which turns reports into medals, mission progress and
statistics. This group is nine of those checks:

| Function | Check |
|---|---|
| `u3x_kr_3817b8` | explosive multi-kill (and the player's best one) |
| `u3x_kr_37992c` | close-combat weapon tallies and streak |
| `u3x_kr_37ab00` | kill chains within a time window (a plain one and one for two special weapons) |
| `u3x_kr_379ed8` | run of kills with the same objective value, credited to the killer's whole team |
| `u3x_kr_379ff0` | the smallest number of kills the killer has on any opponent |
| `u3x_kr_3791ec` | trade kills |
| `u3x_kr_37a914` | all opponents down |
| `u3x_kr_37a16c` | the kill ended the victim's streak |
| `u3x_kr_37a32c` | revenge |

Everything runs on the game thread that handles the kill message; no locking, no timing, no state kept between
calls. Apart from the reports, the only write is one byte of a player record (section 6.1).

## 2. What the new code must provide

Nine functions with external C linkage, each marked `U3X_FN`, names and signatures exactly:

| Declaration |
|---|
| `extern "C" void u3x_kr_3817b8(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info, int team_mode);` |
| `extern "C" void u3x_kr_37992c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info);` |
| `extern "C" void u3x_kr_37ab00(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info);` |
| `extern "C" void u3x_kr_379ed8(uintptr_t base, void *s, uint8_t *S);` |
| `extern "C" void u3x_kr_379ff0(uintptr_t base, void *s, uint8_t *S, uint8_t *knp);` |
| `extern "C" void u3x_kr_3791ec(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *vnp, uint8_t *info);` |
| `extern "C" void u3x_kr_37a914(uintptr_t base, void *s, uint8_t *S, uint8_t *knp);` |
| `extern "C" void u3x_kr_37a16c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp);` |
| `extern "C" void u3x_kr_37a32c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info);` |

They are called by the kill record code of the same file and by one-line wrappers of the helper's C part; the callers
stay as they are. Parameters:

- `base`: game image base. `s`: the helper's state object, opaque here; only passed on to `u3h_kr_stat`.
- `S`: the score manager holding the kill history (4.1). Never null. The caller has already written the current kill
  as entry 0, so the entry count n is at least 1.
- `knp`: the killer's net player (4.4), never null. `vnp`: the victim's net player, never null where
  `u3x_kr_3791ec` is called; only passed on to `u3h_kr_stat`.
- `info`: the game's kill message (4.3), never null.
- `team_mode`: the caller's mode flag; only zero / non-zero matters (6.1).

Internal helpers are free (any number, any names). The file already has two namespaces named `g45a` and `g45b` (they
hold other functions of the same block that stay: `u3x_kr_379c18`, `u3x_kr_37952c`, `u3x_kr_37a4bc`,
`u3x_kr_379430`, `u3x_kr_3590b0`); put new helpers in a namespace of another name or make them file-private, and do
not define those five functions.

## 3. Existing project functions the new code may call

Exact declarations; declare them `extern "C"` in the part. They stay as they are.

| Declaration | Outcome |
|---|---|
| `void u3h_kr_stat(uintptr_t base, void *s, uint32_t id, uint32_t amount, uint8_t *np);` | One **report**: stat event `id` with `amount` for net player `np`. Every call is a visible effect (the game's stat system receives it, the helper's diagnostics log its id). "Report (id, amount, player)" below always means exactly one call. |
| `uint8_t *u3h_kr_prec(uint8_t *S, uint8_t *np);` | The player record (0x130 bytes) of `np` in the score manager, or a shared spare record for a player the score manager does not know. Never null. No side effect. |
| `uint32_t u3x_net_player_id(const uint8_t *np);` | The player id of a net player (may be wider than 16 bits). Pure. |
| `int u3x_net_player_in_game(const uint8_t *np);` | Non-zero when that net player slot has joined and is not leaving ("joined" below). Pure. |
| `uint32_t u3x_weapon_for_stat(const uint32_t *fixed, const uint32_t *extra, uint32_t number);` | The weapon id of weapon stat number `number`: entry `number` of `fixed` for numbers below 0x13, otherwise from the extra weapon list `extra` (0 when `extra` is null or the number is past its end). Pure. |
| `uint32_t u3x_weapon_stat_number(const uint32_t *fixed, const uint32_t *extra, uint32_t weapon);` | The weapon stat number of a weapon id; 0 when the weapon is in neither list (`extra` may be null). Pure. |
| `int u3x_kr_weapon_group(uintptr_t base, uint32_t weapon);` | The weapon class of a weapon id; this group only asks "is it 6" (the close-combat weapons, which are F[1], F[6], F[7], F[8], F[9] and F[13] of 4.5). Pure. |
| `int u3x_kr_3590b0(uintptr_t base, uint8_t *np);` | Non-zero when the player `np` is up (alive / back in play), 0 when down. No side effect. |
| `int32_t u3h_kr_mode_type(uintptr_t base);` | The current mode type, or −1 when there is none. Type 0xe is the mode without teams (the **no-teams mode** below). No side effect. |
| `int u3x_kr_friendly(uintptr_t base, const uint8_t *a, const uint8_t *b);` | Non-zero when net players `a` and `b` are the same pointer; otherwise 0 in the no-teams mode; otherwise non-zero exactly when both are non-null and their team values (4.4) are equal. No side effect. |
| `int u3x_med_np_index(uintptr_t base, uint32_t id);` | The lowest slot index 0..9 whose net player has player id `id` (full width, compared with `u3x_net_player_id`), or −1 when `id` is 0 or no slot has it. Looks at neither the slots flag nor "joined". Pure. |

Game function used directly (through `game_call`): **script symbol lookup** at image 0x11f2bf0, `(u32 symbol id)` →
pointer to a pointer to the symbol's data, or null. "The data of symbol X" is null when the result is null or the
pointer it points to is null; otherwise it is that inner pointer. No side effect.

From `CONVENTIONS.h`: `game_call`, `at`, `rd`, `f_from_int`, `f_mul`, `f_sub`, `f_less`, `U3X_FN`.

How often and in what order the side-effect-free functions and the symbol lookup are called is free. The effects
that count are the reports (which ones, their arguments, and their order within one call, see 5.4) and the player
record byte of 6.1.

## 4. Records and layouts

### 4.1 Score manager `S`

| Offset | Type | Meaning |
|---|---|---|
| 0xe0 | u32 | n = number of history entries (1 to 0x200 when these functions run) |
| 0xe4 + 0x28·i | 0x28 bytes | history entry i, i = 0 .. n−1; entry 0 (**e0**) is the current kill, a higher index is an older kill |

### 4.2 History entry

| Offset | Type | Meaning |
|---|---|---|
| 0 | u8 | kill type; 6 = explosive kill |
| 2 | u16 | killer: low 16 bits of the killer's player id |
| 4 | u16 | victim: low 16 bits of the victim's id |
| 6 | s8 | killer side (the killer's team) |
| 7 | s8 | victim side (the victim's team) |
| 8 | s32 | clock time, game clock ticks (300 per second) |
| 0xc | u8 | stat number of the kill's weapon |
| 0x1c | s32 | objective value: 0 = none, otherwise a stat event id |
| 0x21 | u8 | tag A (non-zero = set) |
| 0x22 | u8 | tag B (non-zero = set) |
| 0x25 | u8 | non-zero = **exempt** (the victim does not count for statistics) |

### 4.3 Kill message `info`

| Offset | Type | Meaning |
|---|---|---|
| 0 | s32 | clock time of the kill (game clock ticks) |
| 0x30 | u32 | killer's player id |
| 0x34 | u32 | victim's id |
| 0x38 | u32 | weapon id |
| 0x60 | u32 | flags; bit 0x20 = explosive kill |

### 4.4 Net players

- Ten slots; slot i (0..9) is the net player at image 0x17cb060 + 0x390 + 0x9c0·i.
- **Slots flag**: the u8 at image 0x17d5c61. While it is 0, the slots hold no players for the rules that say
  "slot player" (a position with no player).
- Net player fields: team s32 at +0x21c; last-death clock s32 at +0x39c; last-spawn clock s32 at +0x3a0. A player
  whose last-spawn clock is below its last-death clock is **down**.

### 4.5 Weapon tables (read from the running image; never copy their values into the code)

- **F** = the u32 table at image 0x13a6170 (0x13 entries; entry k is the weapon of stat number k). Pass
  `base + 0x13a6170` as `fixed` to the two weapon functions of section 3.
- **G** = the u32 table at image 0x13a66d0.
- **Q5b** = the u32 at image 0xc478bb (not 4-byte aligned; read it as four bytes, little-endian).
- **Extra weapon list** = the data of symbol 0x9e354807 (may be null); pass it as `extra`.
- **wid(e)** of an entry = `u3x_weapon_for_stat(F, extra list, e's weapon stat number)`.

### 4.6 Tuning values (first value of a symbol's data)

| Symbol | Type | Meaning |
|---|---|---|
| 0x47efb8e4 | float (bit pattern) | W1, plain chain window, seconds |
| 0xee602459 | float (bit pattern) | W2, special chain window, seconds |
| 0xa84641cc | s32 | threshold of 6.7 (opponents downed) |
| 0xdd9356ec | u32 | threshold of 6.8 (streak size) |

### 4.7 Stat event ids

Fixed ids of the game's stat definitions (single constants in the code are fine):

| Id | Check |
|---|---|
| 0x5bc68f9c | explosive multi-kill |
| 0x2de62476 | explosive multi-kill with weapon G[17], team mode |
| 0x55917637 | explosive multi-kill with weapon F[5], team mode |
| 0xd2b04848 | close-combat streak |
| 0x7fdbcbbf | kills with F[13] / Q5b |
| 0xf2c76c63 | plain chain |
| 0x4bae48b4 | special chain |
| 0x610ae399 | least-killed opponent |
| 0x9d715fda | trade kill |
| 0x4a9da8a5 | all opponents down |
| 0xf69e35a3 | streak ended |
| 0x6623a3f4 | revenge |

Some reports use a weapon id read from F as the event id (6.2), and one uses e0's objective value (6.4).

## 5. Common terms and rules

### 5.1 Entry terms

- **cross-team**: an entry whose killer side and victim side bytes differ.
- **non-exempt**: an entry whose exempt byte (+0x25) is 0.
- **side bytes** of an entry: its two bytes at +6 and +7 together.
- **older entries**: indexes 1 .. n−1. "Newest" means the lowest index.
- **KS** = `u3x_net_player_id(knp)` cut to its low 16 bits. **MK / MV** = the message killer / victim id cut to its
  low 16 bits; **MK32** = the message killer id at full width; **MW** = the message weapon id; **MT** = the message
  clock time. Ids are compared with the 16-bit entry fields as numbers.

### 5.2 Which checks look at what

| Function | Exempt entries | Killer id used | Mode lookup |
|---|---|---|---|
| 3817b8 | skipped | MK | no |
| 37992c | skipped for the two tallies, **taken into account** for the streak | MK32 (an id of 0x10000 or more never matches an entry) | no |
| 37ab00 | skipped by the plain chain, **taken into account** by the special chain | KS | no |
| 379ed8 | taken into account | (none) | no |
| 379ff0 | taken into account | KS | through `u3x_kr_friendly` |
| 3791ec | part 1 skips them, part 2 takes them into account | MK, MV | no |
| 37a914 | taken into account | KS | through `u3x_kr_friendly` |
| 37a16c | skipped | (entry fields only) | yes |
| 37a32c | skipped | MK, MV | yes |

"Skipped" means such an entry neither counts nor ends a walk; it behaves as if absent.

### 5.3 Opponents

A slot player p is an **opponent** of `knp` when `u3x_kr_friendly(base, knp, p)` is 0. A position with no player
(slots flag 0) is therefore an opponent in every mode.

### 5.4 Report order

Within one call, reports go out in the order the sections below list them (and in rising slot order in 6.4). The
stat system and the helper's diagnostics ring see each report as it arrives, so this order is observable. Nothing
else has an order requirement.

### 5.5 Chain time test (exact)

Times are compared in seconds as single-precision values:

- tsec(x) = the single-precision value of x (s32, rounded to nearest) multiplied by P, product rounded to nearest
  single precision, where P is the float with bit pattern 0x3b5a740e (about 1/300). With CONVENTIONS.h this is
  `f_mul(f_from_int(x), 0x3b5a740e)`.
- gap(ref, x) = tsec(ref) − tsec(x), rounded to nearest single precision (`f_sub`).
- An entry at clock time x is **outside** the window W (a float bit pattern) of a chain whose reference time is
  `ref` exactly when W < gap(ref, x) as floats (`f_less(W, gap)`). This is false when W is a NaN, so a NaN window
  never ends a chain. With W ≥ 0, an entry newer than `ref` (negative gap) never ends it; a negative W can.

The result is not a fixed number of ticks: with W = 5.0 a gap of 1500 ticks is inside at ref = 3000 but outside at
ref = 10000 (examples in 8.3). An implementation in integer ticks fails.

## 6. Rules per function

### 6.1 `u3x_kr_3817b8`: explosive multi-kill

- If bit 0x20 of the message flags is clear: no effect at all (no report, no write).
- Otherwise let **H** = the number of entries (e0 included) for which every row of this table holds (the rows are
  independent; test them in any order):

  | Condition on entry e |
  |---|
  | wid(e) = MW |
  | clock time within 299 ticks of MT: d = entry time − MT as a wrapping 32-bit difference read as s32; inside when −299 ≤ d ≤ 299 |
  | cross-team |
  | killer = MK |
  | non-exempt |

  **H8** = H mod 256.
- Report, chosen by the first matching row:

| team_mode | MW | Report |
|---|---|---|
| non-zero | = F[10] | none |
| non-zero | = G[17] | (0x2de62476, H8, knp) |
| non-zero | = F[5] | (0x55917637, H8, knp) |
| any other case | | (0x5bc68f9c, H8, knp) |

- Best byte (the u8 at +0x52 of `u3h_kr_prec(S, knp)`, the player's best explosive multi-kill): after the call it
  holds max(the value it held, H8), also when no report was made. Its new value is written after the report,
  never before it (the stat system may read the player record).

### 6.2 `u3x_kr_37992c`: close-combat weapon tallies

- If e0 is not cross-team: no effect.
- "A hit" = an entry with killer = MK32 (full width, see 5.2) that is cross-team. "Close-combat" =
  `u3x_kr_weapon_group(base, wid(e)) == 6`.
- **Tw** = number of non-exempt hits (e0 included) with wid(e) = MW.
- **Tc** = number of non-exempt hits with wid(e) = MW or close-combat.
- **Rc** = number of close-combat hits, from e0 towards older entries, before the newest entry that is either a hit
  whose weapon is not close-combat, or an entry with victim = MK32 that is not a hit. Other entries are ignored;
  exempt ones are taken into account.
- Reports, in this order, all to `knp`:
  1. (F[1], Tc, knp): the weapon id F[1] is the event id.
  2. (0xd2b04848, Rc, knp).
  3. When MW is one of F[6], F[7], F[8], F[9]: (MW, Tw, knp), the weapon id being the event id. Otherwise, when MW
     is F[13] or Q5b: (0x7fdbcbbf, Tw, knp). Otherwise no third report.

### 6.3 `u3x_kr_37ab00`: chains

- If the data of symbol 0x47efb8e4 is null: no effect at all (neither chain).
- A **chain** with window W and a link rule: e0 is always the first link (its killer is not checked), and the
  reference time `ref` starts at **MT** (not e0's time). Going through the older entries from newest to oldest
  (leaving out the entries the chain skips), the first entry that is outside the window (5.5) ends the chain, whoever
  it belongs to; an entry inside the window that satisfies the link rule is a further link and moves `ref` to its
  clock time; any other entry inside the window changes nothing. The chain size is the number of links.
- **Plain chain**: window W1, skips exempt entries, link rule = killer = KS and cross-team. When e0 is cross-team:
  report (0xf2c76c63, chain size, knp).
- **Special chain**: sp1 = `u3x_weapon_stat_number(F, extra list, G[14])`, sp2 = the same for G[15]. If the data of
  symbol 0xee602459 is null: no special chain. Otherwise, when e0's weapon stat number is sp1 or sp2 and e0 is
  cross-team: report (0x4bae48b4, chain size, knp) for the chain with window W2, no skipped entries, link rule =
  killer = KS, cross-team, and weapon stat number sp1 or sp2. (A weapon missing from both lists gives number 0, which
  then matches stat number 0.)
- The plain chain's report comes first.

### 6.4 `u3x_kr_379ed8`: objective chain

- X = e0's objective value. If X is 0: no effect.
- **Ro** = 1 + the number of older entries with the same side bytes as e0 that come before (are newer than) the
  newest older entry with the same side bytes whose objective value is not X. Entries with other side bytes are
  ignored; exempt ones are taken into account.
- J = the number of the ten slots whose net player is joined (`u3x_net_player_in_game`, slots flag not looked at).
- Recipients: the slot players at positions 0 .. J−1 (**the first J positions**, whether or not those slots are
  joined; none when the slots flag is 0) whose team (s32) equals e0's killer side (s8, sign-extended). Each gets
  (X, Ro, that slot's net player), in rising slot order.

### 6.5 `u3x_kr_379ff0`: least-killed opponent

- For each slot position j: tally(j) = (number of entries, e0 included, with killer = KS and
  `u3x_med_np_index(base, victim field)` = j) mod 256. Exempt entries and sides are not looked at; the victim field
  (16 bits) is matched against the full slot ids, so a slot whose id is 0x10000 or more never collects kills.
- J = the joined count as in 6.4 (at most 10).
- Result = the smallest of 16 and tally(i) for every position i in 0 .. J−1 whose slot player (none when the slots
  flag is 0) is an opponent (5.3).
- Always report (0x610ae399, result, knp).

### 6.6 `u3x_kr_3791ec`: trade kills

- **Part 1**, when e0 is cross-team and the message has the explosive bit: Td = the clock time of the newest
  non-exempt entry (e0 included) with victim = MK, or 0 when there is none. If the last-spawn clock of `knp` < Td <
  MT (signed): report (0x9d715fda, 1, knp).
- **Part 2**: look at the leading entries from e0 on whose clock time is ≥ MT, up to the first entry with time < MT.
  If one of them has killer = MV, is cross-team and has kill type 6: report (0x9d715fda, 1, vnp), once. Exempt
  entries are taken into account.
- Part 1's report comes first.

### 6.7 `u3x_kr_37a914`: all opponents down

- If the data of symbol 0xa84641cc is null: no effect. Th = its first value (s32).
- The opponents here are the slot players (slots flag non-zero, positions 0..9) that are joined and are opponents
  (5.3).
- If any opponent is up (`u3x_kr_3590b0` non-zero): no effect.
- For each opponent, its newest entry (e0 included, exempt included) with victim = its id cut to 16 bits decides:
  killer = KS makes it **downed by the killer**; any other killer **spoils** the check; no such entry is neutral.
- Report (0x4a9da8a5, 1, knp) when no opponent spoils and Th ≤ (number downed by the killer), as signed values. With
  no opponents at all this is "Th ≤ 0".

### 6.8 `u3x_kr_37a16c`: streak ended

- Terms: V = e0's victim field. "Tagged" = e0's tag A or tag B is set. Th = the first value (u32) of the data of
  symbol 0xdd9356ec, when that data is not null.
- No effect when any row of this table holds (the rows are independent; test them in any order):

  | No-effect condition |
  |---|
  | e0 is not tagged, the mode is not the no-teams mode, and e0 is not cross-team |
  | e0's killer = V |
  | the data of symbol 0xdd9356ec is null |

- **Sv** = the number of non-exempt older entries with killer = V that come before (are newer than) the end of V's
  run. The run ends at the newest non-exempt older entry that has victim = V, or (only when the mode is not the
  no-teams mode and e0 is not tagged) killer = V and victim side = e0's victim side (V killed a team mate). An entry
  with victim = V ends the run even when its killer is V.
- Report (0xf69e35a3, 1, knp) when Th ≤ Sv (unsigned).

### 6.9 `u3x_kr_37a32c`: revenge

No effect when any row of this table holds (the rows are independent; test them in any order):

| No-effect condition |
|---|
| the last-spawn clock of `knp` is below its last-death clock |
| n < 2 |
| the mode is not the no-teams mode and e0 is not cross-team |

Otherwise two kinds of older entry matter:

- **kind 1**: victim = MV and killer = MK;
- **kind 2**: victim = MK and (the no-teams mode, or killer side = e0's victim side).

D = the newest non-exempt older entry that is of kind 1 or kind 2 (or both). Exactly one row applies:

| D | Effect |
|---|---|
| D exists, is of kind 2, has killer = MV, and is not of kind 1 | report (0x6623a3f4, 1, knp) |
| D exists, is of kind 2, and has a killer other than MV | none |
| D exists and is of kind 1 | none |
| no such D | none |

Deaths of the killer at the hands of a side other than e0's victim side (outside the no-teams mode) are ignored.

## 7. Edge cases

| Case | Outcome |
|---|---|
| n = 1 | every walk over older entries is empty: 6.3 chain sizes 1; 6.4 Ro = 1; 6.9 no effect |
| a symbol's lookup result is non-null but points to null | same as a missing symbol |
| 6.1: 257 matching entries | H8 = 1; best byte becomes max(old, 1) |
| 6.1: MT = INT_MIN (0x80000000), entry at 0x7fffff00 | wrapping difference −256, inside |
| 6.2: MK32 ≥ 0x10000 | no entry matches: reports (F[1], 0), (0xd2b04848, 0), and the third report with 0 when MW qualifies |
| 6.3: window NaN | the chain never ends early |
| 6.3: window ≥ 0 and an entry newer than `ref` | negative gap, inside |
| 6.3: window −1.0 | an entry at the same time as `ref` (gap 0) ends the chain |
| 6.4: slots flag 0 | no reports |
| 6.5: no opponent among the first J positions | result 16 |
| 6.5: 260 kills of the only opponent | tally 4, result 4 |
| 6.5: 20 kills of the only opponent | result 16 |
| 6.5: slots flag 0 | every position 0..J−1 is an opponent, so the result is the smallest of 16 and tally(0..J−1) (tally(0) includes the killer's kills of himself) |
| 6.6: the killer has no non-exempt death entry | Td = 0: report only when the last-spawn clock is negative |
| 6.7: slots flag 0 | no opponents: report when Th ≤ 0 |
| 6.8: Th = 0 | report whenever the early exits do not apply |

## 8. Examples

Stand-ins take the place of the game's functions and data; the time-test
table and the "largest gap" lines of 8.3 follow the single-precision rule of 5.5. Players:
A = id 0x101 (slot 0, team 0, `knp`), B = 0x102 (slot 1, team 1, `vnp`), C = 0x103 (slot 2, team 0), D = 0x104
(slot 3, team 1); slots 0..3 joined unless said otherwise; slots flag 1; mode type 3 unless "NT" (no-teams mode,
0xe). Weapon tables of the examples: F[k] = 0xa000 + k, G[k] = 0xb000 + k, Q5b = 0xc5b0, extra list = {G[14], G[15],
G[17]} (stat numbers 0x13, 0x14, 0x15). An entry is written killer→victim (killer side/victim side) @clock time,
weapon stat number, extras; sides are 0/1 or 1/0 by the players' teams unless written. "—" = no report.

### 8.1 `u3x_kr_3817b8` (message: time 1000, killer A, weapon F[3] unless said; explosive bit set unless said)

| History (e0 first) | team_mode, MW | Reports | Best byte after (before 0) |
|---|---|---|---|
| A→B@1000 w3, A→D@900 w3; explosive bit clear | 0, F[3] | — | 0 |
| A→B@1000 w3, A→D@900 w3 | 0, F[3] | (0x5bc68f9c, 2, A) | 2 |
| A→B@1000, A→D@701 | 0, F[3] | (0x5bc68f9c, 2, A) | 2 |
| A→B@1000, A→D@700 | 0, F[3] | (0x5bc68f9c, 1, A) | 1 |
| A→B@1000, A→D@1299 | 0, F[3] | (0x5bc68f9c, 2, A) | 2 |
| A→B@1000, A→D@1300 | 0, F[3] | (0x5bc68f9c, 1, A) | 1 |
| A→B@1000, A→D@900 exempt | 0, F[3] | (0x5bc68f9c, 1, A) | 1 |
| A→B@1000, A→C(0/0)@900 | 0, F[3] | (0x5bc68f9c, 1, A) | 1 |
| A→B@1000 w4, A→D@900 w3 | 0, F[3] | (0x5bc68f9c, 1, A) | 1 |
| A→B@1000 w0x15, A→D@990 w0x15 | 0, G[17] | (0x5bc68f9c, 2, A) | 2 |
| A→B@1000 w10, A→D@900 w10 | 1, F[10] | — | 2 |
| A→B@1000 w0x15, A→D@900 w0x15 | 1, G[17] | (0x2de62476, 2, A) | 2 |
| A→B@1000 w5, A→D@900 w5 | 1, F[5] | (0x55917637, 2, A) | 2 |
| A→B@1000 w10, A→D@900 w10 | 0, F[10] | (0x5bc68f9c, 2, A) | 2 |
| A→B@1000, A→D@900, best byte before = 5 | 0, F[3] | (0x5bc68f9c, 2, A) | 5 |
| A→B@1000 w4 | 0, F[3] | (0x5bc68f9c, 0, A) | 0 |
| A→B@1000, A→D@900; message killer 0x10101 | 0, F[3] | (0x5bc68f9c, 2, A) | 2 |

### 8.2 `u3x_kr_37992c` (message killer A unless said)

| History (e0 first) | MW | Reports, in order (all to A) |
|---|---|---|
| A→C(0/0) w6 | F[6] | — |
| A→B w6, A→D w1, A→B w3, B→A w6, A→D w6 | F[6] | (F[1], 3), (0xd2b04848, 2), (F[6], 2) |
| A→B w6, B→A w6, A→D w6 | F[6] | (F[1], 2), (0xd2b04848, 1), (F[6], 2) |
| A→B w6, A→C(0/0) w6, A→D w6 | F[6] | (F[1], 2), (0xd2b04848, 2), (F[6], 2) |
| A→B w6, A→D w7 exempt, A→D w6 | F[6] | (F[1], 2), (0xd2b04848, 3), (F[6], 2) |
| A→B w13, A→D w13 | F[13] | (F[1], 2), (0xd2b04848, 2), (0x7fdbcbbf, 2) |
| A→B w0x15, A→D w13 | Q5b | (F[1], 1), (0xd2b04848, 0), (0x7fdbcbbf, 0) |
| A→B w1, A→D w6 | F[1] | (F[1], 2), (0xd2b04848, 2) |
| A→B w3, A→D w6, A→D w3 | F[3] | (F[1], 3), (0xd2b04848, 0) |
| A→B w6, A→D w6; message killer 0x10101 | F[6] | (F[1], 0), (0xd2b04848, 0), (F[6], 0) |
| C→B w6, C→D w6; message killer C (`knp` is still A) | F[6] | (F[1], 2), (0xd2b04848, 2), (F[6], 2) |

### 8.3 `u3x_kr_37ab00` (W1 = 5.0, W2 = 3.0, MT = 10000 unless said; weapon stat number 3 unless said)

| History (e0 first) / setup | Reports, in order |
|---|---|
| A→B@10000, A→D@9000, B→A@8000, A→B@7600 | (0xf2c76c63, 3, A) |
| A→B@10000, A→D@9000, A→B@7400 | (0xf2c76c63, 2, A) |
| A→B@10000, A→D@8500 (computed gap 5.0000019) | (0xf2c76c63, 1, A) |
| A→B@10000, A→D@8501 | (0xf2c76c63, 2, A) |
| MT = 3000: A→B@3000, A→D@1500 (computed gap 5.0) | (0xf2c76c63, 2, A) |
| A→B@10000, B→C(1/0)@8000, A→D@9999 | (0xf2c76c63, 1, A) |
| A→B@10000, B→C@8000 exempt, A→D@9999 | (0xf2c76c63, 2, A) |
| A→B@10000, A→C(0/0)@9500, A→D@9000 | (0xf2c76c63, 2, A) |
| C→B@10000, A→D@9000 | (0xf2c76c63, 2, A) |
| A→C(0/0)@10000, A→D@9000 | — |
| A→B@10000 w0x13, A→D@9500 w0x14, A→D@9400 w3, A→B@9000 w0x13 | (0xf2c76c63, 4, A), (0x4bae48b4, 3, A) |
| A→B@10000 w0x13, A→D@9500 w0x14 exempt | (0xf2c76c63, 1, A), (0x4bae48b4, 2, A) |
| A→B@10000 w0x13, A→D@9000 w0x14 | (0xf2c76c63, 2, A), (0x4bae48b4, 1, A) |
| same as the row above, symbol 0xee602459 missing | (0xf2c76c63, 2, A) |
| same, symbol 0x47efb8e4 missing | — |
| A→B@10000, A→D@1000, W1 = NaN (0x7fc00000) | (0xf2c76c63, 2, A) |
| A→B@10000, A→D@10000, W1 = −1.0 | (0xf2c76c63, 1, A) |
| A→B@10000, A→D@10300, W1 = −1.0 | (0xf2c76c63, 2, A) |
| A→B@10000 only | (0xf2c76c63, 1, A) |
| A→B@9000, A→D@8600 (MT 10000) | (0xf2c76c63, 2, A) |
| A→B@9000, A→D@8400 (MT 10000) | (0xf2c76c63, 1, A) |

The chain time test alone (5.5):

| ref | x | W | gap | Result |
|---|---|---|---|---|
| 10000 | 8500 | 5.0 | 5.00000191 | outside |
| 10000 | 8501 | 5.0 | 4.99666786 | inside |
| 3000 | 1500 | 5.0 | 5.0 | inside |
| 1500 | 0 | 5.0 | 5.0 | inside |
| 0 | −1500 | 5.0 | 5.0 | inside |
| 10000 | 9100 | 3.0 | 3.00000191 | outside |
| 5000 | 6000 | 5.0 | −3.33333206 | inside |
| 10000 | 1000 | NaN | 30.0000019 | inside |

Largest gap in ticks still inside, for W = 5.0: 1500 at ref = 0, 300, 1500, 3000, 100000, 1000000, 3000000 and
−10000; 1499 at ref = 10000; 1501 at ref = 30000000. For W = 3.0: 900, but 899 at ref = 10000 and 901 at
ref = 30000000. For W = 2.5: 750, but 749 at ref = 10000.

### 8.4 `u3x_kr_379ed8` (X = 0x12345678, Y = 0x0badf00d)

| History (e0 first), objective values | Joined | Reports, in order |
|---|---|---|
| A→B(0/1) X, C→D(0/1) X, B→A(1/0) Y, A→D(0/1) X, A→B(0/1) Y, A→B(0/1) X | 0..3 | (X, 3, slot 0), (X, 3, slot 2) |
| A→B value 0, A→B value 0 | 0..3 | — |
| A→B X only | 0..3 | (X, 1, slot 0), (X, 1, slot 2) |
| A→B X only | slots 0, 1, 5, 6 (J = 4; slot 6 is team 0) | (X, 1, slot 0), (X, 1, slot 2) |
| A→B X only, slots flag 0 | 0..3 | — |
| B→A(1/0) X only | 0..3 | (X, 1, slot 1), (X, 1, slot 3) |
| A→B X, A→B X exempt | 0..3 | (X, 2, slot 0), (X, 2, slot 2) |
| A→B(0/1) 7, A→C(0/0) 8, A→B(0/1) 7 | 0..3 | (7, 2, slot 0), (7, 2, slot 2) |

### 8.5 `u3x_kr_379ff0` (`knp` = A)

| Setup | Report |
|---|---|
| A→B ×3, A→D ×1 | (0x610ae399, 1, A) |
| A→B ×3 | (0x610ae399, 0, A) |
| only slot 0 joined (J = 1) | (0x610ae399, 16, A) |
| NT, A→B, A→D (C now an opponent with 0) | (0x610ae399, 0, A) |
| empty history (n = 0, only for this check) | (0x610ae399, 0, A) |
| slots 0, 1 joined, A→B ×260 | (0x610ae399, 4, A) |
| slots 0, 1 joined, A→B ×20 | (0x610ae399, 16, A) |
| slots flag 0, A→B ×2, A→D ×1 | (0x610ae399, 0, A) |
| A→B, A→D exempt | (0x610ae399, 1, A) |
| A→(id 0x1ff), A→B, A→D | (0x610ae399, 1, A) |
| A has id 0x10101, B has 0x10102; entries A(0x101)→B(0x102) ×1, A→D ×2 | (0x610ae399, 0, A) |

### 8.6 `u3x_kr_3791ec` (MT 5000, message killer A, victim B; e0 = A→B(0/1)@5000 unless said)

| Older entries / setup | A's last-spawn clock | Explosive bit | Reports, in order |
|---|---|---|---|
| D→A(1/0)@4000 | 3000 | set | (0x9d715fda, 1, A) |
| D→A@4000 | 3000 | clear | — |
| D→A@4000 | 4500 | set | — |
| D→A@4000 | 4000 | set | — |
| D→A@5000 | 3000 | set | — |
| D→A@4500 exempt, D→A@4000 | 3000 | set | (0x9d715fda, 1, A) |
| none | 0 | set | — |
| none | −5 | set | (0x9d715fda, 1, A) |
| e0 = A→C(0/0)@5000, D→A@4000 | 3000 | set | — |
| B→C(1/0)@5000 type 6 | 9999 | clear | (0x9d715fda, 1, B) |
| e0 = B→C(1/0)@5001 type 6 exempt, then A→B@5000 | 9999 | clear | (0x9d715fda, 1, B) |
| B→C@4999 type 6 | 9999 | clear | — |
| B→C@5000 type 0 | 9999 | clear | — |
| B→D(1/1)@5000 type 6 | 9999 | clear | — |
| C→D@4999, B→C@5000 type 6 | 9999 | clear | — |
| B→C@5000 type 6, D→A@4000 | 3000 | set | (0x9d715fda, 1, A), (0x9d715fda, 1, B) |
| D→A@4000; message ids 0x10101 / 0x20102 | 3000 | set | (0x9d715fda, 1, A) |

### 8.7 `u3x_kr_37a914` (`knp` = A)

| Setup | Th | Report |
|---|---|---|
| A→B, A→D | 2 | (0x4a9da8a5, 1, A) |
| A→B, A→D | 3 | — |
| A→B, C→D, A→D (D's newest death by C) | 1 | — |
| A→B (D never died) | 1 | (0x4a9da8a5, 1, A) |
| A→B (D never died) | 2 | — |
| A→B, A→D, D is up | 1 | — |
| A→B, A→D, team mate C is up | 2 | (0x4a9da8a5, 1, A) |
| symbol missing | 0 | — |
| only slot 0 joined | 0 | (0x4a9da8a5, 1, A) |
| only slot 0 joined | 1 | — |
| NT, A→B, A→D (C never died) | 2 | (0x4a9da8a5, 1, A) |
| NT, A→B, A→D, A→C | 3 | (0x4a9da8a5, 1, A) |
| A→B, A→D exempt, C→D | 2 | (0x4a9da8a5, 1, A) |
| A→B, C→D | −1 | — |
| ids A 0x10101, B 0x10102, D 0x20104; entries A(0x101)→B(0x102), A→D(0x104) | 2 | (0x4a9da8a5, 1, A) |
| slots flag 0, C→B | 0 | (0x4a9da8a5, 1, A) |
| slots flag 0, C→B | 1 | — |

### 8.8 `u3x_kr_37a16c` (e0 = A→B(0/1) unless said; Th = 3 unless said)

| Older entries / setup | Report |
|---|---|
| B→A, B→C, B→A, C→B, B→A | (0xf69e35a3, 1, A) |
| B→A, B→C, C→B | — |
| B→A, B→D(1/1), B→A, B→C | — |
| same, NT | (0xf69e35a3, 1, A) |
| same, e0 tag A set | (0xf69e35a3, 1, A) |
| same, e0 tag B set | (0xf69e35a3, 1, A) |
| B→A, C→B exempt, B→A, B→C | (0xf69e35a3, 1, A) |
| B→A, B→C exempt, B→A, B→C | (0xf69e35a3, 1, A) |
| e0 = B→B(1/1), B→A; Th = 0 | — |
| e0 = A→C(0/0); Th = 0 | — |
| e0 = A→C(0/0), NT; Th = 0 | (0xf69e35a3, 1, A) |
| none; Th = 0 | (0xf69e35a3, 1, A) |
| symbol missing | — |
| B→A; Th = 0xffffffff | — |

### 8.9 `u3x_kr_37a32c` (message killer A, victim B; e0 = A→B(0/1) unless said)

| Older entries / setup | Report |
|---|---|
| B→A(1/0) | (0x6623a3f4, 1, A) |
| D→A(1/0), B→A | — |
| A→B, B→A | — |
| C→A(0/0), B→A | (0x6623a3f4, 1, A) |
| NT: C→A(0/0), B→A | — |
| D→A exempt, B→A | (0x6623a3f4, 1, A) |
| B→A; A's last-spawn 5, last-death 6 | — |
| B→A; A's last-spawn 6, last-death 6 | (0x6623a3f4, 1, A) |
| none (n = 1) | — |
| e0 = A→B(0/0), B→A(0/0) | — |
| same, NT | (0x6623a3f4, 1, A) |
| B→D(1/1) only | — |
| B→A; message ids 0x10101 / 0x10102 | (0x6623a3f4, 1, A) |

## 9. Helper build constraints

- Built with the CONVENTIONS.h flags: freestanding, no library (no `memset` / `memcpy` calls; note that zero-filling
  or copying a local array can make the compiler emit such a call), no exceptions, no RTTI, no jump tables, no SSE
  code generation (float values only as 32-bit patterns through the CONVENTIONS.h tools), no float or double passed
  or returned by value between non-inlined functions, no string literals outside `U3X_RO` arrays, no static tables of
  game values.
- Weapon ids are always read from the running image (4.5) at call time; never write their values into the code.
- The game's image is not patched by this group; it only reads it.

## 10. Kept functions

These functions of the group stayed as they were (`../reimpl2/G45/part_a.cpp`, `part_b.cpp`). Section 3 describes
`u3x_kr_3590b0` (is the player up): yes while he has the effect 0xc054e78b (game function 0x793280), yes while his
character exists (handle at +0x10) and he is not down (4.4), otherwise the u8 at +0x770 decides. The other four are
checks that report for the killer (`knp`); KS, MK and so on as in 5.1:

- **`u3x_kr_379c18(base, s, knp, info)`, steep kill**: the victim stands at least 5 units higher or lower than the killer
  (positions in the kill message: killer at +0x10, victim at +0x20, three floats x, y, z; y is the height), and the
  height difference is more than 0.8660254 (the sine of 60 degrees) of the whole distance. Victim above: report
  (0x427bfc52, 1); below: (0x8a14a6a4, 1). A NaN reports nothing.
- **`u3x_kr_37952c(base, s, S, knp)`, deaths before this kill**: how often KS was the victim since his last kill, counted
  over the older entries, newest first, up to the first one with KS as killer. Always reports (0x5852e7ed, count), 0
  too. Exempt entries and teams play no part.
- **`u3x_kr_37a4bc(base, s, S, knp)`, long range**: when e0 is a cross-team kill of KS from at least R away: report
  (0xa8932480, count), count = 1 + the older non-exempt cross-team kills of KS from at least R away. R = the float at
  the data of symbol 0x42b7081b (no data: no report). The distance is that between the two positions in the entry
  (killer s16 x, y, z at +0xe, victim at +0x14, in 1/16 units); squares are compared, a NaN counts as too near.
- **`u3x_kr_379430(base, s, S, knp)`, kills with tag A**: when e0 is a kill of KS on somebody else with tag A set: report
  (0x8d70ef29, count), count = 1 + the older kills of KS on others with tag A set.
