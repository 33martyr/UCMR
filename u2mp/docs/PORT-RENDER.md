# PORT-RENDER: the first-frame crash of a match (test runs 35-38)

Code: `gow3_pc/src/u2mp/render.cpp` (`install_render`, chained from `install_nullsites`, so install.cpp
needs no new line), `u2mp/patcher/importer/actor.cpp` (`fix_cbuffer_capacity`) and `actors.cpp` (the capacity check),
`twin.cpp` (calls it after a twin build). Addresses are Uncharted 2 PS4 1.02 image
offsets.

## Symptom

The match reached Playing on Gompa / Shambhala and crashed in the render jobs on the first frame:

| run | crash | what was seen |
|---|---|---|
| 35 | 0xc12173 in 0xc12150 | `res` = 0x33d5c036'f1b17bc2 is not a pointer |
| 36 | 0xc25ddb (walker reads `res->type`) | the whole entry: res 0x33d5c036'f1b17bc2, buffer 0x08d9a770'6f1c0396, def = the transform cbuffer {0x8704e118, 0x2b444d15, scope 3, 0x40 bytes} |
| 37 | 0xc04403 | the bad entry was skipped, the draw path read it anyway |
| 38 | 0xc04403 (`[[r14]]`, rdi = 0), from 0xc31340 in 0xc30ec0 | the entry was repaired with a zero block; the draw lookup then found no resource |

The value looked like an unresolved parameter reference. It is not: it is two cbuffer keys written over
an entry by an overflow.

## Mechanism (proven from the code and the paks)

Mesh instances keep one list of constant buffers per cbuffer scope. The scope comes from the scope sid of
each cbuffer record (const-buffer-mgr.cpp `CBufferScope`, switch at 0xc26309: 0x27e5a0d9 = 0,
0x460911b9 = 1, 0x01f21598 = 2, **0x6bbcf890 = 3 (instance)**, 0xce69e74c = 4, 0xf25e9b07 = 5,
0x8d170e75 = 6, 0x446945fe = 7).

* **InitCbList 0xc24780** `(list, scope, capacity)`: `count = 0`, `capacity`, `scope`, and **one**
  allocation of `capacity * 0x38` bytes: `keys = mem` (capacity u64) and `entries = mem + capacity*8`
  (capacity entries of 0x30 bytes).
* **MeshInstance::Init 0xc3b6f0** (callers 0xbe4bb3, 0xc29a74, 0xd256b7): `instance+0x170` = scope 3
  list with capacity **prototype+0x30** (0xc3f23b), `instance+0x1b0` = scope 4 list with capacity 4,
  per sub-element `+0x340` = scope 5 list (capacity from the submesh, at least 1). Then for each
  sub-element and each of its 0x20 material programs, 0xc31c10 adds the program's cbuffers of that
  scope (0xc3f2ec / 0xc3f33f / 0xc3ed52).
* **0xc31c10** walks program+8 and program+0x10 (the two stages), their cbuffer defs (+0x40, count
  +0x3c), and calls **AddCb 0xc24b30** for each def of the scope (0xc31cc0, 0xc31d60 - its only callers).
* **AddCb 0xc24b30**: key = `def.name << 32 | def.id`. If the key is in `keys[0..count)` the refcount
  goes up. Otherwise the first entry with `used == 0` is reused, else index `count`. The entry is written
  (`res` = 0xc16820(tag 0x31, {size aligned 16 | bit 34, flags}, 0, 0, 1), `buffer` = 0, `def`, data,
  `used` = id, refs = 1, dirty = 1, flags), `keys[index] = key`, and `count++`. **There is no capacity
  check.**

So with capacity 2 and 4 distinct instance cbuffers, key 3 goes to `keys[2]` = `entry[0].res`, key 4 to
`keys[3]` = `entry[0].buffer`, and entries 2 and 3 are written past the end of the allocation.

The converted mp-hero.pak declares exactly 4 scope-3 cbuffers (records `{ptr members, n, size, name,
0x6bbcf890, id, 1}`):

| name | id | size | |
|---|---|---|---|
| 0x8704e118 | 0x2b444d15 | 0x40 | the instance transform (UpdateTransforms 0xb90ba0 marks it dirty) |
| 0x0252db4e | 0x9263c223 | 0x08 | |
| 0x33d5c036 | 0xf1b17bc2 | 0x10 | -> run 36 entry[0].res |
| 0x08d9a770 | 0x6f1c0396 (`general`) | 0x60 | -> run 36 entry[0].buffer |

and every prototype states capacity 2: ps4actor (the U3 actor converter, `protob.u32(2).u32(1)`)
writes a fixed 2. Retail U2 actors state the number of distinct scope-3 cbuffers of their pak: of 1139
retail actor27 paks, 1138 have max(prototype+0x30) equal to that number (mp-hero-elena 4, costume-hero-nd
4, mp-hero-merc 3, 9mm-casing 3) and none has less (sullivan.pak states 4 for 5 records). Of the 103
converted actor27 paks of the import test, 94 state too few. Converted levels (ps4stage, already on the
U3 rule max(8, feature sets + 2)) are fine; their capacity-1 prototypes are the water dummies.

Run 38 also explains itself: the repair stub replaced `entry[0].res` (= `keys[2]`) with the zero block,
so the key of cbuffer 3 was gone and the draw lookup in 0xc30420 (0xc306f0..0xc30790) found nothing,
stored NULL, and 0xc04340 read through it at 0xc04403. There was no missing PS3 parameter provider and
nothing PS3 registered that PS4 stripped: PS3 1.10 has no equivalent, the cause is the converter value.

## Readers of the lists (all reviewed)

| function | reads | note |
|---|---|---|
| walker 0xc25670 (about 30 render callers, e.g. 0xc419d0 for +0x170 / +0x1b0 / sub-element +0x340) | count, entries: used +0x20, def +0x10, dirty +0x28, res +0, buffer +8 | read lock on +0x20; calls 0xc12150(&res, def.size, &entry.buffer) at 0xc258b2 |
| 0xc12150 | `res` descriptor (type u16 +0x18) | allocates `size` bytes; types 4/7/8 also get a copy of the descriptor in `entry.buffer` |
| draw lookup 0xc30420 (from 0xc30ec0 / 0xc31800) | keys, entries +0x2c flags, +8 or +0 | key not found -> NULL in the array 0xc04340 reads (0xc04403) |
| RemoveCb 0xc24dc0 (0xc31d80), 0xc27cxx | keys, refs +0x24, releases with 0xc11ed0 | |
| ClearCbList 0xc24890 (0xc6efde, 0xc7023c) | entries, def +0xc | |
| relocation 0xc249a0 | keys / entries pointer, moved when inside the moved block | arrays outside the block are left alone |

## What was changed

### Converter (root cause)

`u2actor.convert` now ends with `fix_cbuffer_capacity(out)`: every GEOMETRY_1 prototype whose +0x30 is
below the number of distinct scope-3 cbuffer records of the pak gets that number (one u32 in place, no
relocation). `u2twin.build` calls it again on its output (the twin's LOD0 words are the retail ones for
the twin's materials, but a skin keeps converted materials and LOD1-3 keep the converter's value).
`u2actor.check`, run after every actor, skin, twin and prop conversion (and by `--validate` skins),
fails a pak whose prototypes state fewer.

### Engine (any asset that still states too few)

1. **AddCb guard** (0xc31cc0, 0xc31d60 -> `add_cbuffer_checked`): under the list's write lock, the same
   search AddCb does; when the new cbuffer would go to index `count >= capacity`, the list gets new
   arrays (capacity x2, at least +4) with the old keys and entries copied, then the original AddCb runs.
   The new arrays are host memory and are never freed (the game releases the instance block whole; the old
   arrays stay in it unused). Logged as `render: cbuffer list ... grown to N`.
2. **Entry repair** (stub at 0xc2574f, moved here from nullsites.cpp): a live entry whose `res` is not a
   user-space pointer gets a real cbuffer resource made the way AddCb makes it (0xc16820, size from the
   def, the entry's flags, zero data), `buffer` = 0 and dirty, so 0xc12150, the type read at 0xc25ddb
   and the draw lookup all see a valid resource. No usable def: the entry is marked unused and skipped.
   The stub saves rax, rsi, rdi, r8-r11 and xmm0-15 around the C++ call.
3. **Lookup fallback** (stub at 0xc30790): a NULL result of the draw lookup becomes a zeroed 4 KiB cbuffer
   resource (made once with 0xc16820 at the first AddCb), counted and logged as
   `render: N cbuffer lookups found no entry`.
4. **Bind guard** (0xc258b2 -> `bind_copy_checked`): kept from run 35 as the last check, logs only.

With the converter fixed, items 1-4 should never log. If they do, the log names the list scope, the
cbuffer key and id.

## Re-run

All actor27 imports (skins, twins, props). The step hash covers the importer, but files are
skipped per item by `done_before` unless `ACTOR_VERSION` in u2import.cpp changes, so that constant has
to be bumped (e.g. `'u2ag2'`), or the import run with `--force`. Levels (pak22) need nothing.

## Review notes (2026-11-08)
- A repair that cannot make a resource now also points `res` at the shared zeroed cbuffer, because the draw
  lookup 0xc30420 matches by key without testing `used`.
- Type-9 cbuffers (data pointer wrapped, not copied) get no shared data pointer.
- Open (leak only, no crash): `grow` uses host calloc. DestroyCbList (0xc249e0) frees `keys` through 0xb356d0,
  which skips a pointer no game allocator owns, and the original InitCbList block is not freed. Per undersized
  instance per map load. Fix later with the game allocator (0xb333f0, tag 0x39) and 0xb356d0 for the old block.
  After the actor re-import (u2ag2) no list should need to grow.

## Runs 41-42: the player character is not seen (open)

The spawn resolves the model (`skins: spawn 0x663280: model 'mp-hero-year-1' -> ...`, package state 7), and
there are no render repairs, no crash and no lasting "Draws without a pipeline" after the spawn. Nothing
draws the character.

### Structure compared with retail (retail mp-hero-navarro, costume-hero-nd; import builds mp-hero, mp-hero-year-1)

| structure | import build vs retail |
|---|---|
| FOREGROUND_SECTION_2 x4 | same layout: prototype, skeleton 0x27e57f43 / hierarchy 0xef94465d, the same 0x40-byte list at +0x10, LOD distances 0 / 6 / 15 / 20 |
| ARTGROUP_DATA | same layout, 8 keys: sid('geo.' + FG name) for the 4 sections + 4 others, same as retail |
| tags | 4 vis_sphere (0,0,0,1.25), 3 lod_distance, 4 vis_joint_index (0) like retail; login order differs (harmless) |
| prototypes | same fields; flags byte 3 is 1 (retail mostly 0, mp-hero-udf 1); +0x30 capacity fixed (4) |
| submeshes | same 0x88 record, 230 joints, stream formats 00000c06 / 01000422 / 0200080a / 0300080a (+0c000422 / 0400080a on swapped twin submeshes) like retail |
| skinning | same {0, n, counts, offsets, joint/weight pairs, weights} layout; weights sorted the other way (harmless) |
| skeleton | the hero skeleton (JOINT_HIERARCHY 'skel' in proto.pak) loads in the frontend |

Nothing found in the paks explains a whole character that does not draw. Note that the twin build's LOD0
(mp-hero) is the PS4 campaign mesh unchanged. Not proven either way: whether retail skins draw in a
match. **Test: pick a skin the PS4 game ships (Navarro, Elena, Sullivan, Merc ...) in the character menu.**
If it doesn't draw either, the cause is in the runtime (spawn / show of the net player), not in the converter.

### Runtime evidence added (render.cpp section 5, `render diag:` lines)

* `init <instance> prototype '<name>'`: MeshInstance::Init (calls 0xbe4bb3, 0xc29a74, 0xd256b7) for every
  prototype whose name contains `mp_hero`: submesh count, cbuffer capacity, sub-elements, transform, bounds,
  flags.
* `first submit of <instance>`: the binding walker 0xc25670 (hooked at its entry with a trampoline) ran
  for one of that instance's cbuffer lists, i.e. the renderer submitted it. Logged with the override table
  (per-draw data, e.g. the skinning palette) and the transform at that time. After that, counts of submits
  every 0x40000 walker calls.
* `UNCHARTED_U2MP_RENDER_DIAG=all` records every prototype; `=0` turns it off.

Reading it: no `init` = the character never gets a mesh instance (spawn / look); `init` without
`first submit` = it is culled or never queued (visibility, LOD, bounds); `first submit` with a zero or far
transform = drawn off-screen; submits with a sane transform = drawn but invisible (skinning palette,
shaders).

### Run 43 and what run 44 logs

Run 43: the spawn resolved `mp-hero-year-1`; MeshInstance::Init ran 4 times from 0xbe4bb8 (Prototype0..3,
14/10/10/6 submeshes, capacity 4, identity transform, zero bounds, flags +c0 0046 +d8 d03b), and in 60 s
none of the 4 was ever submitted to the binding walker. The user saw no character.

The hero's instances come from the actor path: DrawControl::AddMesh 0x4b6e20 (game/drawcontrol.cpp,
calls 0x4b6faf / 0x4b7007) -> 0xbe48d0, which makes the MeshInstance at actor +0x1c0 (Init at 0xbe4bb3),
a scope-6 cbuffer list at actor +0x3c0 (= MeshInstance +0x200), and is torn down by 0xbe45e0
(0xc3f4b0 at 0xbe46c5). Weapons and props use the same path.

Run 44 diagnostics (render.cpp section 5):
* references next to the hero: the last 8 other actors (path 0xbe4bb3) and the last 8 level instances
  (0xc29a74). If they show submits, the counter counts drawn objects and the hero is really not queued.
* the actor's +0x200 list is watched too; the first-submit line names the list that matched.
* `destroy` lines from the teardown: an early destroy is a different diagnosis from "alive, not queued".
* every summary repeats the hero's transform and bounds: still identity / zero after 10 s means nothing
  positions or animates the character (upstream of the renderer: the character process or spawn).

### Skin choice (unlocks.cpp)

Runs 42-43 used `mp-hero-year-1` because the player's skin id (NetPlayerData 0x11474f8 +0x10c hero /
+0x110 villain, -1 when nothing is equipped) is not in the skin table, so 0x6144b0 takes a random
unlocked record (0x64b430); with all 107 unlocked and the same PRNG state each start, that was year-1.
Now, before 0x6144b0 (calls 0x5f2f49, 0x609551, 0x609c2b): an id that is not in the table becomes Drake
(b095d270, the PS4 record at index 57), and `UNCHARTED_U2MP_SKIN=<package>` forces a skin for both
sides (e.g. `mp-hero-navarro`, a PS4 retail file). Logged as `skins: hero id ... -> ...` and
`skins: random pick ...`.

Reading run 44: the actor references may all be the hero's own weapon and attachments; if the character
is not shown, those may read 0 as well. The 8 level references then decide: level submits > 0 = the
counter works. If every reference reads 0 too, re-run with `UNCHARTED_U2MP_RENDER_DIAG=all` (the summary
line reports the list table fill; lists past 8192 are not watched).

The skin choice is applied twice: once when our skin table is bound (unlocks_refresh, in the lobby,
before LoadLevels requests the package) and again before every 0x6144b0 message. The equip code stores
the store item id; the type-10 store items parsed from net-patch9 (7 of them; the store layout of the
converted file was not fully parsed) all have ids that are skin record ids (+0x10), so an equipped skin
is found and kept. The Drake default is written into NetPlayerData and may be saved with the profile.

### Run 44 and the run-45 gate probe

Run 44 proved the probe: reference actors (pigeon-fma, temple-cloth-banner, title-vine) and level
instances were submitted (28 first submits, actors 12,000-18,000 submits before teardown). The pigeons
have the hero's init state exactly (identity transform, zero bounds, +c0 0046, +d8 d03b), so the init
flags, bounds and transform are not what keeps the hero out. Run 43: 0 hero submits in 60 s.

How an actor's mesh gets drawn (static):
* DrawControl::AddMesh 0x4b6e20 -> 0xbd3bc0(manager 0x1248600, render object) allocates a 0x4b0-byte
  draw data (manager +0x400 array) and adds its index to the render object (+0xf8 capacity, +0xfc
  count, +0x100 indices). 0xbe48d0 builds it: flags +0x1b8 |= 0x2000 (and |= 1 for an empty prototype),
  MeshInstance at +0x1c0.
* DrawControl (game object +0x180 for a NetCharacter): +0x328 mesh count, meshes 0x50 apart, each with
  its LOD draw data list (+0x8/+0x10 stride 0x10, count +0x48) and a shown byte +0x50. Show/Hide
  (0x4b7720 / 0x4b7850, inlined in the NetCharacter update 0x605070 at 0x605aaa / 0x605c0a) clear / set
  bit 2 of every draw data's +0x1b8. The NetCharacter shows itself when +0x2f03 is set (it is set back
  to 1 every frame; 0x602a00 clears it), remembering the last state in +0x2f04.
* Per frame 0xbd4f80 walks render objects and skips those whose per-frame byte (+5 at the frame offset)
  lacks bit 4; 0xbd6d00 collects a render object's draw data, skipping flags & 7. Collected draw data
  reach the per-instance draw job (0xc42250 -> 0xc419d0) and the binding walker.
* The PS3 local spawn 0x4c9b58 and PS4 0x663280 do the same steps after the spawn (0x6b84f4 / 0x976300:
  position, 0x497e60 = the field reset PS4 inlines at 0x6635c3, 0x61fa18 -> 0x70f068 = PS4 0x9be760 on
  the handle 0x11579c8). No stripped call there.

Run 45 logs, per tracked instance (`render diag: ... draw data flags +1b8 ...; render object ...:
N collects`): the render object from AddMesh (0xbd3bc0 calls 0x4b6faf / 0x4b7163 hooked), the draw data
flags, and how often 0xbd6d00 ran for that render object (entry hooked with a trampoline). Hero with
collects > 0 but no submits = draw data flags (bit 2 = hidden: the NetCharacter's +0x2f03 / Show path);
collects == 0 = the render object is never visible (the object-level visibility of the player process).

### Run 45: the hero's draw data flags, and the fix (render.cpp section 6)

Run 45: the hero's render object is collected every frame, but its draw data flags are 0x6a00
(= 0x2000 + 0x4000 + 0x0800 + 0x0200) where every drawn actor has 0x2000.

| bit | set by | cleared by (campaign) | effect |
|---|---|---|---|
| 0x0200 | Character::Init 0x473f80 (0x474003, object +0x155 \|= 2) for every character | NdGameObject 0x987840 / 0x988c00 (states 0x9ad5f0 / 0x9adbb0); for a character only its death (state Npc "Dead", enter 0x260920: 0x260c33, then 0x40000) | not a hide bit (corrected 2026-11-27, see below): a live character for the GPU mesh ray caster; 0xc47790 is its result pass (meshraycaster.cpp), not a draw preparation |
| 0x0800 | the player Init 0x724b70 (0x724cf3, also 0x200 at 0x724ca3); player events 0x7edd80 (with 0x20, "hide") | the player event handler / weapon code (0xadada3: `& ~0x820`) | hide |
| 0x4000 | NetCharacter::Init 0x5fd443 / 0x45ba83 / 0xb21bf3 (object +0x154 \|= 2) | NetCharacter state enter 0x5f9750, player 0x260920 / 0x7a1d80 | spawning / dead hide |

The local hero is spawned by 0x663280 through 0x976300 (its only caller, 0x6634de; the process type sid
0x42a5be7f is the player, not NetCharacter f2c86c22). It never runs a clearing state enter, so its draw
data keep 0x200 and are dropped at 0xc47db1 before the binding walker. PS3 1.10's local spawn 0x4c9b58
makes the same calls after the spawn (0x6b84f4); the clearing belongs to the object's state machine,
whose missing transition was not located.

Fix: the call at 0x6634de is retargeted; right after 0x976300 returns the hero, 0x4000 / 0x800 / 0x200 are
cleared on every draw data of its DrawControl (object +0x180), and object +0x154 / +0x155 bit 2 with them
(the effect of the active-state enter). Logged as `render: hero spawned ...: N draw data, flags A -> B`.
`UNCHARTED_U2MP_HERO_SHOW=0` turns it off. If the log shows 0 draw data at that point (meshes added
later), or the run-45 style summary shows the bits back, the clearing has to move later (next step).

Correction (2026-11-27, the MP legs bug): 0x200 must stay. The frame's collect only needs
`(flags & 0x2001) == 0x2000` (0xbd5022), and the NetCharacter state enter 0x5f9750 clears only 0x4000; the
hero was finally drawn by the bounds and cell fixes below. 0x200 marks a live character for the
GPU mesh ray caster: the request pass gives such a draw data the target class 8 (0x18 with 0x4000) and takes
it only for rays asking for that class (0xc4aae8..0xc4ab0d), and the result pass drops hits on it (0xc47db1).
The leg IK ground probes (leg raycaster 0x472860: from 0.35 m above each foot, 2.2 m down, request flags 5,
through 0xc471a0) do not ask for it, so no character is ground for its own feet; only a dying NPC drops the
bit (a body becomes ground). With 0x200 cleared the local hero's probes hit its own shins and shoes and the
leg IK planted the feet there: in every MP mode the local player ran in a deep crouch and its legs folded
up and stretched while hanging, while the upper body was right and the campaign was fine. The hook now
clears 0x4000 and 0x800 (and object +0x154 bit 2) only.

### Run 46: the render object is the anim data (not fixed yet; run-47 probe)

The hero-show clear worked (flags 0x6a00 -> 0x2000 at spawn, still 0x2000 later), but there are still
0 walker submits. The "render object" (DrawControl +0, given to 0xbd3bc0) is the object's **anim data**
(pool initialised by 0xb4fe20: 0x60000 bytes, +0 word 0x38, matrices at +0xb0..; game object
+0x190 -> +8):

* bytes +2..+6 = the anim update type, set by 0xb4f680 (`SetAnimUpdateType`, a 4-way switch):
  type 2 = `02 01 00 05 00` (the pool default; the drawn props), type 3 = `03 01 02 03 05` (the hero).
  Character Inits ask for 3 through 0x995ed0(obj, 3): NetCharacter::Init 0x5fc155, the player Init
  0x721382 and campaign characters (0x23a07f, 0x984cca, 0x9a26a0 ...), so type 3 itself is normal for a
  character. 0xbd4f80 tests bit 4 of byte +5 + the bucket.
* byte +0 bit 0x80: set / cleared by the anim update 0xb53250 (0xb53a2d / 0xb53e4a) each time it runs
  (callers 0xb5258a, 0xb52dc1, 0xb52df8, 0xb5321e, 0xb545d4). Every drawn actor has it, the hero does not:
  the hero's animation is never updated, so nothing is skinned or drawn.

So the open question is why the hero's anim data is never updated (its process / state never runs the
animation). The hero is a player-class object (its draw data had 0x800, which only the player Init
0x724b70 sets), spawned by 0x976300 / the process spawn 0x9b5c20 (Init = vtable +0x20 at 0x9b64c1; a
pending state at state machine +8 is required right after).

Run 47 logs:
* `render: hero spawned/summary ...: vtable V, +34 ..., state machine S: +0=.. +8=.. (state names), anim
  data A +0 X` - the class (vtable offset), the state (NetCharacter descriptors 0x14ced60 Active,
  0x14ced88 Idle, 0x14cedb0 NetMove, 0x14cedd8 NetFight, 0x14cee00 Script, 0x14cec18 Dead, 0x14cec40
  Ragdoll are named), and whether anim data bit 0x80 ever appears.
* `render diag: hero ...: N draw jobs (0xc419d0)` - the per-instance draw job entry is hooked (trampoline)
  and counted per tracked instance: collects but no draw jobs = dropped before the job list.

### Static review after run 46: the hero's animation is updated (run-48 probe)

Bit 0x80 of the anim data's byte +0 does not mean "animation updated" for a character. The anim update
0xb53250 sets it (0xb53a2d) only when byte +5+phase lacks bit 2 and clears it (0xb53e4a) when the bit is
set. Update type 3 (characters: +3..+6 = 01 02 03 05) has +5 = 3, so phase 0 always clears it, and phase 1
(+4 = 2) takes the stage-2 branch at 0xb53d20, which does not touch it. Every type-3 character keeps 0x38.
The drawn references (type 2, +5 = 5) always get 0xb8. Run 46 compared a character with props.

The hero is animated, as far as the code shows:
* The collect 0xbd6d00 (run 45: the hero collected every frame) is only called through 0xbd6240 (from the
  frame's draw build 0x4b90d0 and 0xbd6540). 0xbd6240 skips anim data whose skin matrices (+0x108) are 0.
  Only two places write +0x108: the anim update (0xb535d4 / 0xb53b5f, a new frame allocation each time)
  and AnimateDisabledObjectJob 0xb54517 (for the manager's "disabled" set +0x600).
* Manager 0x123e980 (job names: AnimMgr_Async_AnimBlend 0xb52d70, _JointBlend 0xb531d0, _AnimBlend_Post
  0xb54580, AnimateDisabledObjectJob 0xb543e0). It has bitsets of 0x1000 entries: +0 new this frame,
  +0x200 live, +0x400 freed, +0x600 disabled, +0x800 excluded, and +0x1000 + 0x200 * bucket. The update
  0xb50ff0(bucket) runs bucket & ~new & ~disabled & ~excluded. No code in the image sets +0x600 or +0x800
  (no stores with those displacements and no rip references to them). So nothing can switch a character's
  animation off.
* Alloc 0xb500c0 puts new anim data in bucket 2. ChangeParentProcess 0x9967f0 (and AnimControl init
  0x3918f0) moves it to the bucket of its top-level process tree: process manager 0x115f1a0 +0xc48 / c50 /
  c58 / c60 / c90 / c98 = buckets 0-5. The frame (0x3fdb00) runs all 6 buckets, each as process update
  0x9b8d50 -> anim 0xb50ff0 -> skinning 0xbd4720 (phase 0, then phase 1). The local spawn 0x976300 parents
  the hero to +0xc68, a child of +0xc60, which is bucket 3.
* m_pAnimControl (+0x10) is set by NdGameObject::InitAnimControl 0x9938f0 (0x993ab9), the player
  vtables' slot +0x18. Without it the update only writes identity matrices (0xb53507). The probe logs it.

So "the hero's animation is never updated" is not the cause. Where the hero is lost is still open. It is
after the collect, or in what the skinning or matrices produce: identity matrices, or a world position
that is not where the player is. No missing PS3 step was found on this path.

Run 48 logs (render.cpp section 6, diagnostics on):
* the 5 calls of 0xb53250 go through `anim_update_counted`, which counts the hero's updates by phase and
  second pass, and all updates as a check that the counter works;
* `render: hero <when> anim data: type .., m_pAnimControl .., skin matrices +108 .. (previous ..),
  callback +160 ..; world pos x y z, object locator x y z; manager index N NLFDX bucket B; anim updates
  phase 0 .. phase 1 ..`, at spawn and with every summary. The hero object is recorded even with
  `UNCHARTED_U2MP_HERO_SHOW=0`.

Reading run 48 together with the run-47 draw-job counter:
* phase-1 updates rising and +0x108 changing between summaries: animated and skinned. The drop is after
  the collect.
  * draw jobs 0: the hero is lost between the frame list and 0xc419d0.
  * draw jobs > 0 but no walker submits: lost inside the job.
* m_pAnimControl 0: identity matrices.
* world pos 0,0,0 while the object locator is elsewhere: the hero is drawn at the map origin.
* no updates: the manager bits show why (not live, excluded, or a bucket above 5).

### Run 50: every actor is culled in a match (fix: actor cell)

In the match every actor-path instance (the hero, its weapons, the Gompa prayer banners and streamers) had 0
walker submits while the menu's actors drew. The visibility gate `0xc42430` tests the instance's cell (+0xd4, set
once by MeshInstance::Init from its descriptor at `0xc3b934`) against the frame's visible-cell bitset unless it is
0xffff. Actors get cell 0 (init log: `+d4 0`); the menu level's cell 0 is visible, the match level's is not. Now an
actor instance with cell 0 gets 0xffff at init (no cell test; the frustum test still runs). Log: `render: actor
cell fix`; off switch `UNCHARTED_U2MP_ACTOR_CELL=0`. Not yet seen in a match.

## The Temple: black water (2026-11-25, open until tested)

Symptom: the pools of The Temple (`treasure-multi`) draw flat black: no floor seen through the water, no reflection,
no ripple highlights, no fog (brightened screenshot: uniform 0). On PS3 the floor shows through and the pillars
reflect.

What the data says (not a conversion fault):

* The stage pak is the retail PS4 `pak22/ps4/treasure-multi.pak`; the import converts only the server spawn pak
  `treasure-multi-pak-ingame10` for this map. The registry keeps the PS4 entry.
* Its three `water.fx` materials (`temple-mp-water-reflect`, `-foam-reflect`, `-foam-env`) have exactly the PS3
  material's constants (base colour 0 0 0, fresnel 0.9 / 0.1, refraction and reflection brightness 1, ...) and the
  same textures. Both pool materials use a planar reflection texture (`ND_REFLECTION_TEXTURE`, no env cube) and
  refraction (`ND_WATER_REFRACTIONS`); PS3's pool materials have no env cube either.
* The reflection regions (`waterreflect1-14/16/17`) are in both the PS3 and the retail PS4 `treasure-multi-ingame10`.
* So porting the PS3 water would give the same material, and the same black. 56 other retail U2 paks (campaign and
  the Gompa, Shambhala, Village, Warzone and Fort maps) use the same planar-reflection water.

Cause (likely, not yet proven in game): the renderer. A water shader with valid inputs shows at least its bump
highlights and fog; uniform black means an engine buffer it reads (the planar reflection, or the depth the
refraction compares with) is garbage or black. Uncharted 1 (same engine) had exactly this, GitHub #161: its
reflection pass uses a depth buffer the game clears only through HTILE, in memory a compute pass used earlier in the
frame; the runtime lost that clear when the compute image freed the depth image, and the depth test failed on
garbage. `GOW3_HTILE_KEEP_CLEARS=1` fixed it and was turned on for Uncharted 1 only (the runs then showed no change
in Uncharted 2 and 3). The launcher now turns it on for Uncharted 2 too (`launcher-qt/native/runtime_env.cpp`).

Test (no build needed): put `GOW3_HTILE_KEEP_CLEARS=1` in `analysis/uncharted-user/test-env.txt`, play The Temple
and look at the pools; `boot.log` then shows `HTILE fill by cs ...` / `HTILE clear kept for depth ...` when the
case occurs. If the water stays black: a frame capture at the pool (`capture.trigger`) and the water draw's inputs
(`GOW3_TRACE_PS` with the water pixel shader) are the next step, and the launcher line goes back to `u1` only.

### After the HTILE fix: reflection back, floor still missing (2026-11-25)

Owner test with `GOW3_HTILE_KEEP_CLEARS=1`: the pools are no longer black and show the pillar / ceiling
reflection, but the floor under the water is not seen (PS3: floor clearly seen, reflection on top). `boot.log`
shows the case: `HTILE fill by cs e8746089` and `HTILE clear kept for depth D32SfloatS8Uint 960x540 at
0x114d290000` (the half-size reflection pass), so the HTILE fix is what brought the reflection back. Keep it on.

The water pixel shaders, found by their binary hash (`OrbShdr` footer) in the retail `treasure-multi.pak` through
the materials' EFFECT_TABLE entries, and all three in the owner's shader cache since the 14:20 run:

| material | vertex | pixel (used) | second pixel (not drawn) |
| --- | --- | --- | --- |
| `temple-mp-water-reflect` | e8f0881a | 7147ab5e | 32b53e3d |
| `temple-mp-water-foam-reflect` | 9c1b5177 | 8e326238 | d272e100 |
| `temple-mp-water-foam-env` | 9c1b5177 | f8ba0158 | 56ca2b69 |

What 7147ab5e computes (its recompiled SPIR-V, `spirv-cross` of `cache/CUSA02320/0x000000007147ab5e_0.spv`):

* images 0-2: the bump, flow and ripple maps, at mesh UVs and world positions;
* image 3 (point sampler), screen position: only `.w` is read, the scene depth behind the water. Its difference
  to the water's own depth is the water thickness: it scales the refraction offset and gives the edge alpha
  (`alpha = c72 + (1 - c72) * c71 * thickness`), so deep water is opaque (alpha 1);
* image 4, screen position (and the same position moved by the bump normal when image 3 says the moved point is
  still behind the water): the refraction colour, the scene behind the water;
* image 5, projected position: the planar reflection (the 960x540 pass);
* colour = lerp(reflection, refraction, w), w from the Fresnel constants (0.9 looking straight down, 0.1 at a
  grazing angle, exponent 2.2). Base colour 0 0 0 only shows where both brightnesses are 0.

So everything under the water that PS3 shows comes from image 4. With the reflection now right and the floor
gone, image 4 samples black: at the owner's view angle w is about 0.8, i.e. the shot shows about 20 % of the
reflection over black, which is what the PC screenshot looks like. The depth (image 3) cannot hide the floor: a
wrong depth changes the alpha (transparent water would show the floor) or the refraction offset, not the colour.
In the game these two are the engine's global textures `FullScreenRefractionSampler` (image 4) and
`FullScreenRefractionDepthSampler` (image 3), filled by the pass the GPU markers call `.CopyFp16ForRefraction`
(the HDR scene colour copied before the water); their T# slots are at image offsets 0x1062ba0 / 0x1062bc0
(entries of the global texture name table, the colour one at 0x109e768). The game's debug menu has `Show
Refraction Color` / `Show Refraction Depth` views of them.

Not yet known: whether image 4 is a null T# (the copy pass never ran or never set the slot in a match: a game-side
case for `src/u2mp`), an image the runtime made again from guest memory (the copy's GPU result lost, like the
HTILE case: a texture cache case), a read of the draw's own render target, or a copy that really holds black.
Each needs a different fix, so none is guessed. The runtime now prints, for traced shaders, the image each
binding resolved to (`PS trace image: shader .. binding N -> address WxH format flags (gpu modified 0/1) target
0/1`; vk_rasterizer.cpp BindTextures, diagnostics only).

Test (owner, one run, add to `analysis/uncharted-user/test-env.txt` next to `GOW3_HTILE_KEEP_CLEARS=1`):

    GOW3_TRACE_PS=7147ab5e,8e326238,f8ba0158

Play The Temple, look at a pool for a few seconds, quit, send `boot.log`. Lines to read: `PS trace: ps 7147ab5e
...` (render target and depth of the water draw) and `PS trace texture: shader 7147ab5e image 4 ...` (the T#:
address 0 or format 0 = null slot). With the build of this branch also `PS trace image: shader 7147ab5e binding
4 ...`: `gpu modified 0` = the runtime lost the copy, `target 1` = a feedback read of the draw's own target. A
second run can then watch who writes that address (`GOW3_WATCH_RANGE=<lo>:<hi>`, the image 4 address and size).

### The copy pass, and why its colour can be lost (2026-11-25, open until tested)

Owner's traced run (release 0.10.167, 15:26): all three water shaders read images 3 and 4 from the same texture,
`0x1149d40000` 1920x1080 RGBA16F (format 12/7), one level. The slot is not null: `.CopyFp16ForRefraction` has to
fill that texture with the scene colour (rgb) and the depth behind the water (w). The water draws into the scene
target `0x1135ab0000` (RGBA16F 1920x1080) with depth `0x1134f38000`.

The pass that fills it (static, the game's own shader names from `u2data/build/main/bin.psarc`, matched by the
`OrbShdr` hash): `PS_FsRefractionBufferNonMsaa` (ps `5e0b720c`) with `VS_ScreenSpace` (vs `f585649d`). Its cached
pipeline key (`cache/CUSA02320/g_0x18428fc1a4fd4952.key`): one RGBA16F colour target, no depth buffer, no blending,
write mask RGBA, a rect list. It writes `rgb = texelFetch(image 1).rgb` and `w = 1 / (a * d + b)` with
`d = texelFetch(image 0).x` (the depth, linearized; 1.0 where d is not in (0, 1]). So the refraction texture is the
colour target of a full-screen draw: not a compute or storage write and not a resolve. The MSAA variant
(`PS_FsRefractionBuffer`, `7f7cf848`) and a `...NonMsaaDepth` one (`3eb7e7cc`) exist but did not run. Uncharted 1
and 3 ship the same three shaders (same engine code).

What the picture says. The water blends with SrcAlpha / OneMinusSrcAlpha, RGB only (its pipeline key), and its
alpha is `c72 + (1 - c72) * c71 * (c73 + thickness)`, thickness = image 3 `.w` minus the water's own view depth
(clip w), with the material's edge blend values (factor 7, offsets 0). A texture still holding guest-memory zeros
(w = 0) would make the water transparent: floor seen, no reflection, the opposite of what the owner sees (and of the
opaque black before the HTILE fix). So `w` holds depths behind the water: the texture the water reads is the one
this pass drew, and what is missing is its colour, i.e. what the pass read through its image 1.

Two cases remain; the runtime code was read for both:

* image 1 is the scene target `0x1135ab0000`, sampled directly. The texture cache hands a texture at a render
  target's address with the same size and format the render target's image (`FindImage`'s exact match ignores
  the tile mode; `ResolveOverlap` gives a view; images at one address copy each other's writes, `alias_states`).
  No fault found there.
* image 1 is the refraction texture itself (the pass adds the depth in place), its colour put there before by a
  memory copy, `.CopyFp16ForRefraction`. A CP DMA_DATA packet moves at most 2 MiB - 1 (21-bit byte count;
  `pm4_cmds.h`), so a 16.6 MB surface comes as 8 pieces (the game has such a copy helper, 0x1ffffc bytes per packet,
  at 0xd68d70; no direct callers were found, so DMA is not proven); the game's compute copy `Cs_MemCpy`
  (`6a6422a9`) also moves surfaces. In the runtime such a copy is right only for the piece that starts at the image's
  base address: `BufferCache::SynchronizeMemoryFromImage`, `TextureCache::FindImageFromRange` and
  `InvalidateMemoryFromGPU` all compare the base. Every later piece reads guest memory (`Rasterizer::CopyBuffer`
  even makes it as a CPU memcpy), where the GPU-drawn scene never was, and the destination gets old bytes: black
  colour, then the depth added in place. That is exactly what the owner sees.

Which case it is cannot be told from the data. Side note: the launcher's "no depth of field" option pins
`0x1247cfd` = the debug menu's "Enable Depth of Field" (registered at 0xbca021); the game reads it only for the
post-processing pass mask (0xc7ddd2) and the DOF constants (0xc83fc5). No link to the refraction pass was found.

Runtime change (this branch):

* Diagnostics, always on, at most 16 lines: `GPU: surface piece copy (dma | compute 6a6422a9) <src> -> <dst>
  (<bytes>, +<offset>) from GPU-written image <address> WxH <format> tile <n> pitch <n> into <image or "no image">:
  ...` for every copy of 64 KiB or more that takes a piece of a GPU-written colour image other than the whole image
  from its base (`TextureCache::CopySurfacePiece`, called from `Rasterizer::CopyBuffer` and the `6a6422a9` HLE).
* `GOW3_SURFACE_PIECE_COPY=1` (test switch, off by default): when the destination is an image of the same format,
  size and memory layout at the same offset (`IsSurfacePieceCopy`, `texture_cache/aliasing.cpp`, unit-tested in
  `tests/test_aliasing.cpp`), the first piece copies the whole image on the GPU (the alias copy) and the copy's
  other pieces are skipped. Uncharted 1 and 3 are unchanged unless the switch is set; the same hole would apply to
  them (same copy helpers), but no case there is known.
* `PS trace texture` lines now also print the T#'s tile mode index.

Test (owner, one run; `analysis/uncharted-user/test-env.txt`):

    GOW3_HTILE_KEEP_CLEARS=1
    GOW3_TRACE_PS=5e0b720c,7147ab5e
    GOW3_SURFACE_PIECE_COPY=1

Play The Temple, look at a pool, quit, send `boot.log` and a screenshot. Lines that decide it:

* `GPU: surface piece copy (...) 0x1135ab.... -> 0x1149d4.... ... into 0x1149d40000 1920x1080
  R16G16B16A16Sfloat ...: the image is copied (GOW3_SURFACE_PIECE_COPY)` and the floor seen under the water:
  case 2, fixed (the switch can then go into the launcher's Uncharted 2 environment).
* `PS trace: ps 5e0b720c vs f585649d; rt0 <target>` and `PS trace texture: shader 5e0b720c image 1 at <address>`:
  image 1 = `0x1149d40000` (the target) is the in-place case, `0x1135ab0000` the direct read (case 1); then
  `PS trace image: shader 5e0b720c binding 1 -> ... (gpu modified 0/1) target 0/1` tells whether that image holds
  the GPU's drawing. No `surface piece copy` line with case 1 means the loss is elsewhere (next: a frame capture).
