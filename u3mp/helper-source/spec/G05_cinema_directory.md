# G05. Cinema: the film store, film choice and the Cinema pages

The code: `../reimpl2/G05/redone.cpp`, written from this text only. Section 9 describes the functions of the group
that stayed as they were.

Behaviour description: what the code must achieve, not how.

## 1. Purpose

Cinema (recording matches as films and playing them back) works in the PS4 game's engine, but the PS4 build lacks
the PS3 code that manages the films. This group supplies it: one film directory per player, a list of local films built
from that directory, picking a film, Protect and Unprotect, removing the least recent unprotected film when a new
recording needs a free place, the progress page shown while the list is refreshed, the local / online list switch, and opening
Cinema from the lobby. Films are files in a directory the helper owns; the list the game shows is
built from that directory. This port has no online film service: list B is never filled here (its count stays as it
is, normally 0).

Nothing here is sent to another console or PC, and nothing uses floating point.

## 2. What the new code must provide

All of it goes into the helper's C++ part (appended to `u3x_fixes.cpp`) under the rules of `reimpl2/CONVENTIONS.h`.
Every function below is `extern "C"` and `U3X_FN`, with exactly this name and signature, because other groups and
the C part call them by name:

| Name | Signature |
|---|---|
| `u3x_cinema` | `void u3x_cinema(uintptr_t base, void *s)` |
| `u3x_film_toggle_list` | `int u3x_film_toggle_list(uintptr_t base, void *s)` |
| `u3x_film_progress_page` | `int u3x_film_progress_page(uintptr_t base, void *s, const uint64_t *r)` |
| `u3x_film_open` | `int u3x_film_open(uintptr_t base, void *s, const uint64_t *r)` |
| `u3x_film_protect` | `int u3x_film_protect(uintptr_t base, void *s, int on)` |
| `u3x_film_select` | `int u3x_film_select(uintptr_t base, void *s, int idx)` |
| `u3x_cin_scan_free` | `void u3x_cin_scan_free(uintptr_t base, void *s, uint8_t *st)` |
| `u3x_cin_flags` | `void u3x_cin_flags(uint8_t *st)` |
| `u3x_cin_scan` | `void u3x_cin_scan(uintptr_t base, void *s, uint8_t *st)` |
| `u3x_cin_netinit` | `void u3x_cin_netinit(uintptr_t base, void *s, const char *data_root)` |
| `u3x_rfc2822` | `void u3x_rfc2822(char *out, const int32_t *local, const int32_t *utc)` |

Internal helpers, constant names and parameter names are free. Keep internal helpers in a namespace of your own:
`u3x_fixes.cpp` already holds many unrelated file-local functions with short common names.

Inside the group the functions may call each other directly. Exception: a set-up started from `u3x_film_open` or
`u3x_cinema` goes through the C export `u3h_cin_netinit(base, s)`, because only the C part knows `data_root`.

Callers (unchanged, for context):

| Function | Called by |
|---|---|
| `u3x_cinema` | Cinema row and Cinema button of the lobby (two places in the C++ part) |
| `u3x_film_toggle_list` | value stub on the (empty) event handler of the local / online switch button, image 0x665400 |
| `u3x_film_progress_page` | value stub on the progress pages' (empty) event handler, image 0x6648a0 |
| `u3x_film_open` | value stub on entry to the film writer's Open, image 0x6a2760 |
| `u3x_film_protect` | the C part's stub dispatcher: Protect button (`on` = 1), Unprotect button (`on` = 0) |
| `u3x_film_select` | `u3x_cinema` (film 0); the Cinema list page (another group) when a row is picked |
| `u3x_cin_scan_free` | `u3x_film_open` only |
| `u3x_cin_flags` | this group; the C export `u3h_cin_flags` (used by another group's film delete) |
| `u3x_cin_scan` | this group; the C export `u3h_cin_scan` (used by another group's film delete) |
| `u3x_cin_netinit` | the C export `u3h_cin_netinit`, which passes `"/data"` (PC build) or `"/download0/u3mp"` (PS4 build); run at every NetInit and on first Cinema use |
| `u3x_rfc2822` | the scan (this group) only |

Parameters: `base` = load address of the game image (every image offset X below is the address `base + X`); `s` =
the helper's state object (5.2); `st` = a film stream object of the game (5.3; callers pass the film state W, but the
functions work on the `st` they are given); `data_root` = text, the helper's writable directory, no trailing slash;
`idx` = row of list A; `on` = non-zero for Protect, 0 for Unprotect; `r` = the saved 64-bit registers of the
interrupted game function (`r[4]` = its first argument, `r[5]` its second); `out` = a buffer of at least 64 bytes;
`local`, `utc` = two calendar records (5.6).

Results: `u3x_film_open` always 0 (the stub then lets the game's Open run); `u3x_film_protect`,
`u3x_film_progress_page` and `u3x_film_toggle_list` always 1; `u3x_film_select` 0 or -1 (6.5).

## 3. Build constraints

- Flags: the line in `reimpl2/CONVENTIONS.h`, here `--target=x86_64-unknown-elf -std=c++20 -O2 -ffreestanding
  -fno-builtin -fPIC -fvisibility=hidden -mno-red-zone -fno-stack-protector -mno-sse -fno-exceptions -fno-rtti
  -fno-jump-tables -nostdlibinc`; no library, no heap.
- Every function `U3X_FN`; texts and other constant tables `U3X_RO` (no string literal outside a `U3X_RO` array); a
  0x1e90-byte spare entry for `u3x_sort_films` is a `U3X_BSS` array of the new part. No static tables of game values.
- Game data: `at<Type>(base + X)`; fields `rd<Type>(pointer, offset)`; game functions `game_call<Result>(base + X, ...)`;
  a function whose address is stored in memory is called through that address with the System V convention.
- Stack: path buffers of 0x180 bytes are fine; avoid 0x1e90-byte or 0x800-byte stack blocks (ExtState+0x3270 is
  reserved for directory reading, 5.1).

## 4. Existing project functions the new code may call

Declare them `extern "C"` exactly as below (`u3h_ext` already comes with CONVENTIONS.h).

```
uint8_t *u3h_cin_state(uintptr_t base);
void u3h_cin_netinit(uintptr_t base, void *s);
char *u3h_cin_path(char *out, int size, const char *dir, const char *name);
const int32_t *u3h_cin_localtime(const int64_t *t);
int u3h_cin_game(uintptr_t base, void *s, int16_t *game, uint8_t *st);
void u3h_j07_rec(uintptr_t base);
int u3h_show(uintptr_t base, void *s, uint32_t page, int silent);
void u3h_show_dialog(uintptr_t base, void *s, uint32_t body, uint32_t title, uint32_t action, int32_t buttons,
                     uint32_t extra, uint32_t close);
int u3h_lan_party_size(uintptr_t base);
int u3x_cin_mkdirs(void *s, const char *path);
void u3x_cin_stream_init(uintptr_t base, uint8_t *st, const char *data_root);
void u3x_film_record_header(uintptr_t base, uint8_t *st);
void u3x_film_entry_copy(uint8_t *to, const uint8_t *from);
void u3x_sort_films(uint8_t *list, int count, uint8_t *spare);
```

Black boxes (their behaviour is not part of this group):

| Function | Role |
|---|---|
| `u3x_sort_films(list, count, spare)` | Reorders the first `count` entries by the s64 at +0x208, largest first; equal values keep their relative order; `spare` = 0x1e90 bytes of scratch. |
| `u3x_film_record_header(base, st)` | Writes the record-mode film header into the header area of `st`. |
| `u3x_film_entry_copy(to, from)` | Copies a 0x1e90-byte entry apart from its bytes 0x201..0x207. |
| `u3x_cin_stream_init(base, st, data_root)` | In stream `st`: the five u32 at 0x08..0x18 = 0; 0x1c78000e at 0xa0; at 0xb9 the text `data_root` + `/cinema14/` + the player's online id (image offset 0x17d6010), at most 0x7f characters. Calls nothing. |
| `u3x_cin_mkdirs(s, path)` | Creates directory `path` together with any missing ancestors. Returns 0 when the directory is present afterwards, -1 otherwise. |
| `u3h_show_dialog(...)` | Fills the game's dialog record and opens the dialog page. |
| `u3h_show(base, s, page, 0)` | Opens the menu page with that id. |
| `u3h_lan_party_size(base)` | Number of members of the local party. |
| `u3h_j07_rec(base)` | Records the film writer's current state in a diagnostic ring. |
| `u3h_cin_state(base)` | The film state W = address of image offset 0x17c3ba8. `base + 0x17c3ba8` may be used instead. |
| `u3h_cin_path(out, size, dir, name)` | Writes `dir`, `/`, `name` into `out`, cut after `size` - 1 characters, NUL-terminated; returns `out`. Pure. |
| `u3h_cin_netinit(base, s)` | Runs `u3x_cin_netinit` with the build's `data_root`. |
| `u3h_cin_localtime(&t)` | Calendar record (5.6) of `t` seconds since 1970, in a static record of the C part; never null. The port has no time zone, so the fields are UTC. |
| `u3h_cin_game(base, s, &g, st)` | Checks net game index `g` against the game's net game table, possibly using the header in `st`+0x140 (its word at +8) as a fallback, and may replace `g`; 0 = the net game must not be selected. |

### 4.1 Platform functions (the file system)

The helper reaches the file system only through these functions: the same kernel ABI on the PS4 and in the PC runtime
(which implements it on Windows and on Linux). They are pointers stored in the helper's memory; call them through
those pointers, never through an OS library. All use the System V convention.

| Pointer at | Name used here | Type |
|---|---|---|
| ExtState + 0x3228 | StatFile | `int32_t (*)(const char *name, void *out_record)` |
| ExtState + 0x3220 | Unlink | `int32_t (*)(const char *name)` |
| ExtState + 0x3218 | ListDir | `int32_t (*)(int32_t dir_handle, void *records, int32_t capacity, int64_t *base_word)` |
| ExtState + 0x3210 | MakeDir | `int32_t (*)(const char *name, int32_t permissions)` |
| `s` + 56 | FileClose | `void (*)(int32_t handle)` (any result unused) |
| `s` + 40 | FileRead | `int64_t (*)(int32_t handle, void *into, uint64_t count)` |
| `s` + 32 | FileOpen | `int64_t (*)(const char *name, int32_t how, int32_t permissions)` |

| Function | Contract |
|---|---|
| StatFile | 0 = the path exists and the 0x78-byte record is filled; any other value = it does not. Record: +0x48 s64 size in bytes, +0x28 s64 modification time (seconds since 1970), +8 u16 file mode. |
| Unlink | Deletes a file. < 0 = failed, any other value = deleted. |
| ListDir | Fills `records` with the next directory records of `dir_handle`; result = bytes placed (0 = end, < 0 = error). `base_word` points to a 64-bit word the call may write; its value is not used. Record: +8 the name (NUL-terminated, at most 255 characters), +6 u8 type (4 = directory, 8 = regular file), +4 u16 record length in bytes (the next record starts that far on). |
| MakeDir | Creates one directory; permissions 0x1c0 (owner read, write, search). 0 = created. |
| FileClose | Releases a handle. Every handle opened is released before the function that opened it returns. |
| FileRead | Reads up to `count` bytes at the file position; result = bytes read (fewer at the end of the file). |
| FileOpen | `how`: 0x601 = write only, create when missing, truncate to empty; 0x20000 = open a directory for listing; 0 = read only. `permissions` = mode bits for a new file (0x180 = owner read and write; 0 otherwise). The handle is the result's lower half (32 bits) read as s32: >= 0 a handle, < 0 an error. |

Only the effects of these calls are judged: which files and directories exist afterwards, what they contain, and the
memory written. StatFile, ListDir, FileRead, FileClose and FileOpen for reading or listing are queries: they are free
in count and order, as long as every handle is released and the outcomes below hold.

### 4.2 Game functions and native pointers (integer and pointer arguments only)

| Where | Arguments | Meaning |
|---|---|---|
| party lock = the pointer at (table + 0x40), which may be null; table = the pointer at backend + 0 | (backend, party session = address of image offset 0x17dc298, s32 1); result unused | Locks the party session. |
| native 2 = the pointer at `s` + 784 (may be null) | (net game manager = address of image offset 0x17cb060, s32 index, null pointer, u32 0xc); result unused | Selects a net game; index -1 = none. |
| image offset 0x652200 | (the menu = address of image offset 0x17bd080, s32 0); result unused | Steps the menu back one page. |

## 5. Records and layouts

All values little-endian. "Text" = NUL-terminated bytes.

### 5.1 ExtState (address from `u3h_ext()`)

| Offset | Type | Meaning |
|---|---|---|
| 0xcd000 | 0x20000 bytes | buffer for the second film bit stream |
| 0xad000 | 0x20000 bytes | buffer for the writer's film bit stream |
| 0x86340 | 20 entries of 0x1e90 bytes | list B storage (online files) |
| 0x60000 | 20 entries of 0x1e90 bytes | list A storage (local films) |
| 0x40bc | u32 | counter: bit streams given their settings |
| 0x40b4 | u32 | counter: list switches |
| 0x40ac | u32 | refresh target: page id opened once the refresh has finished; 0 = step back instead |
| 0x40a8 | u32 | refresh done flag (non-zero = done) |
| 0x40a4 | u32 | counter: record headers written |
| 0x40a0 | u32 | counter: writer Open hook calls |
| 0x4098 | u32 | net game index of the film selected last (s16, sign-extended) |
| 0x4094 | u32 | first stream word of the film selected last |
| 0x4090 | u32 | counter: set-ups run |
| 0x3a70 | u32 | switch word; bit 1 (value 2) = Cinema port built in |
| 0x3270 | 0x800 bytes | reserved for directory listing (contents not judged) |
| 0x324c | u32 | result of the last scan's directory open (handle or error, lower 32 bits) |
| 0x3248 | u32 | counter: list places freed before a recording |
| 0x3244 | u32 | counter: rejected film files deleted by scans |
| 0x3240 | u32 | number of films the last scan listed |
| 0x323c | u32 | result of the last film directory creation (0 or 0xffffffff) |
| 0x3230 | u32 | 1 once the set-up has run, else 0 |
| 0x3210 .. 0x3228 | 4 pointers | the kernel functions of 4.1 |

### 5.2 The state object `s`

+784 native 2 (4.2); +728 u32 lobby error code; +56 / +40 / +32 the file functions of 4.1.

### 5.3 Film stream (the writer = film state W at image offset 0x17c3ba8; the reader R at image offset 0x17c5cf8)

| Offset | Type | Meaning |
|---|---|---|
| 0x1fc9 | u8 | cleared by the set-up |
| 0x1e8c | s32 | set to -1 by the set-up |
| 0x1e60 | pointer | list B |
| 0x1e58 | s32 | online file count (never written here) |
| 0x1e50 | pointer | list A |
| 0x1e4c | s32 | local film count |
| 0x1e48 | s32 | selected local film |
| 0x1dc8 | text, 0x80 bytes | film directory path below `data_root`, ending in `/` |
| 0x1dc0 .. 0x1dc7 | u8 each | Cinema page buttons: 0x1dc0 Protect, 0x1dc1 Delete, 0x1dc2 Unprotect, 0x1dc3 Upload (1 = offered); 0x1dc4 .. 0x1dc7 always 0 |
| 0x140 | 0x1c78 bytes | header of the selected / open film |
| 0xb9 | text, 0x80 bytes | the film directory D (absolute, no trailing `/`) |
| 0xa0 | u32 | header version 0x1c78000e |

Only W has the fields from 0x1dc0 on.

### 5.4 Film list entry (0x1e90 bytes)

| Offset | Type | Meaning |
|---|---|---|
| 0x218 | 0x1c78 bytes | the film's header: +0 u32 header version, +4 s32 online flag of the recording |
| 0x214 | u32 | mode word; the film is unprotected exactly when (mode AND 0x180) = 0x180 |
| 0x210 | u32 | file size, lower 32 bits |
| 0x208 | s64 | modification time, seconds since 1970 |
| 0x200 | u8 | 0 for every listed film |
| 0x100 | text, 0x100 bytes | file name |
| 0x000 | text | date text of the modification time (6.12) |

### 5.5 Film files and markers

A film file = a 0x1c78-byte header followed by the recorded stream; the stream's first two little-endian u32 words
are the stream format and a word whose low 16 bits (signed) are the net game index. The port cannot change file
permissions, so protection lives on disk as an empty file: film N counts as protected while `D/p/N` exists (the
"marker" of N). Markers whose film is gone are left alone.

### 5.6 Calendar record

Nine s32: [0] second, [1] minute, [2] hour, [3] day of month, [4] month (0 = January), [5] year minus 1900, [6] day of
week (0 = Sunday), [7] day of year (0 = 1 January), [8] unused.

### 5.7 Image data

| Image offset | Type | Meaning |
|---|---|---|
| 0x17dc298 | object | party session: +0x12e8 and +0x12e4 u32 (equal = this machine owns the session), +0x18 u64 (0 = no session joined), +8 pointer to its backend (may be null) |
| 0x17d7b09 | u8 | debug switch: non-zero = films are kept whatever their online flag |
| 0x17d603c | u32 | net menu mode; 4 = Cinema |
| 0x17d6010 | text | the player's online id |
| 0x17d5c6c, 0x17d5c68 | s32 each | online play words |
| 0x17c3850 | record | second film bit stream: +0x10 u32, +0xc u32 capacity in bits, +8 u32 bit position, +0 pointer to its buffer |
| 0x17c3838 | record | the writer's film bit stream, same layout |
| 0x16e7168 | u8 | list flag F: 0 = the online list is shown, non-zero = the local list |

### 5.8 Ids and texts

Fixed texts this group writes or builds paths with (each goes in a `U3X_RO` array): the subdirectory name `p`; the
path separator `/`; the relative directory start `cinema14/`; the date text's separators (`, `, a space, `:`,
` +`, ` -`); the English month abbreviations Jan .. Dec and weekday abbreviations Sun .. Sat (6.12). There is no game
table for them.

Pages: progress page 0x1d84d11e; film list page 0x735c4dbe. Dialog bodies: 0x06718e75 (no Cinema in a party),
0x5d425a5b (no online films), 0x2760b1fd (no local films). Dialog title 0xc6467f2d; dialog close id 0xe1e040aa;
action id of the party dialog 0x3a586923. Lobby error code 5.

## 6. Rules

### 6.1 Terms

- **Cinema on**: bit 1 of ExtState+0x3a70 is set, and the pointers at ExtState+0x3228, +0x3220, +0x3218 and +0x3210
  are all non-null. It does not change during a call (a change in the middle is not judged).
- **Online now**: 1 when at least one of the s32 at image offsets 0x17d5c6c / 0x17d5c68 is non-zero, else 0.
- **Unprotected**: entry mode word AND 0x180 equals 0x180; otherwise protected.
- **E (selected entry)**: entry number (W+0x1e48) of list A, read from the storage as it is. Selections 0..19 are
  judged; others are not.
- **Button rule B**: the outcome of `u3x_cin_flags` on W (6.6).
- **Scan rule S**: the outcome of `u3x_cin_scan` on the given stream (6.10).

All work is done on the calling thread before the function returns: it starts no thread, waits for nothing, takes no lock and defers nothing. Callers
rely on lists, counts and flags being final when the call returns.

### 6.2 `u3x_cinema(base, s)`: Cinema chosen in the lobby

| Case | Outcome |
|---|---|
| native 2 present, party size <= 1 | the entry outcome below |
| native 2 null, party size <= 1 | `s`+728 = 5; nothing else |
| `u3h_lan_party_size(base)` > 1 | `u3h_show_dialog(base, s, 0x06718e75, 0xc6467f2d, 0x3a586923, 0, 0, 0xe1e040aa)`; nothing else |

Entry outcome:

- Net menu mode (image offset 0x17d603c) = 4, already in place when any of the calls below is made.
- Party lock: called once with (backend, session, 1) when this machine owns the session (+0x12e4 = +0x12e8) or no
  session is joined (+0x18 = 0), and the backend pointer and its lock pointer are both non-null. Otherwise not called.
- Cinema on: the set-up through `u3h_cin_netinit(base, s)` when ExtState+0x3230 is 0; then the Scan rule S on W.
- Native 2 called with (manager, -1, null, 0xc).
- Cinema on: the outcome of `u3x_film_select(base, s, 0)` (6.5; its result is not used).
- `u3h_show(base, s, 0x1d84d11e, 0)` once; at that call ExtState+0x40ac = 0x735c4dbe and ExtState+0x40a8 = 0. No
  further scan. At return ExtState+0x40a8 = 1.

Required orders on this path, each with its reason (native 2, `u3h_cin_game`, the party lock and `u3h_show` are game
calls of unknown internals, so a later one may read game state an earlier step leaves):

- The progress page call comes after native 2 with -1 and after the select's calls (when made): it may read the net
  game choice, the selection and the buttons they leave.
- The select's calls (`u3h_cin_game`, native 2 with the film's net game) come after native 2 with -1: the film's net
  game must be the last one chosen. They also come after the scan, whose list the select reads.
- Native 2 with -1 comes after the scan (it may read the film state the scan leaves) and after the party lock, when
  that is made (it may read the party session state the lock leaves).
- The scan comes after the set-up, when that is made: the scan works on the directory and the lists the set-up gives
  W (a set-up after it would also clear the lists again).
- The party lock's position relative to the set-up and the scan is free (either may come first).

With Cinema off the path still sets the mode, locks, deselects and opens the progress page (which then stays, since
its handler does nothing while Cinema is off).

### 6.3 `u3x_film_toggle_list(base, s)`

Result 1. Cinema off: nothing. Otherwise, with F0 = the list flag (image offset 0x16e7168) on entry:

- `u3h_show(base, s, 0x1d84d11e, 0)` is called once. At that call these are already in place: ExtState+0x40a8 = 0,
  ExtState+0x40ac = 0, and the list flag = F0 with bit 0 inverted (its other bits kept).
- ExtState+0x40b4 is one higher at return than on entry.
- F0 non-zero: no scan. F0 = 0 (switching to the local list): after that page call has returned, the Scan rule S on W.
- At return ExtState+0x40a8 = 1.

### 6.4 `u3x_film_progress_page(base, s, r)`

Result 1. `r[4]` points to the page event (s32 array); word 0 = event kind. The rows are disjoint:

| Row | Condition | Outcome |
|---|---|---|
| 1 | Cinema off | nothing |
| 2 | Cinema on; `r[4]` null | nothing |
| 3 | Cinema on; `r[4]` non-null; kind 6; ExtState+0x40a8 non-zero | navigation, then the empty-list dialog (below) |
| 4 | Cinema on; `r[4]` non-null; kind 6; ExtState+0x40a8 = 0 | nothing |
| 5 | Cinema on; `r[4]` non-null; kind 4, 3 or 2 | Button rule B on W |
| 6 | Cinema on; `r[4]` non-null; any other kind | nothing |

Navigation, with T = ExtState+0x40ac: T = 0 gives game function 0x652200 with (menu, 0); T non-zero gives
`u3h_show(base, s, T, 0)`.

Empty-list dialog, judged on the values after the navigation call returned:

| F (list flag) | Count | Outcome |
|---|---|---|
| 0 | online count W+0x1e58 not 0 | none |
| 0 | online count W+0x1e58 = 0 | `u3h_show_dialog(base, s, 0x5d425a5b, 0xc6467f2d, 0, 0, 0, 0xe1e040aa)`, and after it returns F = 1 |
| non-zero | local count W+0x1e4c not 0 | none |
| non-zero | local count W+0x1e4c = 0 | `u3h_show_dialog(base, s, 0x2760b1fd, 0xc6467f2d, 0, 0, 0, 0xe1e040aa)` |

The done flag and the target stay as they are (a later kind-6 event repeats row 3).

### 6.5 `u3x_film_select(base, s, idx)`

W = film state, L = its list A pointer.

| Case | Result | Effects |
|---|---|---|
| L non-null, `idx` < count (W+0x1e4c, signed compare), file `D/<name of entry idx>` opens for reading | 0 | below |
| L non-null, `idx` < count, that file cannot be opened | -1 | W+0x1e48 = `idx`; nothing else (buttons not recomputed) |
| L null, or `idx` >= count | -1 | none |

Effects of the first row. Let w0, w1 = the two u32 words that follow the header in the file (0 for any byte the file
does not have), and g = the low 16 bits of w1 as s16.

End state, in any order of writing:

| Where | Value |
|---|---|
| ExtState+0x4098 | g sign-extended (the value from the file) |
| ExtState+0x4094 | w0 |
| W buttons | Button rule B |

Required chain (each step in place before the next): W+0x1e48 = `idx` and W+0x140 = the file's first 0x1c78 bytes
(when the file is shorter, the bytes it has; the rest of the area is not judged); then `u3h_cin_game(base, s, &g, W)`,
called exactly once (it may read that header); then, only when it returned non-zero and native 2 is non-null, native 2
called once with (manager, the value of g after that call, null, 0xc). Otherwise native 2 is not called.

Negative `idx` is not judged. This function does not test Cinema on.

### 6.6 `u3x_cin_flags(st)`: Cinema page buttons (Button rule B)

E = entry (`st`+0x1e48) of list A. The name search covers the first (`st`+0x1e58) entries of list B; it covers none
when the list B pointer is null or that count is 0. A name matches when it is equal byte for byte up to and including
the NUL.

| Byte of `st` | List A present | List A null |
|---|---|---|
| 0x1dc4 .. 0x1dc7 | 0 | 0 |
| 0x1dc3 (Upload) | 1 when no searched list B entry has E's name (+0x100), else 0 | 0 |
| 0x1dc2 (Unprotect) | 1 when E is protected, else 0 | 0 |
| 0x1dc0, 0x1dc1 (Protect, Delete) | 1 when E is unprotected, else 0 | 0 |

Nothing else is written. Negative online counts are not judged.

### 6.7 `u3x_film_protect(base, s, on)`

Result 1. W = film state; L = its list A pointer.

| Case | Outcome |
|---|---|
| L null | nothing |
| L non-null, Cinema off | nothing |
| L non-null, Cinema on, `on` non-zero | directory `D/p` exists afterwards when it can be created (MakeDir, permissions 0x1c0; a failure is not reported); the marker `D/p/<E's name>` is created empty or truncated to empty (FileOpen how 0x601, permissions 0x180, then released). E's mode word = 0x100 when that open gave a handle, else unchanged. Rule B holds on W at return. |
| L non-null, Cinema on, `on` = 0 | directory `D/p` exists afterwards when it can be created; the marker `D/p/<E's name>` is removed (Unlink). E's mode word = 0x180 when afterwards nothing exists at the marker path (StatFile fails), else unchanged. Rule B holds on W at return. |

### 6.8 `u3x_film_open(base, s, r)`: hook at the film writer's Open

Result 0.

| Case | Outcome |
|---|---|
| low 8 bits of `r[5]` non-zero | no other effect |
| low 8 bits of `r[5]` = 0 (record mode; higher bits ignored), `r[4]` not the address of W | no other effect |
| low 8 bits 0, `r[4]` = W, Cinema off | no other effect |
| low 8 bits 0, `r[4]` = W, Cinema on | the recording chain below |

In every case ExtState+0x40a0 is one higher at return than on entry.

Recording chain, in this order: the set-up through `u3h_cin_netinit(base, s)` when ExtState+0x3230 is 0;
`u3h_j07_rec(base)`; the `u3x_cin_scan_free` outcome on W (6.9); `u3x_film_record_header(base, W)` when the count
(W+0x1e4c) after that outcome is not 20. ExtState+0x40a4 is one higher at return than on entry exactly when that
header call was made, else unchanged. The order is required: `u3h_j07_rec` records the writer state, which the set-up
prepares and the scan_free then changes, so it must see the state after the set-up and before the scan_free; the
header call depends on the count the scan_free leaves.

When 20 films remain, the recording is refused by the game's own Open (not by this group).

### 6.9 `u3x_cin_scan_free(base, s, st)`: a free list place before recording

First the Scan rule S on `st`. Then:

| Case | Outcome |
|---|---|
| count 20, and some unprotected entry's file `D/<name>` can be deleted | the deleted one is the highest-index unprotected entry whose Unlink succeeds (result >= 0); unprotected entries with a higher index whose Unlink failed stay. Entries after the deleted one move one place towards the front (entry k+1 becomes entry k, as `u3x_film_entry_copy` copies); count = 19; ExtState+0x3248 grows by 1 |
| count 20, no unprotected entry, or every Unlink fails | count stays 20; no other change |
| count not 20 | nothing more |

Entry 19 after a deletion is not judged.

### 6.10 `u3x_cin_scan(base, s, st)`: list the films of D (Scan rule S)

L = list A pointer of `st` (+0x1e50).

| Case | Outcome |
|---|---|
| L non-null, D opens as a directory | ExtState+0x324c = the handle; the listing outcome below. |
| L non-null, D cannot be opened as a directory | ExtState+0x324c = the open result (lower 32 bits); `st`+0x1e4c = 0, ExtState+0x3240 = 0; no file is touched. |
| L null | `st`+0x1e4c = 0; nothing else (no file access, no counter). |

Listing outcome. The regular files of D (records of type 8; other types are ignored) are taken in the order the
listing delivers them, until the listing ends (ListDir result 0 or less) or 20 good films have been found. A record
whose length is below 8 is malformed: it and the rest of its block are ignored, and listing goes on with the next
block. Each regular file falls in exactly one class:

| Class | Condition | Effect |
|---|---|---|
| good | not beyond; at least 0x1c78 bytes of the file can be read (what FileRead returns counts), its header word 0 = `st`+0xa0, (its header s32 at +4 = online now, or the debug switch is non-zero), it opens for reading and StatFile succeeds for it | listed |
| rejected | not beyond; it opens for reading and StatFile succeeds for it, but it is not good | the file is deleted (Unlink; its result does not matter) and ExtState+0x3244 grows by 1 |
| unreadable | not beyond; it cannot be opened for reading, or StatFile fails for it | none (stays on disk, not listed) |
| beyond | it comes after the 20th good film | none (not read, not deleted) |

Then, with n = number of good films:

- Entries 0 .. n-1 of L hold the good films, largest modification time first; films with equal times keep listing
  order (`u3x_sort_films` gives exactly this).
- `st`+0x1e4c = n and ExtState+0x3240 = n. The selection is not changed. What the scan leaves in entries from n on is
  not judged.
- Fields of a listed film's entry: +0x218 = the file's first 0x1c78 bytes; +0x214 = 0x100 when the marker `D/p/<name>`
  exists, else the u16 file mode (StatFile +8) zero-extended; +0x210 = the size's lower 32 bits (StatFile +0x48);
  +0x208 = mtime (StatFile +0x28); +0x200 = 0; +0x100 = the file name; +0x000 = the date text of 6.12 for the record
  `u3h_cin_localtime(&mtime)` given as both `local` and `utc` (so the zone is always `+0000`). Bytes behind the NUL of
  the two texts and the bytes 0x201..0x207 are not judged.

Paths are `D/<name>` and `D/p/<name>` (as `u3h_cin_path` builds them, 0x180-byte buffers).

### 6.11 `u3x_cin_netinit(base, s, data_root)`: set-up

When Cinema is not on: nothing at all. Otherwise the end state is:

| Where | End state |
|---|---|
| ExtState+0x3230 | 1 |
| ExtState+0x323c | the result of `u3x_cin_mkdirs(s, D of W)` once D is written (0, or -1 stored as 0xffffffff); a failure changes nothing else |
| ExtState+0x4090 | old value + 1 |
| ExtState+0x40bc | old value + 2 |
| ExtState+0x60000 and +0x86340 (both list storages) | all 20 × 0x1e90 bytes zero |
| bit stream records at image offsets 0x17c3838 and 0x17c3850 | buffer pointer: a null one becomes ExtState+0xad000 (for 0x17c3838) / ExtState+0xcd000 (for 0x17c3850), a non-null one is kept; bit position (+8) 0; capacity (+0xc) 0x100000; +0x10 = 0 |
| W (image offset 0x17c3ba8) | `u3x_cin_stream_init(base, W, data_root)` applied, so D = `data_root/cinema14/<id>` |
| W+0x1dc0 .. 0x1dc7 | all 0 |
| W+0x1dc8 | text `cinema14/` + online id + `/`, cut after 0x7f characters, NUL-terminated (example `cinema14/Bob/`; an empty id gives `cinema14//`) |
| W+0x1e48, W+0x1e4c | unchanged |
| W+0x1e50 | ExtState+0x60000 (list A) |
| W+0x1e58 | unchanged |
| W+0x1e60 | ExtState+0x86340 (list B) |
| W+0x1e8c | -1 |
| W+0x1fc9 | 0 |
| R (image offset 0x17c5cf8) | `u3x_cin_stream_init(base, R, data_root)` applied |
| file system | D of W and its missing ancestors exist when they can be created (`u3x_cin_mkdirs`); nothing else changes |

A second set-up repeats all of it (lists zeroed again). Bytes behind the NUL of W+0x1dc8 are not judged.

### 6.12 `u3x_rfc2822(out, local, utc)`: date text

Formats a calendar record as an RFC 2822 date-time `Www, DD Mon YYYY hh:mm:ss +zzzz`; calls nothing:

| Part | Content |
|---|---|
| `Www` | `local[6]` modulo 7 as Sun, Mon, Tue, Wed, Thu, Fri, Sat (0 = Sun) |
| `, ` | fixed |
| `DD` | `local[3]` as at least 2 digits |
| ` Mon ` | a space, `local[4]` modulo 12 as Jan, Feb, Mar, Apr, May, Jun, Jul, Aug, Sep, Oct, Nov, Dec (0 = Jan), a space |
| `YYYY` | `local[5]` + 1900 as at least 4 digits |
| ` hh:mm:ss` | a space, `local[2]`, `:`, `local[1]`, `:`, `local[0]`, each as at least 2 digits |
| ` +zzzz` | ` +` when the zone Z (below) is 0 or more, ` -` when it is negative; then floor(abs(Z) / 60) as at least 2 digits, then abs(Z) modulo 60 as 2 digits |

"As at least n digits": a `-` first for a negative value, then the decimal digits of its magnitude with leading zeros
up to n digits; longer numbers are written in full.

Zone Z in minutes = d × 1440 + (local[2] - utc[2]) × 60 + (local[1] - utc[1]). The day step d comes from the day
count c = (local[5] - utc[5]) × 366 + (local[7] - utc[7]):

| c | d |
|---|---|
| -2 or less | +1 |
| -1, 0 or 1 | c |
| 2 or more | -1 |

c and Z are exact integers (they may exceed 32 bits). Of `utc` only [1], [2], [5] and [7] matter.

Length: the result is the first 63 characters of that text (all of it when shorter), followed by a NUL. At most 64
bytes of `out` are written; bytes behind the NUL are not judged.

Judged inputs: `local[4]` and `local[6]` not negative; `local[5]` + 1900, each difference `local[k] - utc[k]` (k = 1,
2, 5, 7) and the hour difference × 60 within the s32 range. Other inputs are not judged.

## 7. Edge cases

| Input | Outcome |
|---|---|
| Cinema entry, Cinema off | mode 4, lock, native 2 (-1), progress page with target 0x735c4dbe, done 1; no set-up, scan or select |
| Toggle, list flag 3 / 2 | becomes 2 / 3; no scan in either case |
| Progress page, online count negative | no dialog; F unchanged |
| Open hook, `r[5]` = 0x700 (low byte 0) | record mode: the full outcome |
| Select, net word low half 0xffff | g = -1; ExtState+0x4098 = 0xffffffff |
| Select, `idx` = count | -1, nothing changes |
| Buttons / protect, selection 0..19 but >= count | E is the storage entry as it is (its contents after a scan are not judged) |
| Protect `on` = 1, marker cannot be created | mode word unchanged; buttons recomputed |
| Protect `on` = 0, marker cannot be removed | mode word unchanged |
| Protect `on` = 0 with no marker present | mode word 0x180 (no marker afterwards) |
| Scan, a rejected file listed after the 20th good film | untouched; one listed before it: deleted |
| Scan, more than 20 good films | the first 20 in listing order are listed; the rest of the directory is left alone |
| Scan, subdirectories (including `p`) and marker files | ignored; never deleted |
| Scan, header online flag 2 with the debug switch 0 | rejected (never equals online now) |
| Scan, file shorter than 0x1c78 bytes | rejected (deleted) |
| Scan, file exactly 0x1c78 bytes long with a good header | good (listed) |
| Scan, D missing | count 0, ExtState+0x324c = the negative open result, no deletion |
| Scan, ListDir fails (< 0) part-way | listing stops; films found so far are listed |

## 8. Examples

### 8.1 Cinema entry (D with films `m1` (net game 4, mtime 500) and `m2` (net game 6, mtime 900))

| State | Calls in order | End |
|---|---|---|
| party of 2 | party dialog | nothing else |
| native 2 null | none | `s`+728 = 5 |
| first use, backend with lock, no session joined | lock; set-up; scan; native 2 (-1); `u3h_cin_game(6)`; native 2 (6); page 0x1d84d11e | mode 4 (already 4 at the lock), count 2, selection 0, done 1, target 0x735c4dbe |
| set-up done; session joined, +0x12e4 = 1, +0x12e8 = 2 | scan; native 2 (-1); `u3h_cin_game(6)`; native 2 (6); page 0x1d84d11e (no lock) | mode 4, count 2, selection 0, done 1, target 0x735c4dbe |
| set-up done; session joined, both 2 | lock; scan; native 2 (-1); `u3h_cin_game(6)`; native 2 (6); page | mode 4, count 2, selection 0, done 1, target 0x735c4dbe |
| set-up done; backend null, or lock pointer null | scan; native 2 (-1); `u3h_cin_game(6)`; native 2 (6); page (no lock) | mode 4, count 2, selection 0, done 1, target 0x735c4dbe |
| Cinema off | lock; native 2 (-1); page 0x1d84d11e | mode 4, no scan, no select, done 1, target 0x735c4dbe |
| Cinema on, empty D | lock; scan; native 2 (-1); page | count 0; the select returns -1 without calls |

### 8.2 Toggle (one good film on disk; done flag 9 before)

| F before | F after (also at the page call) | Scan | At the page call (done, target) | After (done, count) |
|---|---|---|---|---|
| 1 | 0 | no | 0, 0 | 1, 0 |
| 0 | 1 | yes, after the page call | 0, 0 | 1, 1 |
| 2 | 3 | no | 0, 0 | 1, 0 |

### 8.3 Progress page

| Kind | Done | Target | F | Counts (local / online) | Calls | F after |
|---|---|---|---|---|---|---|
| 5 | 1 | 0 | 1 | | none | 1 |
| 3 | any | any | 1 | | buttons recomputed | 1 |
| 6 | 1 | 0 | 2 | 0 / 0 | 0x652200(menu, 0); dialog 0x2760b1fd | 2 |
| 6 | 1 | 0 | 0 | 3 / 2 | 0x652200(menu, 0) | 0 |
| 6 | 1 | 0 | 0 | 3 / 0 | 0x652200(menu, 0); dialog 0x5d425a5b | 1 |
| 6 | 5 | 0x735c4dbe | 1 | 3 / 0 | page 0x735c4dbe | 1 |
| 6 | 1 | 0x735c4dbe | 1 | 0 / 0 | page 0x735c4dbe; dialog 0x2760b1fd | 1 |
| 6 | 0 | 0x735c4dbe | 1 | 0 / 0 | none | 1 |

### 8.4 Select (films `x0` mtime 300, `x1` 200, `x2` 100; stream words after the header as given)

| idx | Stream words | `u3h_cin_game` | Outcome |
|---|---|---|---|
| 1, `x1` cannot be opened | | not called | result -1, selection 1, buttons and header area unchanged |
| 3 (= count) | | not called | result -1, selection unchanged |
| 0 | native 2 null | returns 1 | `u3h_cin_game` called once, no native 2 call; result 0 |
| 0 | 14, 0xabcd0007 | sets g = 9, returns 1 | native 2 with 9; 0x4098 = 7 |
| 0 | 14, 0xabcd0007 | returns 0 | no native 2 call; buttons recomputed; result 0 |
| 2 | file ends 6 bytes after the header | returns 1 | 0x4094 = 14 (the bytes it has), g 0; native 2 with 0 |
| 1 | 0x55, 0x1234ffff | returns 1 | 0x4098 = 0xffffffff; native 2 with -1; result 0 |
| 0 | 14, 0xabcd0007 | returns 1 (called with selection 0 in place) | g 7; 0x4094 = 14, 0x4098 = 7; native 2 (manager, 7, null, 0xc); result 0 |

### 8.5 Buttons (E named `film1`; list B entries `film`, `film1`, `film12`)

| E mode | Online count | List B | Bytes 0x1dc0..0x1dc7 |
|---|---|---|---|
| list A null | | | 0 0 0 0 0 0 0 0 |
| 0x180 | 2 | null | 1 1 0 1 0 0 0 0 |
| 0x180 | 1 | present | 1 1 0 1 0 0 0 0 |
| 0x180 | 2 | present | 1 1 0 0 0 0 0 0 |
| 0x100, 0x80 or 0 | 0 | present | 0 0 1 1 0 0 0 0 |
| 0x180, 0x81b6 or 0x1ff | 0 | present | 1 1 0 1 0 0 0 0 |

### 8.6 Protect (selection 1 = `x1`)

| Call | Before | After |
|---|---|---|
| any | Cinema off | result 1, nothing written |
| `on` = 1 on `x0` (mode 0x81b6) | marker cannot be created | mode 0x81b6; buttons 1 1 0 1 0 0 0 0 |
| `on` = 0 | marker cannot be removed, mode 0x100 | mode 0x100; buttons 0 0 1 1 0 0 0 0 |
| `on` = 0 | no marker, mode 0x100 | mode 0x180 |
| `on` = 0 | marker exists | marker gone; mode 0x180; buttons 1 1 0 1 0 0 0 0 |
| `on` = 1 | marker exists | marker still exists (empty); mode 0x100 |
| `on` = 1 | no `p` directory | `D/p` and empty `D/p/x1` exist; mode 0x100; buttons 0 0 1 1 0 0 0 0 |

### 8.7 Writer Open hook

| `r[4]`, `r[5]` | State | Outcome |
|---|---|---|
| W, 0 | 20 films, only the newest `t00` unprotected | `t00` deleted; count 19; record header written |
| W, 0 | 20 films, all protected | `u3h_j07_rec`, scan; no header; count 20 |
| W, 0x700 | set-up not run, D missing, empty | set-up (D created), `u3h_j07_rec`, scan (0 films), record header; +0x40a4 = 1 |
| W, 0x101 | | +0x40a0 = 1 only |
| reader, 0 | | +0x40a0 = 1 only |
| W, 0 | Cinema off | +0x40a0 = 1 only |

### 8.8 Freeing a place (20 films `t00`..`t19`, mtimes 1000 down to 981)

| Protection | Unlink | Outcome |
|---|---|---|
| 19 films | | nothing deleted; count 19 |
| all | | nothing deleted; count 20 |
| none | `t19` fails | `t18` deleted, `t19` stays; count 19 |
| all but `t10` | all succeed | `t10` deleted; entries 10..18 = `t11`..`t19`; count 19 |
| none | all succeed | `t19` deleted; count 19; entries 0..18 = `t00`..`t18`; +0x3248 = 1 |

### 8.9 Scan (D = `/data/cinema14/Bob`, offline, debug switch 0; listing order as given; V = 0x1c78000e)

| File | Content | Outcome |
|---|---|---|
| `p/` | directory with markers `e` and `zz_orphan_marker` | ignored |
| `a` | header V, online 0, mtime 3000 | listed |
| `b_bad_version` | header 0x1c78000d | deleted |
| `c_online` | header V, online 1 | deleted |
| `d_short` | 0x1000 bytes | deleted |
| `e` | header V, online 0, mtime 5000, mode 0x81a4, marker present | listed, mode 0x100 |
| `f_noopen` | cannot be opened | left, not listed |
| `g` | header V, online 0, mtime 5000 | listed |
| `h_exact_header` | exactly 0x1c78 bytes, header V, mtime 1000 | listed, size 7288 |
| `subdir/` | directory | ignored |

Result: count 4, ExtState+0x3240 = 4, +0x3244 = 3; order `e` (5000), `g` (5000), `a` (3000), `h_exact_header`
(1000); `e`'s date text `Thu, 01 Jan 1970 01:23:20 +0000`, size 7544; `g`'s mode 0x81b6.

Online now (second online word 5): files `lan` (online 0) and `onl` (online 1) give one listed film `onl`; `lan` is
deleted. Debug switch 1: `lan`, `onl` and `two` (online 2) are all listed, nothing deleted.

Files `k00`..`k23` (mtime 100 + number; `k04`, `k09`, `k14`, `k19` have online flag 1, the rest are good), listed in
blocks of 3 records:

| Listing condition | Listed (count) | Deleted |
|---|---|---|
| normal (also 1 record per block, or all in one block) | `k23` .. `k00` without the four bad ones (20) | `k04`, `k09`, `k14`, `k19` |
| record of `k07` has length 4 | as above without `k07`, `k08` (18) | the four bad ones |
| record of `k06` (first of its block) has length 4 | as above without `k06`, `k07`, `k08` (17) | the four bad ones |
| third ListDir call returns -5 | `k05`, `k03`, `k02`, `k01`, `k00` (5) | `k04` |
| StatFile fails for `k04` and `k05` | 19 (no `k05`) | `k09`, `k14`, `k19` (`k04` stays) |

Files `k00`..`k29` (also `k24`, `k29` bad), 5 records per block: the 20th good film `k23` is in the middle of a block;
listed `k23` .. `k00` without the bad ones (20); deleted `k04`, `k09`, `k14`, `k19`; `k24`..`k29` untouched.

26 good films `f00`..`f25` (mtime 100 + (number mod 7) × 10) plus rejected `f03x` (listed after `f03`) and `f23x`
(after `f23`), one block: `f03x` deleted, `f23x` and `f20`..`f25` untouched; listed `f00`..`f19` in the order `f06,
f13, f05, f12, f19, f04, f11, f18, f03, f10, f17, f02, f09, f16, f01, f08, f15, f00, f07, f14`; count 20, +0x3244 = 1.

### 8.10 Set-up (online id `Bob`, `data_root` = `/data`, only `/data` exists)

D = `/data/cinema14/Bob`; W+0x1dc8 = `cinema14/Bob/`; directories `/data/cinema14` and `/data/cinema14/Bob` created;
ExtState+0x323c = 0; R's D the same; the bit stream at 0x17c3838 gets ExtState+0xad000, the one at 0x17c3850 (pointer
preset) keeps its pointer; both capacity 0x100000, position 0; counters 0x3230 = 1, 0x4090 = 1, 0x40bc = 2; preset
count 7, selection 3, online count 2 unchanged; W+0x1e8c = -1, W+0x1fc9 = 0, buttons all 0. With `/data` missing:
ExtState+0x323c = 0xffffffff, everything else as above.

### 8.11 Date text

| `local` (sec, min, hour, mday, mon, year-1900, wday, yday) | `utc` differs in | Text |
|---|---|---|
| 40,46,1,11,4,127,2,130 | equal | `Tue, 11 May 2027 01:46:40 +0000` |
| same | utc hour 0 | `Tue, 11 May 2027 01:46:40 +0100` |
| same | utc hour 6 | `Tue, 11 May 2027 01:46:40 -0500` |
| same | utc 20:16 of the day before (mday 10, wday 1, yday 129) | `Tue, 11 May 2027 01:46:40 +0530` |
| same | utc 05:16 | `Tue, 11 May 2027 01:46:40 -0330` |
| 0,0,0,1,0,70,4,0 | equal | `Thu, 01 Jan 1970 00:00:00 +0000` |
| 0,30,0,12,4,127,3,131 | utc 23:30, mday 11, wday 2, yday 130 | `Wed, 12 May 2027 00:30:00 +0100` |
| 0,30,23,11,4,127,2,130 | utc 00:30, mday 12, wday 3, yday 131 | `Tue, 11 May 2027 23:30:00 -0100` |
| 0,30,0,1,0,125,3,0 | utc 2024-12-31 23:30 (year 124, yday 365) | `Wed, 01 Jan 2025 00:30:00 +0100` |
| 0,30,0,1,0,126,4,0 | utc 2025-12-31 23:30 (year 125, yday 364) | `Thu, 01 Jan 2026 00:30:00 -4700` |
| 0,0,12,13,4,127,4,132 | utc mday 11, wday 2, yday 130 | `Thu, 13 May 2027 12:00:00 -2400` |
| 0,0,12,11,4,127,2,130 | utc mday 13, wday 4, yday 132 | `Tue, 11 May 2027 12:00:00 +2400` |
| 5,6,7,8,13,126,9,0 | equal | `Tue, 08 Feb 2026 07:06:05 +0000` |
| 1,2,3,4,5,-901,1,0 | equal | `Mon, 04 Jun 0999 03:02:01 +0000` |
| 1,2,3,4,5,10445,1,0 | equal | `Mon, 04 Jun 12345 03:02:01 +0000` (32 characters) |
| -5,7,123,-3,0,70,4,0 | equal | `Thu, -03 Jan 1970 123:07:-05 +0000` |
| 0,0,0,1,0,106,0,0 | utc year 842339022 | `Sun, 01 Jan 2006 00:00:00 +2400` |
| 0,27,13,1,0,106,0,0 | utc hour 32375059, minute 680811528 | `Sun, 01 Jan 2006 13:27:00 -4372190421` |

63-character limit (all equal records; mday, hour and minute 2000000000; month 0; year-1900 2000000000; wday 0):

| Seconds | Text (length) |
|---|---|
| 2000000000 | `Sun, 2000000000 Jan 2000001900 2000000000:2000000000:2000000000` (63) |
| 1234 | `Sun, 2000000000 Jan 2000001900 2000000000:2000000000:1234 +0000` (63, complete) |
| 12345 | `Sun, 2000000000 Jan 2000001900 2000000000:2000000000:12345 +000` (63, cut) |
| 123456789 | `Sun, 2000000000 Jan 2000001900 2000000000:2000000000:123456789 ` (63, cut after the space) |

## 9. Kept functions

Two functions of this group stayed as they were (`../reimpl2/G05/part.cpp`):

| Function | What it does |
|---|---|
| `int u3x_cin_mkdirs(void *s, const char *path)` | Makes sure the directory `path` exists, missing parents first. Result 0 when it exists or was made, -1 when it or a parent could not be made. |
| `void u3x_cin_stream_init(uintptr_t base, uint8_t *st, const char *data_root)` | Gives a film stream object its start values and its film directory. |

- `u3x_cin_mkdirs`: a directory counts as there when it can be opened as one (flags 0x20000). Directories are made with
  permissions 0x1c0. The parent is the part of the path before its last `/`, looked for in the first 0x7f characters;
  a path with no `/` beyond its first character has no parent. Example with only `/data` there: for
  `/data/cinema14/Bob` it makes `/data/cinema14` and then `/data/cinema14/Bob`.
- `u3x_cin_stream_init`: the five u32 at 0x08 to 0x18 become 0 and the u32 at 0xa0 becomes the header version
  0x1c78000e. The text at 0xb9 becomes `data_root`, `/cinema14/` and the player's online id (the text at image offset
  0x17d6010), at most 0x7f characters and a NUL; an empty id gives a directory that ends in `/`. It calls nothing.
