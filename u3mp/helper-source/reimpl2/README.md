# Helper functions written again from descriptions

Each folder holds the new C++ for one group of helper functions. Every file here was written from the group's
description in [`../spec/`](../spec/) only (never from the old code), and its group passed an old-versus-new test
before it was added here. All of them are merged into `u3x_fixes.cpp`, each group in its own `namespace r2_<group>`
between `r2 begin` / `r2 end` markers; the files here are copies of those blocks.

| Files | What they are |
|---|---|
| `part.cpp`, `part_1.cpp`, `part_a.cpp` and so on | The first edition (helper v7.213), tested at -O1 and -O2 and again on the merged file. In a folder that also has a `redone.cpp` they hold only the functions that stayed. |
| `redone.cpp` | The functions of the group that were written a second time in December 2026, from a new description that says only what must come out and not how to get there. Old and new gave the same results and effects on the same inputs, and the new code was checked not to have the shape of the old one. In `u3x_fixes.cpp` this block follows the other blocks of the group and has a longer marker name: `G24/redone.cpp` is the block `g24-kickbacks/part.cpp`. |
| `S11/`, `S12/`, `S13/` | Small functions of the helper that were in no group before, written in the same way in December 2026 (the blocks `enter-play`, `npc-spawn` and the four blocks `small-unsure`). |

Two files contain a few lines that came after that test: `G19/redone.cpp` (the stored players history) and
`G30/redone.cpp` (the play time taken from the match clock). Their descriptions have the rules.

`CONVENTIONS.h` holds the shared small tools the files use (single-precision float steps, pointer test, game call).
Five groups that talk to the online service are not in this folder.
