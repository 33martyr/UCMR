// ps3elf.h - the PS3 game executable (decrypted EBOOT, ELF64 big-endian PowerPC) and our network layer image:
// read the imports (PRX parameter block -> library stub entries -> NID table + stub-table slots), find each import's
// stub code, check the player's ELF against the installed update's EBOOT.BIN, and inject the layer.
//
// Injection changes the game image in exactly these ways, nothing else (layout_problems() holds before and after):
//   1. the first two empty PT_LOAD entries (offset = end of data, vaddr 0, size 0; flags 4 and 6) become our RX and RW
//      segments, with the game's own segment flags (0x400005, 0x600006); the third keeps its flags and gets the new
//      end-of-data offset;
//   2. our segments' bytes are appended at the end of the file (64 KiB aligned offsets), followed by a copy of the
//      section header table, and e_shoff points at the copy (the old table's bytes stay, unreferenced);
//   3. the first instruction of each hooked import's stub becomes `b <our entry>` (or, beyond +-32 MiB, the first four
//      become lis r12 / ori r12 / mtctr r12 / bctr: only r12 and ctr, both volatile at a call).
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ps3pkg {

using Bytes = std::vector<uint8_t>;

inline uint16_t be16(const Bytes &b, uint64_t o) { return (uint16_t)(b.at(o) << 8 | b.at(o + 1)); }
inline uint32_t be32(const Bytes &b, uint64_t o) { return (uint32_t)be16(b, o) << 16 | be16(b, o + 2); }
inline uint64_t be64(const Bytes &b, uint64_t o) { return (uint64_t)be32(b, o) << 32 | be32(b, o + 4); }
inline void put32(Bytes &b, uint64_t o, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.at(o + i) = (uint8_t)(v >> (24 - 8 * i));
}
inline void put64(Bytes &b, uint64_t o, uint64_t v) {
    put32(b, o, (uint32_t)(v >> 32));
    put32(b, o + 4, (uint32_t)v);
}

enum : uint32_t { PT_LOAD = 1, PT_PRX_PARAM = 0x60000002 };

struct Phdr {
    uint32_t type = 0, flags = 0;
    uint64_t offset = 0, vaddr = 0, paddr = 0, filesz = 0, memsz = 0, align = 0;
    bool empty_load() const { return type == PT_LOAD && filesz == 0 && memsz == 0 && vaddr == 0; }
};

struct Elf {
    Bytes data;
    uint64_t entry = 0, phoff = 0, shoff = 0;
    uint16_t shnum = 0, shentsize = 0;
    std::vector<Phdr> ph;
    // Parses an ELF64 big-endian PowerPC executable; throws std::runtime_error when it is not one.
    static Elf parse(Bytes file, const std::string &what);
    // File offset of virtual address `va` with `n` bytes inside one segment's file data, or -1.
    int64_t off(uint64_t va, uint64_t n = 1) const;
    uint32_t u32(uint64_t va) const;   // throws when va is not in the file
};

struct Import {
    std::string lib;
    uint32_t nid = 0, slot = 0;   // slot: address of the u32 the loader fills with the function's descriptor
};
std::vector<Import> read_imports(const Elf &e);

// slot address -> addresses of the stubs that load that slot into r12 (li r12,0 / oris r12,r12,hi / lwz r12,lo(r12)
// or lis r12,hi / lwz r12,lo(r12), followed by mtctr r0 / bctr), from the executable segments
std::map<uint32_t, std::vector<uint32_t>> find_stubs(const Elf &e);

// The installed update's EBOOT.BIN (a SELF, or an ELF from an earlier package) against the player's decrypted ELF:
// the entry point and every non-empty program header must agree. Returns "" when they do, else what differs;
// `checked` is false when the file is neither (nothing to compare).
std::string compare_with_eboot(const Elf &e, const Bytes &eboot, bool &checked);

// The layout rules every retail PS3 executable here follows (U3 1.19, U2 GOTY); an injected ELF must keep them (the
// first version broke 1, 3, 4 and 5, and RPCS3's loader reported "Unexpected segments state"). Returns the broken
// ones ("" = none):
//   1. PT_LOAD file offsets never decrease in table order
//   2. non-empty PT_LOADs come first, ascending in memory, not overlapping
//   3. every empty PT_LOAD's offset is the end of the last non-empty PT_LOAD's file data
//   4. all segment data lies before the section header table, which ends the file
//   5. non-empty PT_LOADs carry the PS3 access bit 0x400000 (SPU read), like the game's 0x400005 / 0x600006
//   6. p_offset and p_vaddr agree modulo p_align
//   7. TLS and the parameter segments lie inside a non-empty PT_LOAD
std::string layout_problems(const Elf &e);

// ------------------------------------------------------------------------------------------ the layer
// ps3net.bin: our image from its base to the end of the RW segment's file data (llvm-objcopy -O binary), starting
// with the layer header (ppu/glue.cpp). ps3net.elf (the linker's output) is read through its PT_LOADs instead.
struct HookRec {
    uint32_t addr = 0, nid = 0, entry = 0;
};
struct Layer {
    uint32_t base = 0, rx_end = 0, rw_start = 0, rw_file_end = 0, rw_end = 0, hooks_start = 0, hooks_end = 0,
             rec_size = 0, imports = 0, imports_cap = 0, config = 0, config_size = 0, toc = 0;
    Bytes image;   // bytes from base to rw_file_end (zero-filled where the file has none)
    static Layer parse(const Bytes &file, const std::string &what);
    std::vector<HookRec> hooks() const;
    uint32_t u32(uint32_t va) const { return be32(image, va - base); }
    void set32(uint32_t va, uint32_t v) { put32(image, va - base, v); }
};

// The games a package can be made for, by the name the launcher uses; 0 = none of them.
inline uint32_t game_number(const std::string &name) { return name == "u2" ? 2 : name == "u3" ? 3 : name == "tlou" ? 4 : 0; }

struct LayerConfig {   // rt::Config
    uint32_t game = 0;   // 2, 3 or 4 (Uncharted 2, Uncharted 3, The Last of Us)
    std::string title_id, build, layer_version;
};

struct MenuPage {
    bool found = false;
    uint32_t entry = 0, toc = 0, menu = 0, show_page = 0, alloc = 0, page_init = 0, page_record = 0, widget_make = 0,
             page_add = 0, mem_push = 0, mem_pop = 0, mem_context = 0, title_vt = 0;
};
// Uncharted 3's memory plan: a table of named budgets that its start-up code fills in ({type, group, size, alignment,
// name} per record). At start the game takes the memory in use as "code and data" and stops (a trap, so the console
// returns to the XMB) when that is above the "code and data" budget; Sony's game leaves two 64 KiB pages spare there.
// The layer's two segments are in use at start too, so their size has to come out of another budget. The game's own
// code already does this for a development console whose system software takes more: it lowers the hidden loading
// heap, the I/O memory that holds it and the user memory that holds that, and raises the budget that needs the room.
// The maker does the same for "code and data".
// Found by name in the player's executable: the instruction (lis) that sets each of the four sizes, from the code
// that stores the four names into the table. The game has more than one such table (a normal start uses one, a
// start with the developers' cutscene arguments another); `plans` holds every table whose four sizes each come from a
// lis of their own. The hidden loading heap's lis may also set budgets of the development console's debug memory
// ("ALLOCATION_DEBUG_..."), which a retail console does not have. The game checks at start, on every console, that
// each group of budgets adds up to the size planned for the group, and stops when one does not. So what those debug
// budgets give up goes to the free budget of the same group ("ALLOCATION_DEBUG_IO_FREE"), which must have a lis of
// its own. `present` is true when the executable has all four names.
struct MemoryBudget {
    uint32_t code = 0, user = 0, io = 0, hidden = 0;   // addresses of the four lis instructions
    uint32_t code_size = 0, user_size = 0, io_size = 0, hidden_size = 0;   // the budgets as the game ships them, bytes
    // the number of debug budgets that the hidden loading heap's lis also sets, and the lis and size of the debug
    // memory's free budget, which grows by what they give up (both 0 when the heap's lis sets nothing else)
    uint32_t debug_shared = 0, debug_free = 0, debug_free_size = 0;
};
// Uncharted 2 keeps the same plan as data: tables of {id, size, name} records, each table ended by a record whose id
// is 0. The top byte of an id is the record's category. At start the game checks every table: the records of each
// top-level category must add up to a total that its code holds (a lis), and the I/O memory's parts to the size of
// "ALLOCATION_IO_MEMORY". Then it takes the memory in use as "code and data" and stops when that is above the "code
// and data" budget, as Uncharted 3 does. The room for the layer comes out of the I/O memory's loading heap
// ("ALLOCATION_IO_LOADING_HEAP") and out of the I/O memory that holds it, as in Uncharted 3. The table also has a budget
// named free ("ALLOCATION_IO_FREE"), but the game uses most of that part while it starts: with 1 MiB less there, its
// I/O allocator runs out of memory before the main menu. "Code and data"
// and the I/O memory are in different top-level categories, so the two totals in the check move with them.
// Found by name in the player's executable: the three records of every table that has them and whose I/O parts add
// up, and the two lis of the code that checks that table (the calls that get the table, a category and its total).
struct BudgetTable {
    uint32_t code = 0, io = 0, io_heap = 0;                    // addresses of the three size words
    uint32_t code_size = 0, io_size = 0, io_heap_size = 0;     // the budgets as the game ships them, bytes
    uint32_t code_total = 0, io_total = 0;                     // addresses of the two lis: the totals of the two categories
    uint32_t code_total_size = 0, io_total_size = 0;
};
struct MemoryPlans {
    bool present = false;         // Uncharted 3's four names are in the executable
    bool table_names = false;     // Uncharted 2's three names are
    std::vector<MemoryBudget> plans;
    std::vector<BudgetTable> tables;
};
MemoryPlans find_memory_plans(const Elf &e);
// The game's own friend list. Both games make one object for it at start, with room for 100 friends (PSN's limit) and
// 50 players met, and cut a longer list from the console down to that room. RPCN has no such limit, and the layer
// keeps FRIEND_CAPACITY friends (ppu/np_basic.cpp, MAX_FRIENDS), so the maker raises the game's number to the same.
// The list's memory is taken once, at start, by the game's own allocator: 150 more entries are about 110 KiB in
// Uncharted 3 (752 bytes each) and 90 KiB in Uncharted 2 (612 bytes each).
// One more place in each game counts on 100: the routine that picks one friend at random among those that pass its
// test. It
// collects their numbers into room for 100 but stops only after the 101st, which a list of 100 cannot reach. The
// maker makes it stop after the 100th (its compare with 100 becomes a compare with 99), so it stays inside its room.
// Found in the player's executable:
//   - capacity: the one `li r4,100` that has `li r5,50` beside it and is followed by a call to a function that keeps
//     its second argument at object + 4, with a call of sceNpBasicGetFriendListEntryCount's import within 1 KiB of
//     that function (the function that reads the list);
//   - entry_size: what that function multiplies the list's size by (its first mulli);
//   - picker: the one `cmplwi rX,100` that is followed by a branch on "greater" and has a multiply by entry_size
//     within 32 instructions.
// All zero when a place is missing or there is more than one (the game then keeps its 100 and nothing is changed).
enum : uint32_t { FRIEND_CAPACITY = 250 };
struct FriendList {
    uint32_t capacity = 0, picker = 0, entry_size = 0;
};
FriendList find_friend_list(const Elf &e);

// The Last of Us asks its old server for changed texts and map settings unless a flag says no. The three branches that
// test the flag (two for the maps, one for the texts); throws when they are not found.
std::vector<uint32_t> find_download_branches(const Elf &e);
struct HookResult {
    uint32_t nid = 0, entry = 0, slot = 0;
    std::vector<uint32_t> stubs;   // patched stub addresses
    bool far = false;              // absolute sequence used
};
struct InjectResult {
    Bytes elf;
    std::vector<HookResult> hooks;
    size_t imports = 0, duplicate_nids = 0;
    uint64_t rx_offset = 0, rw_offset = 0, shoff = 0;
    std::vector<size_t> filled_phdrs;          // indexes of the two program headers we filled
    std::vector<size_t> moved_empty_phdrs;     // empty PT_LOADs whose offset moved to the new end of data
    std::vector<std::pair<uint32_t, uint32_t>> patched_words;   // (address, instruction) changed in the game
    uint32_t prompt_table = 0;                 // find_prompt_table's answer, written into rt::Config (0 = none)
    MenuPage page;                             // find_menu_page's answer, written into rt::Config
    uint32_t help_bar = 0;                     // find_help_bar's answer, written into rt::Config (0 = none)
    MemoryPlans plans;                         // find_memory_plans' answer
    uint32_t budget_moved = 0;                 // bytes moved, in each plan or table, to "code and data"
    FriendList friends;                        // find_friend_list's answer: the two instructions changed (zero = none)
};

// The front end's prompt bar ("Options" / "Credits" under the main menu): the method table of the class that answers,
// per prompt index, how many prompts there are (+0x1c), the text (+0x20), the pad button (+0x30) and the event (+0x68).
// Found from the event method (the function that builds the "open options" event id with lis / ori), through the
// descriptor that points at it and the table word that points at that. Verified: the table lies in a writable segment,
// the slots are descriptors into code that share one TOC, and the button method answers Square (li r3,8).
// The layer swaps those four slots at run time to add its own prompt. 0 when the game has no such table.
uint32_t find_prompt_table(const Elf &e);
// What the layer needs to add its own page to Uncharted 3's menu (ppu/page.cpp), all found in the player's executable:
//   - the menu's page builder, from the string id of the menu data's page table (lis / ori): the function that makes
//     one page object per page record. Its calls, in order, give the game's functions the layer calls to build one
//     more page the same way: enter / leave the memory context (and the context's number), the allocator, "page
//     object", "page takes its record", "widget from a widget record", "page takes a widget"; the plain title
//     object's method table comes from the constant it stores into a new title.
//   - "show page", the call that follows the Options page's string id; the menu object, the first argument most of
//     its callers load.
//   - the list sources' dispatcher (it loads the list's table entry and calls its descriptor): the first list id it
//     lets through while the console is not signed in names the table entry the layer answers through.
// Verified: the record sizes, object sizes and menu offsets the layer assumes appear in the builder, the page list
// has 141 slots, the title's text method reads the text id, descriptors share the game's TOC. `found` is false
// (and the layer shows the system dialogs instead) when anything is missing or differs.
// game 2 (Uncharted 2, ppu/page_u2.cpp): the same search with U2's sizes and offsets (90 page slots, 68-byte page
// records, 224-byte pages, 44-byte titles with 22 methods). U2 enters the memory context through a small function
// whose second call is the push, loads the title's method table once before its loop, and needs no list source
// table entry or context number (the layer brings its own list source and memory pool): entry and mem_context are 0.
MenuPage find_menu_page(const Elf &e, int game = 3);
// Uncharted 2's main menu prompt bar. U2's main menu pages (with and without a save) have one panel control under
// the menu: a one-entry help bar "|T| Credits" in the bottom bar (hidden while a game check is false; the
// remaster shows "|R1| Title Menu" there), and on the page with a save the current chapter's picture. The panel is a
// class with a method table in writable data; the bar asks it, per entry index, for the last index (slot 6), the
// text (slot 7: the "|T| %s" format with the Credits text), the menu action (slot 10) and the press callback (slot 20).
// Found from the text method (the function that builds the Credits text id 0x2a6891c3 with lis / ori: the nearest
// function entry above it that a descriptor points at), and the method table holding that descriptor in slot 7. The table is
// in a writable segment, slots 6, 7, 10 and 20 hold descriptors with the game's TOC, exactly one table matches. The
// layer swaps slots 6, 7, 10 and 20 to add its own "|R2| RPCN" entry (ppu/menu.cpp). 0 when anything is missing or
// differs (the layer then keeps R2 + SELECT).
uint32_t find_help_bar(const Elf &e);
// Throws std::runtime_error: fewer than two empty PT_LOADs, the layer overlaps the game's image, more imports than
// the table holds, a hooked import whose stub is not found, Uncharted 3 (cfg.game 3) without its memory plan, or a
// layer larger than the plan can take.
InjectResult inject(const Elf &game, Layer layer, const LayerConfig &cfg);

std::string hex32(uint32_t v);

}  // namespace ps3pkg
