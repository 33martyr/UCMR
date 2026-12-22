# S12. NPC spawn events on guests

Behaviour description: what the code must achieve, not how. The code: `../reimpl2/S12/part.cpp`, written from this text only.

## 1. Purpose

In a net game, the host spawns an NPC (an enemy or ally) from a level spawner and tells the guests through an
NPC spawn event. There are two event types: 0x30, sent to every guest, and 0x66, sent to chosen players. Each
event carries the NPC's net id, the spawner's id, an optional second spawner id and one spawn-info word.

On PS3 a guest spawns the same NPC from its own copy of that spawner, gives it the host's net id and adds it to
the net game's NPCs. The PS4 game's handlers for both events do nothing, so guests never see enemies in co-op
arena, adventure, hunter arena or shade. The helper's builder points both handlers at an x-stub. This group is
the guest-side handler that the stub calls. It uses the PS4 game's own spawn functions, the same ones the game's
host spawn path and script spawn native use.

The group also keeps the counters behind a boot.log line about these events.

## 2. What the new code must provide

All of it goes into the helper's C++ part (appended to `u3x_fixes.cpp`). The build rules are in the shared
conventions header `reimpl2/CONVENTIONS.h`: every function `U3X_FN`, constants `U3X_RO`,
variables `U3X_BSS`, freestanding, no SSE or floats, no string literals outside `U3X_RO` arrays, no static tables
of game values.

| Name | Signature | Linkage | Notes |
|---|---|---|---|
| `u3x_npc_spawn_event` | `int u3x_npc_spawn_event(uintptr_t base, const uint64_t *r)` | `extern "C"`, `U3X_FN` | Event handler. The C part declares it with hidden visibility and calls it. |
| `npc_spawn::tag_mode` | `uint32_t tag_mode(uintptr_t base, const uint8_t *spawner)` | internal, `U3X_FN` | The NPC mode a spawner's `faction` tag asks for. |
| `npc_spawn::mode_skipped` | `bool mode_skipped(uintptr_t base)` | internal, `U3X_FN` | Whether the selected net game's type is one whose spawns get no mode. |
| `npc_spawn::st` | object holding the counters of section 7 (type name free), `U3X_BSS` | namespace `npc_spawn` | Counters shared with the report function (section 7). The symbol `_ZN9npc_spawn2stE` is referenced by the helper's profile. |

The handler's only caller is the C part's x-stub dispatcher for kind 244. It calls the handler with `r[0] == 8`
for event type 0x30 and `r[0] == 9` for type 0x66, and returns the handler's result. No code calls `tag_mode` or
`mode_skipped` from outside this group. The helper's symbol profile (`profile-helper.json`) does name them by
their mangled names, `_ZN9npc_spawn8tag_modeEmPKh` and `_ZN9npc_spawn12mode_skippedEm`, together with
`_ZN9npc_spawn2stE`, `u3x_npc_spawn_event` and `u3x_npc_spawn_report`. So keep the namespace, names and
parameter types exactly as listed.

`u3x_npc_spawn_report(uintptr_t base, Log log)` is part of this group (`extern "C"`, `U3X_FN`), lives in the same
source block and reads `st`. Its boot.log line (section 7) is made of the fixed texts below between the numbers.
The build rules require the texts to sit in `U3X_RO` arrays. Nothing outside this group refers to those arrays, so
their names, and how the texts are split into arrays, are free; the texts themselves are fixed:

| Text | Exact text (between the quotes) |
|---|---|
| Line start, before `runs` | "U3MP npc spawn: events " |
| Before `spawned` | ", spawned " |
| Before `there` | ", already there " |
| Before `no_spawner` | ", no spawner " |
| Before `failed` | ", spawn failed " |
| Before `not_added` | ", not added " |

## 3. Inputs

### 3.1 Handler arguments

- `base`: load address of the game image. Every game address below is `base + constant`.
- `r`: the stub's register block, never null.
  - `r[0]`: the sub-kind, 8 (type 0x30, "to all") or 9 (type 0x66, "to chosen players").
  - `r[1]`: address of the event record, may be 0.
- Return value: always 0.

### 3.2 Event record (read only)

| Offset | Size | Meaning |
|---|---|---|
| +0x14 | u32 | Net id the host gave the NPC |
| +0x18 | u32 | Id of the spawner to spawn from |
| +0x1c | u32 | Id of a second spawner, 0 = none. When present, the NPC appears at that spawner's place. |
| +0x20 | u32 | The spawn-info word |

## 4. Game records and fields

| Record | Offset | Size / type | Meaning |
|---|---|---|---|
| Spawner | +0x40 | u32 | The process type the spawner makes |
| Spawner | +0x68 | pointer | Its tag table, or null |
| Tag table | +0 | pointer | Entries: 16 bytes each, sorted ascending by key |
| Tag table | +8 | i32 | Entry count |
| Tag entry | +0 | u32 | Key (a name id) |
| Tag entry | +8 | pointer | The value, or null |
| Tag value | +0 | u16 | Value kind: 0xd = name id, 5 = string, others not used here |
| Tag value | +8 | pointer P | Kind 0xd: the name id is the u32 at P. Kind 5: the string is the `const char *` stored at P. |
| Type registry (`base + 0x1b3efd8`) | +0 | u8 | Non-zero = the registry is ready |
| Type registry | +8 | 257 buckets × 16 bytes | Bucket `type mod 257` holds the records for that type. Each bucket is a circular list whose head is the bucket itself; a node's +0 is the next node. A null next pointer also ends the list. |
| Type record (a list node) | +0x10 | u32 | The type it describes (the key) |
| Type record | +0x60 | u64 | Instance size |
| Process/id table (`base + 0x1b37610`) | +0x1c8 | u64 | A value the game's spawn native copies into every process info. Copied unchanged; its meaning is not established. |
| NPC (spawned object) | +0 | pointer | Its vtable. Slot +0x230 is "set mode": `void (*)(npc, uint32_t mode)`. |
| NPC | +0x40 | 24-bit flag field (u16 at +0x40, u8 at +0x42) | Bit 0x40 (in the byte at +0x40) set = the object is registered in the id table under its net id |
| NPC | +0x98 | u32 | Net id |
| NPC | +0x7d8 | u32 | Passed unchanged to `add-npc` as its third argument; meaning not established |
| Match manager (`base + 0x17cb060`) | +0x661c | i16 | Index of the selected net game in the net-game table (signed) |
| Net-game table (from `symbol-lookup`) | +0 | i32 | Count of net games |
| Net-game table | +8 | pointer | Net-game entries, 0xd0 bytes each |
| Net-game entry | +0xc | u32 | Net-game type |

### 4.1 Local records the handler builds (stack, each 16-byte aligned)

**Process info A, 0x78 bytes.** Built the way the game's spawn native builds it. Every byte not listed is 0.

| Offset | Size | Value |
|---|---|---|
| +0 | u32 | Spawner's type (spawner +0x40) |
| +0x10 | u64 | The u64 at process/id table +0x1c8 |
| +0x18 | pointer | The spawner |
| +0x40 | pointer | The spawner |
| +0x60 | u64 | The type record's instance size rounded up to a multiple of 128. 0 when there is no type record. |
| +0x70 | pointer | The type record, or null. Null when the registry is not ready or holds no record with that key. When several records share the key, take the first one met from the bucket head. |

Rounding examples: 0 → 0, 1 → 0x80, 0x80 → 0x80, 0x81 → 0x100, 0x1234 → 0x1280.

**Spawn info B, 0xb0 bytes.** `make-info` fills it from A. B's contents before `make-info` are free; clearing B
first is allowed. Before B reaches `spawn` it must also meet these conditions:

- B+0 (u32) holds the event's second spawner id, as given (0 when none). This holds even when that id was given
  but no such spawner exists. When a second spawner exists, B+0 already holds its id when `add-second` is applied
  to B.
- When the second spawner exists, `add-second` has been applied to B.
- B+0x44 (u32) holds the event's spawn-info word when `spawn` runs. It wins over anything `make-info` or
  `add-second` put there.

**Place, 0x20 bytes.** Filled by `get-place` from the second spawner. It is used only when the second spawner exists.

## 5. Game functions and values it may use

Addresses are offsets from `base`. The labels in the first column are this text's shorthand only; the code may
name its constants as it likes. All calls go through `game_call<R>(base + offset, args...)`, except the name
hash: the game stores a pointer to that function at its address, so call it through `at<fn>(base + 0x1702720)`.

| Label | Value | Role | Arguments → result |
|---|---|---|---|
| id table | 0x1b37610 | Process/id table (object registry) | data |
| `find-by-id` | 0x11a30a0 | Find object by net id | `(base+0x1b37610, u32 id)` → object pointer or null |
| `id-remove` | 0x11a38a0 | Remove an object from the id table (under its current net id) | `(base+0x1b37610, obj)` → void |
| `id-add` | 0x11a3660 | Add an object to the id table (under its current net id) | `(base+0x1b37610, obj)` → void |
| level manager | 0x1afcf10 | Level manager (owns the spawners) | data |
| `find-spawner` | 0x10ec0c0 | Find spawner by id | `(base+0x1afcf10, u32 id)` → spawner pointer or null. Used as a lookup; side effects not established. Calling it for the second id when the main spawner is missing is allowed. |
| type registry | 0x1b3efd8 | Type registry (layout in section 4) | data |
| `make-info` | 0x3bfdf0 | Build spawn info B from process info A | `(void *B, void *A)` → void |
| `add-second` | 0x3c24b0 | Add the second spawner's data to B | `(void *B, second spawner)` → void |
| `get-place` | 0x10e6f30 | Write a spawner's place (0x20 bytes) | `(void *place, spawner)` → void |
| `spawn` | 0x10e76b0 | Spawn an NPC from a spawner | `(spawner, void *B, void *place or null, uint64_t 0)` → NPC pointer or null (failed) |
| match manager | 0x17cb060 | Match (net game) manager | data |
| `add-npc` | 0x734040 | Add an NPC to the net game's NPCs | `(base+0x17cb060, npc, u32 at npc+0x7d8)` → u32. Only the low byte counts: non-zero = added. |
| `symbol-lookup` | 0x11f2bf0 | Symbol lookup | `(u32 symbol id)` → pointer to a pointer to the table, or null |
| net-game symbol id | 0x3b9a067d | Symbol id of the net-game table | value |
| `name-hash` | 0x1702720 | Address that holds a pointer to the game's name hash | `(0, const char *name, 1)` → u32 name id |
| `faction` name id | 0x38b89420 | Name id of `faction` | value |

Name ids used by `tag_mode`:

| Name id | Name | Mode |
|---|---|---|
| 0xb02fb173 | `pirate` | 0xf |
| 0x586d4a09 | `villain` | 0xe |
| 0xcc38c549 | (name not in the sids dictionary) | 0xd |

Shared helpers from `reimpl2/CONVENTIONS.h` that the code may use: `rd<T>(const void *p, uintptr_t off)` reads a T
at p+off; `at<T>(uintptr_t addr)` is a T& at an absolute address; `game_call<R>(uintptr_t addr, args...)` calls a
game function; `Log` is `void (*)(uintptr_t base, const char *line)`; `Line` is a boot.log line builder with `s`
(text), `d` (decimal), `x` (hex) and `z` (finish).

## 6. Rules (outcomes)

### 6.1 Handler outcome per case

"Counts X" means the counter X (section 7) goes up by 1. Every call with a non-null event also counts `runs`.

| Case | Game effect | Counters |
|---|---|---|
| `r[1] == 0` | Nothing | None (not even `runs`) |
| An object with the event's net id already exists (`find-by-id` non-null) | Nothing | `runs`; also `there` for type 0x30 only |
| Spawner not found | Nothing spawned. No game call besides the id/spawner lookups. | `runs`, `no_spawner` |
| `spawn` returns null | Nothing else | `runs`, `failed` |
| `spawn` returns an NPC | Net id fixed (6.2), `add-npc` called, mode maybe set (6.3) | `runs`, `spawned`; also `not_added` when `add-npc`'s low byte is 0 |

- The NPC is spawned from the event's spawner, using B (section 4.1).
- It appears at the second spawner's place only when the second id is non-zero and that spawner exists. In every
  other case `spawn` gets a null place.
- `there` and `no_spawner` never apply to the same event.

### 6.2 Net id

- After the spawn, the NPC's net id (+0x98) equals the event's net id.
- If it already did, nothing is touched: no table calls, no write.
- Otherwise, if the NPC was registered in the id table (flag bit 0x40 as it reads right after the spawn), it
  leaves the table under its old id and is registered again under the new one.
- Whenever the NPC was taken out of the table, it is always put back in, whatever the flag reads after leaving.
- If it was not registered, only the field changes.
- `add-npc` and the mode call both see the NPC with the new net id.

### 6.3 Mode (event type 0x30 only)

These outcomes apply once `spawn` has returned an NPC. A case of 6.1 that spawns nothing makes none of the calls
below. "Skipped" is the result of 6.5 for the selected net game; "tag mode" is the result of 6.4 for the event's
main spawner (never the second one).

| Event type | Selected net game | Tag mode | Set-mode slot (vtable +0x230) | `symbol-lookup` | `name-hash` |
|---|---|---|---|---|---|
| 0x66 | any | any | not called | not called | not called |
| 0x30 | skipped | any | not called | called (it decides "skipped") | not called |
| 0x30 | not skipped | 0 | not called | called | called once when 6.4 meets a `faction` value of kind 5, otherwise not called |
| 0x30 | not skipped | m, non-zero | called once, with (npc, m) | called | as in the row above |

- "Not called" is a requirement: in those rows the net-game table is not looked up and no name is hashed. The
  side effects of these two game functions are not established, so they are not called where the outcome does not
  need them.
- The outcome is the same whether or not `add-npc` reported the NPC added.

### 6.4 `tag_mode(base, spawner)`

The result is the mode the spawner's `faction` tag asks for, where 0 means "leave the NPC as it is". The tag
entry is the one whose key equals the `faction` name id (0x38b89420). Entries are sorted; if several match, use the
first.

| Spawner's tag state | Result |
|---|---|
| No tag table (+0x68 null) | 0xd |
| No entry with the `faction` key (count 0 or less included: a count of 0 or less means the table has no entries) | 0xd |
| Entry found, value pointer null | 0xd |
| Value kind neither 0xd nor 5 | 0xd |
| Kind 0xd or 5, name id `pirate` (0xb02fb173) | 0xf |
| Kind 0xd or 5, name id `villain` (0x586d4a09) | 0xe |
| Kind 0xd or 5, name id 0xcc38c549 | 0xd |
| Kind 0xd or 5, any other name id | 0 |

- For kind 0xd, the name id is the stored u32.
- For kind 5, the name id is the game's name hash of the stored string: `name-hash(0, string, 1)`.
- A found value of kind 0xd or 5 with a null pointer P at +8, or of kind 5 with a null string pointer at P, counts as
  "no tag": the result is 0xd and no name is hashed.

### 6.5 `mode_skipped(base)`

The result is true only when the net-game table exists, the selected index (signed i16 at match manager +0x661c)
is in the range 0 to count−1, the entries pointer is non-null, and the selected entry's type is one of
{4, 8, 9, 11, 13, 16, 17, 18}. In every other case it is false. That includes a null lookup result, a null inner
pointer, a negative or too-large index, a null entries pointer, and any other type, such as 0–3, 5, 10, 19 or
0xffffffff.

## 7. Counters and boot.log (shared with `u3x_npc_spawn_report`)

`npc_spawn::st` holds nine u32 values:

- six event counters, called here `runs`, `spawned`, `there`, `no_spawner`, `failed` and `not_added`
  (section 6.1). Only the handler writes them; the report reads them.
- three values only the report uses: the number of times it has been called, the number of lines it has written,
  and the value `runs` had when it wrote its last line.

All start at 0 (bss) and wrap like any u32. Only this group's handler and report read or write `st`; no other
helper code reads it by name or by offset. So the type's name, the field names and the field order are free. Only
the symbol name `npc_spawn::st` is fixed (section 2).

The report function is called once per frame and does this:

- It writes one boot.log line on the calls numbered 1800, 3600, ... (it counts its own calls).
- It writes a line only when `log` is non-null, fewer than 40 lines have been written, and `runs` has changed
  since the last line.
- The line reads exactly
  `U3MP npc spawn: events <runs>, spawned <spawned>, already there <there>, no spawner <no_spawner>, spawn failed <failed>, not added <not_added>`,
  with the numbers in decimal.

The fixed texts are those of section 2; the names of the arrays holding them, and how they are split, are free.

## 8. Examples

Shorthand: "ev(id, sp, sp2, word)". S = a spawner that exists. "`find-by-id` hit" means an object with that net id
exists.

| # | Input | Expected result |
|---|---|---|
| 1 | `r[0]=8`, `r[1]=0` | Returns 0. No game call. No counter changes. |
| 2 | `r[0]=8`, ev(0x501, 7, 0, 0x22), `find-by-id` hit for 0x501 | Returns 0. Nothing spawned. `runs`+1, `there`+1. |
| 3 | `r[0]=9`, ev(0x501, 7, 0, 0x22), `find-by-id` hit | Returns 0. Nothing spawned. `runs`+1 only. |
| 4 | `r[0]=8`, ev(0x502, 99, 0, 0), no spawner 99 | `runs`+1, `no_spawner`+1. No `spawn` call. |
| 5 | `r[0]=9`, ev(0x503, 7, 0, 0x10), S type 0x1234, registry has a record of size 0x150 | `spawn`(S, B, null, 0). A+0=0x1234, A+0x18=A+0x40=S, A+0x60=0x180, A+0x70=record. B+0=0, B+0x44=0x10. No `add-second`, no `get-place`. NPC +0x98 becomes 0x503. `add-npc` called. No mode call (type 0x66). `runs`+1, `spawned`+1. |
| 6 | Same as 5 but `r[0]=8`, selected net game type 2, S has no tag table | As 5, then set-mode(npc, 0xd). |
| 7 | `r[0]=8`, ev(0x504, 7, 12, 3), spawner 12 exists | B+0=12 when `add-second`(B, sp12) runs. `get-place`(place, sp12). `spawn`(S, B, place, 0). B+0x44=3. |
| 8 | `r[0]=8`, ev(0x505, 7, 12, 3), spawner 12 missing | B+0=12 (kept). No `add-second`, no `get-place`. `spawn`(S, B, null, 0). `no_spawner` not counted. |
| 9 | `spawn` returns null | `runs`+1, `failed`+1. No net-id change, no `add-npc`, no mode call. |
| 10 | NPC spawned with +0x98 already 0x506 = event id | No `id-remove`/`id-add`, no write. `add-npc` still called. |
| 11 | NPC spawned with +0x98 = 0x9000, flag 0x40 set, event id 0x507 | `id-remove` (still under 0x9000), +0x98=0x507, `id-add` (under 0x507). |
| 12 | NPC spawned with +0x98 = 0x9000, flag 0x40 clear, event id 0x508 | +0x98=0x508. No `id-remove`/`id-add`. |
| 12b | As 11, but `id-remove` clears flag 0x40 | `id-add` is still called after the id is set to 0x507. |
| 13 | `add-npc` returns 0x100 | Counted as not added (low byte 0): `not_added`+1. For type 0x30 the mode is still applied. |
| 14 | `r[0]=8`, selected net game type 8 (skipped) | NPC spawned and added; no set-mode call even if S is tagged `pirate`. |
| 15 | `r[0]=8`, type 10, S tag `faction` = kind 0xd, id 0xb02fb173 | set-mode(npc, 0xf) |
| 16 | `r[0]=8`, type 10, S tag `faction` = kind 5, string whose name hash is 0x586d4a09 | set-mode(npc, 0xe) |
| 17 | `r[0]=8`, type 10, S tag `faction` = kind 0xd, id 0x12345678 | tag_mode = 0, no set-mode call |
| 18 | `r[0]=8`, type 10, S tag table has entries but no `faction` key | set-mode(npc, 0xd) |
| 19 | `r[0]=8`, S tag `faction` value kind 3 | set-mode(npc, 0xd) |
| 20 | Selected index −1, or index = count, or `symbol-lookup` returns null | mode_skipped = false, so mode applied as by tag_mode |
| 21 | Type registry ready byte 0 | A+0x70 = null, A+0x60 = 0; spawn proceeds |

mode_skipped by type: 3 → false, 4 → true, 5 → false, 8 → true, 9 → true, 10 → false, 11 → true, 12 → false,
13 → true, 14 → false, 16 → true, 17 → true, 18 → true, 19 → false.
