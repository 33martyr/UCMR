// ps3pkg_tool - maintainer / test commands of the PS3 package maker:
//   ps3pkg_tool imports <elf>                         the game's imports: library, NID, slot, stub addresses
//   ps3pkg_tool layer <ps3net.bin|ps3net.elf>         the layer header and its hooks
//   ps3pkg_tool inject <elf> <layer> <out.elf> [u2|u3] [title id] [build] [layer version]
//   ps3pkg_tool verify <elf> <patched.elf> <layer>    round trip: only the filled program headers, the hooked stubs'
//                                                     instructions and the appended segments may differ
//   ps3pkg_tool eboot <elf> <EBOOT.BIN>               compare the decrypted ELF with an installed SELF / ELF
//   ps3pkg_tool sfo <PARAM.SFO>                       print a PARAM.SFO
//   ps3pkg_tool pkg <file.pkg>                        the items of a package this maker wrote, with size and SHA-1
//   ps3pkg_tool unself <EBOOT.BIN> <out.elf>          the ELF inside a fake SELF this maker wrote
//   ps3pkg_tool selftest                              SHA-1, the package writer and the SELF signing, on made-up data
#include <algorithm>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

#include "fakeself.h"
#include "pkgfile.h"
#include "selfsign.h"
#include "ps3elf.h"
#include "sfo.h"
#include "sha1.h"

using namespace ps3pkg;

namespace {
Bytes read_file(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p);
    return Bytes(std::istreambuf_iterator<char>(f), {});
}
void write_file(const std::string &p, const Bytes &b) {
    std::ofstream f(p, std::ios::binary);
    if (!f.write((const char *)b.data(), (std::streamsize)b.size())) throw std::runtime_error("cannot write " + p);
}

int cmd_imports(const std::string &path) {
    const Elf e = Elf::parse(read_file(path), path);
    const auto stubs = find_stubs(e);
    for (const Import &im : read_imports(e)) {
        std::printf("%s\t%08x\t%08x", im.lib.c_str(), im.nid, im.slot);
        const auto it = stubs.find(im.slot);
        if (it != stubs.end())
            for (uint32_t s : it->second) std::printf("\t%08x", s);
        std::printf("\n");
    }
    return 0;
}

int cmd_layer(const std::string &path) {
    const Layer l = Layer::parse(read_file(path), path);
    std::printf("base %08x rx_end %08x rw %08x..%08x (file) ..%08x (mem)\n", l.base, l.rx_end, l.rw_start, l.rw_file_end, l.rw_end);
    std::printf("imports table %08x cap %u, config %08x size %u, toc %08x\n", l.imports, l.imports_cap, l.config, l.config_size, l.toc);
    for (const HookRec &h : l.hooks()) std::printf("hook %08x -> entry %08x (record %08x)\n", h.nid, h.entry, h.addr);
    return 0;
}

int cmd_inject(int argc, char **argv) {
    const Elf e = Elf::parse(read_file(argv[2]), argv[2]);
    const Layer l = Layer::parse(read_file(argv[3]), argv[3]);
    LayerConfig cfg;
    cfg.game = argc > 5 ? game_number(argv[5]) : 3;
    cfg.title_id = argc > 6 ? argv[6] : "BCES01670";
    cfg.build = argc > 7 ? argv[7] : "000000000000";
    cfg.layer_version = argc > 8 ? argv[8] : "";
    const InjectResult r = inject(e, l, cfg);
    write_file(argv[4], r.elf);
    std::printf("imports %zu (%zu duplicate NIDs), RX at file 0x%llx, RW at file 0x%llx, program headers %zu and %zu\n", r.imports,
                r.duplicate_nids, (unsigned long long)r.rx_offset, (unsigned long long)r.rw_offset, r.filled_phdrs[0], r.filled_phdrs[1]);
    std::printf("prompt table %08x, main menu panel %08x\n", r.prompt_table, r.help_bar);
    for (const MemoryBudget &b : r.plans.plans)
        std::printf("memory plan: lis at %08x %08x %08x %08x; code and data %u KiB, user %u KiB, I/O %u KiB, hidden loading heap %u KiB; %u KiB moved\n",
                    b.code, b.user, b.io, b.hidden, b.code_size >> 10, b.user_size >> 10, b.io_size >> 10, b.hidden_size >> 10,
                    r.budget_moved >> 10);
    for (const MemoryBudget &b : r.plans.plans)
        if (b.debug_shared)
            std::printf("memory plan: the heap's lis also sets %u debug budgets; the debug free budget (lis at %08x, %u KiB) takes their part\n",
                        b.debug_shared, b.debug_free, b.debug_free_size >> 10);
    for (const BudgetTable &t : r.plans.tables)
        std::printf("memory plan: table sizes at %08x %08x %08x, totals' lis at %08x %08x; code and data %u KiB, I/O %u KiB, I/O loading heap %u KiB, "
                    "totals %u and %u KiB; %u KiB moved\n",
                    t.code, t.io, t.io_heap, t.code_total, t.io_total, t.code_size >> 10, t.io_size >> 10, t.io_heap_size >> 10,
                    t.code_total_size >> 10, t.io_total_size >> 10, r.budget_moved >> 10);
    if (r.plans.plans.empty() && r.plans.tables.empty())
        std::printf("memory plan: %s\n", r.plans.present || r.plans.table_names ? "names found, budgets not" : "none");
    std::printf("friend list: %s (li at %08x, picker at %08x, %u bytes a friend)\n", r.friends.capacity ? "100 -> 250" : "not found, stays at 100",
                r.friends.capacity, r.friends.picker, r.friends.entry_size);
    if (r.page.found)
        std::printf("menu page: entry %08x toc %08x menu %08x show %08x alloc %08x page %08x %08x widget %08x add %08x context %08x %08x (%u) title %08x\n",
                    r.page.entry, r.page.toc, r.page.menu, r.page.show_page, r.page.alloc, r.page.page_init, r.page.page_record,
                    r.page.widget_make, r.page.page_add, r.page.mem_push, r.page.mem_pop, r.page.mem_context, r.page.title_vt);
    else
        std::printf("menu page: not found\n");
    for (const HookResult &h : r.hooks) {
        std::printf("hook %08x: slot %08x, %zu stub(s)%s", h.nid, h.slot, h.stubs.size(), h.far ? " (absolute)" : "");
        for (uint32_t s : h.stubs) std::printf(" %08x", s);
        std::printf(" -> %08x\n", h.entry);
    }
    return 0;
}

int cmd_verify(const std::string &orig_path, const std::string &patched_path, const std::string &layer_path) {
    const Elf a = Elf::parse(read_file(orig_path), orig_path);
    const Elf b = Elf::parse(read_file(patched_path), patched_path);
    const Layer l = Layer::parse(read_file(layer_path), layer_path);
    // what may differ: the two filled program headers, the offset of the other empty PT_LOADs, e_shoff, the hooked
    // stubs' words (as the injector would patch them), the memory plan's four sizes
    std::set<uint64_t> allowed;
    std::vector<size_t> filled;
    for (size_t i = 0; i < a.ph.size(); ++i)
        if (a.ph[i].empty_load() && !b.ph[i].empty_load()) filled.push_back(i);
    for (size_t i : filled)
        for (uint64_t k = 0; k < 56; ++k) allowed.insert(a.phoff + i * 56 + k);
    for (size_t i = 0; i < a.ph.size(); ++i)
        if (a.ph[i].empty_load() && b.ph[i].empty_load())
            for (uint64_t k = 8; k < 16; ++k) allowed.insert(a.phoff + i * 56 + k);
    for (uint64_t k = 0x28; k < 0x30; ++k) allowed.insert(k);
    const std::string la = layout_problems(a), lb = layout_problems(b);
    std::printf("layout rules: original %s, patched %s\n", la.empty() ? "all kept" : ("BROKEN\n" + la).c_str(),
                lb.empty() ? "all kept" : ("BROKEN\n" + lb).c_str());
    const bool sh_same = a.shnum == b.shnum && a.shentsize == b.shentsize && b.shoff >= a.data.size() &&
                         std::equal(a.data.begin() + (ptrdiff_t)a.shoff, a.data.begin() + (ptrdiff_t)(a.shoff + (uint64_t)a.shnum * a.shentsize),
                                    b.data.begin() + (ptrdiff_t)b.shoff);
    std::printf("section header table: %s (0x%llx -> 0x%llx)\n", sh_same ? "copied unchanged" : "DIFFERS", (unsigned long long)a.shoff,
                (unsigned long long)b.shoff);
    for (size_t i = 0; i < b.ph.size(); ++i)
        std::printf("  phdr %zu: type %08x flags %08x off 0x%llx va 0x%llx filesz 0x%llx memsz 0x%llx\n", i, b.ph[i].type, b.ph[i].flags,
                    (unsigned long long)b.ph[i].offset, (unsigned long long)b.ph[i].vaddr, (unsigned long long)b.ph[i].filesz,
                    (unsigned long long)b.ph[i].memsz);
    if (!la.empty() || !lb.empty() || !sh_same) return 1;
    const auto stubs = find_stubs(a);
    const auto imports = read_imports(a);
    size_t stub_count = 0;
    for (const HookRec &h : l.hooks())
        for (const Import &im : imports) {
            if (im.nid != h.nid) continue;
            const auto it = stubs.find(im.slot);
            if (it == stubs.end()) continue;
            for (uint32_t s : it->second) {
                ++stub_count;
                const int64_t o = a.off(s, 16);
                const bool far = (be32(b.data, (uint64_t)o) >> 26) != 18;
                for (uint64_t k = 0; k < (far ? 16u : 4u); ++k) allowed.insert((uint64_t)o + k);
                if (!far) {   // the branch must land on this hook's entry
                    const uint32_t w = be32(b.data, (uint64_t)o);
                    int32_t d = (int32_t)(w & 0x03fffffc);
                    if (d & 0x02000000) d -= 0x04000000;
                    if (s + d != h.entry) {
                        std::printf("FAIL: stub %08x branches to %08x, hook %08x entry is %08x\n", s, s + d, h.nid, h.entry);
                        return 1;
                    }
                    std::printf("stub %08x (import %08x): %08x -> b %08x (entry)\n", s, h.nid, be32(a.data, (uint64_t)o), s + d);
                }
            }
        }
    // the memory plan (ps3elf.h, MemoryBudget): the four lis immediates, moved by the same whole number of MiB, up for
    // "code and data" and down for the three others; the debug free budget up by what the debug budgets on the heap's
    // lis gave up
    const MemoryPlans plans = find_memory_plans(a);
    // Uncharted 2's tables (ps3elf.h, BudgetTable): the three size words and the two lis immediates of the totals, moved
    // by the same whole number of MiB, up for "code and data" and its category, down for the I/O memory, its free
    // budget and its category
    for (const BudgetTable &t : plans.tables) {
        const uint32_t at[5] = {t.code, t.io, t.io_heap, t.code_total, t.io_total};
        int64_t moved[5] = {};
        for (int k = 0; k < 5; ++k) {
            const int64_t o = a.off(at[k], 4);
            for (uint64_t j = k < 3 ? 0 : 2; j < 4; ++j) allowed.insert((uint64_t)o + j);
            moved[k] = k < 3 ? (int64_t)b.u32(at[k]) - (int64_t)a.u32(at[k])
                             : ((int64_t)(b.u32(at[k]) & 0xffff) - (int64_t)(a.u32(at[k]) & 0xffff)) * 0x10000;
        }
        const uint64_t ours = (l.rx_end - l.base + 0xffffull) / 0x10000 * 0x10000 + (l.rw_end - l.rw_start + 0xffffull) / 0x10000 * 0x10000;
        if (moved[0] < (int64_t)ours || moved[0] % 0x100000 || moved[1] != -moved[0] || moved[2] != -moved[0] || moved[3] != moved[0] ||
            moved[4] != -moved[0]) {
            std::printf("FAIL: memory plan: code and data %+lld, I/O %+lld, I/O loading heap %+lld, the two totals %+lld and %+lld bytes; "
                        "the layer takes %llu\n",
                        (long long)moved[0], (long long)moved[1], (long long)moved[2], (long long)moved[3], (long long)moved[4],
                        (unsigned long long)ours);
            return 1;
        }
        std::printf("memory plan: %lld KiB moved from the I/O loading heap to code and data (the layer takes %llu KiB)\n",
                    (long long)(moved[0] >> 10), (unsigned long long)(ours >> 10));
    }
    for (const MemoryBudget &m : plans.plans) {
        const uint32_t at[5] = {m.code, m.user, m.io, m.hidden, m.debug_free};
        int64_t moved[5] = {};
        for (int k = 0; k < (m.debug_shared ? 5 : 4); ++k) {
            const int64_t o = a.off(at[k], 4);
            for (uint64_t j = 2; j < 4; ++j) allowed.insert((uint64_t)o + j);
            moved[k] = ((int64_t)(b.u32(at[k]) & 0xffff) - (int64_t)(a.u32(at[k]) & 0xffff)) * 0x10000;
        }
        const uint64_t ours = (l.rx_end - l.base + 0xffffull) / 0x10000 * 0x10000 + (l.rw_end - l.rw_start + 0xffffull) / 0x10000 * 0x10000;
        if (moved[0] < (int64_t)ours || moved[0] % 0x100000 || moved[1] != -moved[0] || moved[2] != -moved[0] || moved[3] != -moved[0] ||
            moved[4] != moved[0] * (int64_t)m.debug_shared) {
            std::printf("FAIL: memory plan: code and data %+lld, user %+lld, I/O %+lld, hidden loading heap %+lld, debug free %+lld bytes "
                        "(%u debug budgets on the heap's lis); the layer takes %llu\n",
                        (long long)moved[0], (long long)moved[1], (long long)moved[2], (long long)moved[3], (long long)moved[4],
                        m.debug_shared, (unsigned long long)ours);
            return 1;
        }
        std::printf("memory plan: %lld KiB moved from the hidden loading heap to code and data (the layer takes %llu KiB)\n",
                    (long long)(moved[0] >> 10), (unsigned long long)(ours >> 10));
    }
    // The Last of Us (ps3elf.h, find_download_branches): beq cr7,target -> b target
    std::vector<uint32_t> downloads;
    try {
        downloads = find_download_branches(a);
    } catch (const std::exception &) {   // another game
    }
    for (uint32_t at : downloads) {
        for (uint64_t j = 0; j < 4; ++j) allowed.insert((uint64_t)a.off(at, 4) + j);
        const uint32_t was = a.u32(at), is = b.u32(at);
        if ((is >> 26) == 18 && (is & 3) == 0 && (int16_t)(was & 0xfffc) == (int32_t)(is << 6) >> 6) continue;
        std::printf("FAIL: downloads: the instruction at %08x is %08x\n", at, is);
        return 1;
    }
    if (!downloads.empty()) std::printf("downloads from the game's old server: off (%zu places)\n", downloads.size());
    // the friend list (ps3elf.h, find_friend_list): the immediates of the li (100 -> 250) and of the picker's compare
    // (100 -> 99), both changed or neither
    const FriendList fl = find_friend_list(a);
    if (fl.capacity) {
        for (uint32_t at : {fl.capacity, fl.picker})
            for (uint64_t j = 2; j < 4; ++j) allowed.insert((uint64_t)a.off(at, 4) + j);
        const uint32_t size = b.u32(fl.capacity) & 0xffff, stop = b.u32(fl.picker) & 0xffff;
        const bool raised = size == FRIEND_CAPACITY && stop == 99, kept = size == 100 && stop == 100;
        if ((b.u32(fl.capacity) >> 16) != (a.u32(fl.capacity) >> 16) || (b.u32(fl.picker) >> 16) != (a.u32(fl.picker) >> 16) ||
            (!raised && !kept)) {
            std::printf("FAIL: friend list: the instructions at %08x and %08x are %08x and %08x\n", fl.capacity, fl.picker,
                        b.u32(fl.capacity), b.u32(fl.picker));
            return 1;
        }
        std::printf("friend list: the game's list holds %u friends (li at %08x), its picker stops after %u (compare at %08x)\n", size,
                    fl.capacity, stop + 1, fl.picker);
    } else {
        std::printf("friend list: the places that set the game's list size were not found (100 friends)\n");
    }
    if (b.data.size() < a.data.size()) {
        std::printf("FAIL: the patched file is shorter\n");
        return 1;
    }
    size_t diffs = 0, unexpected = 0;
    for (uint64_t i = 0; i < a.data.size(); ++i) {
        if (a.data[i] == b.data[i]) continue;
        ++diffs;
        if (!allowed.count(i)) {
            if (++unexpected <= 10) std::printf("FAIL: byte 0x%llx differs (%02x -> %02x)\n", (unsigned long long)i, a.data[i], b.data[i]);
        }
    }
    // the appended segments must be the layer's bytes at the filled program headers' offsets, except what the maker
    // fills: the import table, rt::Config and the slot / flags words of the hook records
    auto filled_by_maker = [&](uint64_t va) {
        if (va >= l.imports && va < l.imports + 8ull + 8ull * l.imports_cap) return true;
        if (va >= l.config && va < (uint64_t)l.config + l.config_size) return true;
        if (va >= l.hooks_start && va < l.hooks_end) {
            const uint64_t k = (va - l.hooks_start) % l.rec_size;
            return k >= 8 && k < 16;
        }
        return false;
    };
    size_t seg_bad = 0, seg_bytes = 0;
    for (size_t i : filled) {
        const Phdr &p = b.ph[i];
        if (p.offset < a.data.size() || p.offset + p.filesz > b.data.size()) ++seg_bad;
        for (uint64_t k = 0; k < p.filesz && !seg_bad; ++k) {
            const uint64_t va = p.vaddr + k;
            if (filled_by_maker(va)) continue;
            ++seg_bytes;
            if (b.data[p.offset + k] != l.image[va - l.base]) ++seg_bad;
        }
    }
    std::printf("original %zu bytes, patched %zu bytes; %zu byte(s) differ inside the original, %zu outside the allowed places; "
                "%zu program headers filled; %zu hooked stub(s); appended segments %s (%zu bytes compared)\n",
                a.data.size(), b.data.size(), diffs, unexpected, filled.size(), stub_count, seg_bad ? "DIFFER" : "match the layer",
                seg_bytes);
    return unexpected || seg_bad || filled.size() != 2 ? 1 : 0;
}

int cmd_eboot(const std::string &elf, const std::string &eboot) {
    const Elf e = Elf::parse(read_file(elf), elf);
    bool checked = false;
    const std::string diff = compare_with_eboot(e, read_file(eboot), checked);
    std::printf("%s\n", !checked ? "not a SELF / ELF: nothing compared" : diff.empty() ? "match" : ("DIFFERENT: " + diff).c_str());
    return checked && !diff.empty() ? 1 : 0;
}

int cmd_sfo(const std::string &path) {
    const ps4pkg::Sfo s = ps4pkg::Sfo::load(read_file(path));
    for (const auto &e : s.entries) std::printf("%s = %s\n", e.key.c_str(), ps4pkg::Sfo::value_text(e).c_str());
    return 0;
}

std::string hex(const uint8_t *p, size_t n) {
    std::string s;
    char b[4];
    for (size_t i = 0; i < n; ++i) std::snprintf(b, sizeof b, "%02x", p[i]), s += b;
    return s;
}
Bytes unhex(const std::string &s) {
    Bytes b;
    for (size_t i = 0; i + 1 < s.size(); i += 2) b.push_back((uint8_t)std::stoul(s.substr(i, 2), nullptr, 16));
    return b;
}


// the ELF a fake SELF (a package EBOOT.BIN of this maker) carries
int cmd_unself(const std::string &in, const std::string &out) {
    const Bytes elf = elf_of_fake_self(read_file(in));
    write_file(out, elf);
    std::printf("%zu bytes\n", elf.size());
    return 0;
}
// a .pkg this maker wrote: its content id and items, each file with its size and SHA-1
int cmd_pkg(const std::string &path) {
    const PkgFile p = read_pkg(read_file(path));
    std::printf("content id %s, version %02x.%02x, %s, %zu items\n", p.content_id.c_str(), p.version[0], p.version[1],
                p.patch ? "patch" : "not a patch", p.items.size());
    for (const PkgItem &it : p.items) {
        if (it.folder) std::printf("folder %s\n", it.name.c_str());
        else std::printf("file   %s  %zu  %s\n", it.name.c_str(), it.data.size(), hex(sha1(it.data.data(), it.data.size()).data(), 20).c_str());
    }
    return 0;
}

// SHA-1 against the standard's own examples, and a package of made-up files written and read back
int cmd_selftest() {
    int failed = 0;
    const auto check = [&failed](bool ok, const char *what) {
        if (!ok) ++failed, std::printf("FAIL %s\n", what);
    };
    const std::string abc = "abc", two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    check(hex(sha1((const uint8_t *)abc.data(), abc.size()).data(), 20) == "a9993e364706816aba3e25717850c26c9cd0d89d", "SHA-1 of \"abc\"");
    check(hex(sha1((const uint8_t *)two.data(), two.size()).data(), 20) == "84983e441c3bd26ebaae4aa1f95129e5e54670f1", "SHA-1 of two blocks");
    check(hex(sha1(nullptr, 0).data(), 20) == "da39a3ee5e6b4b0d3255bfef95601890afd80709", "SHA-1 of nothing");
    const Bytes million(1000000, 'a');
    check(hex(sha1(million.data(), million.size()).data(), 20) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f", "SHA-1 of a million \"a\"");

    PkgFile p;
    p.content_id = "EP9000-TEST00000_00-V100202601010000";
    p.version[0] = 0x01, p.version[1] = 0x19;
    Bytes big(100003);
    for (size_t i = 0; i < big.size(); ++i) big[i] = (uint8_t)(i * 7 + i / 251);
    p.items.push_back({"PARAM.SFO", Bytes{1, 2, 3}, false});
    p.items.push_back({"USRDIR", {}, true});
    p.items.push_back({"USRDIR/EBOOT.BIN", big, false});
    p.items.push_back({"USRDIR/empty.txt", {}, false});
    const Bytes file = write_pkg(p);
    check(file.size() % 16 == 0 && be32(file, 0) == 0x7F504B47 && be16(file, 4) == 0 && be16(file, 6) == 1, "package header");
    check(be64(file, 24) == file.size() && be64(file, 32) == 0x140 && be64(file, 32) + be64(file, 40) + 0x60 == file.size(), "package sizes");
    check(std::string((const char *)file.data() + 55, 9) == "TEST00000", "title id at offset 55");
    const PkgFile q = read_pkg(file);
    bool same = q.content_id == p.content_id && q.patch && q.version[0] == 0x01 && q.version[1] == 0x19 && q.items.size() == p.items.size();
    for (size_t i = 0; same && i < p.items.size(); ++i)
        same = q.items[i].name == p.items[i].name && q.items[i].folder == p.items[i].folder && q.items[i].data == p.items[i].data;
    check(same, "package read back");
    check(write_pkg(p) == file, "same input, same package");
    bool refused = false;
    try {
        PkgFile bad = p;
        bad.items.push_back({"../outside", {}, false});
        write_pkg(bad);
    } catch (const std::exception &) { refused = true; }
    check(refused, "a name that leaves the folder is refused");

    // a fake SELF from a made-up ELF and a made-up SELF header: the ELF comes back, the copied records are in place
    Bytes elf(0x40 + 2 * 56 + 300);
    elf[0] = 0x7F, elf[1] = 'E', elf[2] = 'L', elf[3] = 'F';
    put64(elf, 0x20, 0x40), elf[0x37] = 56, elf[0x39] = 2;
    put32(elf, 0x40, 1), put64(elf, 0x48, 0x100), put64(elf, 0x60, 44);
    for (size_t i = 0x100; i < elf.size(); ++i) elf[i] = (uint8_t)i;
    Bytes stock(0x200);
    put32(stock, 0, 0x53434500), put32(stock, 4, 2), stock[11] = 1;
    put64(stock, 0x28, 0x70), put64(stock, 0x50, 0x100), put64(stock, 0x58, 0x130), put64(stock, 0x60, 0x40);
    for (size_t i = 0x70; i < 0x90; ++i) stock[i] = 0xA0;
    for (size_t i = 0x100; i < 0x130; ++i) stock[i] = 0xB0;
    for (size_t i = 0x130; i < 0x170; ++i) stock[i] = 0xC0;
    const Bytes fs = make_fake_self(elf, stock);
    check(is_fake_self(fs) && !is_fake_self(stock) && is_self(stock) && elf_of_fake_self(fs) == elf, "fake SELF carries the ELF");
    const uint64_t hs = be64(fs, 16), seg = be64(fs, 0x48), ver = be64(fs, 0x50), ctl = be64(fs, 0x58);
    check(hs % 0x80 == 0 && be64(fs, 24) == elf.size() && be64(fs, seg) == hs + 0x100 && be64(fs, seg + 8) == 44 && be32(fs, seg + 28) == 2 &&
              be32(fs, seg + 32 + 28) == 0,
          "fake SELF segment table");
    check(fs[0x70] == 0xA0 && fs[0x8F] == 0xA0 && fs[ver] == 0xB0 && ctl - ver == 0x30 && fs[ctl] == 0xC0 && be64(fs, 0x60) == 0x40 && fs[ctl + 0x3F] == 0xC0,
          "fake SELF copied records");
    check(make_fake_self(elf, fs) == fs, "a fake SELF of ours serves as the source again");

    // the signing's cryptography against published test vectors (FIPS-197, RFC 4493, RFC 2202)
    const Bytes k128 = unhex("000102030405060708090a0b0c0d0e0f"), k256 = unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    const Bytes plain = unhex("00112233445566778899aabbccddeeff");
    uint8_t block[16], back[16];
    Aes(k128.data(), 128).encrypt(plain.data(), block);
    Aes(k128.data(), 128).decrypt(block, back);
    check(hex(block, 16) == "69c4e0d86a7b0430d8cdb78070b4c55a" && hex(back, 16) == hex(plain.data(), 16), "AES-128");
    Aes(k256.data(), 256).encrypt(plain.data(), block);
    Aes(k256.data(), 256).decrypt(block, back);
    check(hex(block, 16) == "8ea2b7ca516745bfeafc49904b496089" && hex(back, 16) == hex(plain.data(), 16), "AES-256");
    const Bytes ck = unhex("2b7e151628aed2a6abf7158809cf4f3c"), cm = unhex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411");
    check(hex(aes_cmac(ck.data(), cm.data(), 0).data(), 16) == "bb1d6929e95937287fa37d129b756746" &&
              hex(aes_cmac(ck.data(), cm.data(), 16).data(), 16) == "070a16b46b4d4144f79bdd9dd04a287c" &&
              hex(aes_cmac(ck.data(), cm.data(), 40).data(), 16) == "dfa66747de9ae63030ca32611497c827",
          "AES-CMAC");
    const std::string jefe = "Jefe", want = "what do ya want for nothing?";
    check(hex(hmac_sha1((const uint8_t *)jefe.data(), jefe.size(), (const uint8_t *)want.data(), want.size()).data(), 20) ==
              "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79",
          "HMAC-SHA1");

    // a signed SELF of the made-up ELF with made-up keys on the public curve secp160r1 (SEC 2): it checks out, and a
    // changed byte does not
    Curve curve;
    const auto put = [](auto &a, const char *h) { const Bytes b = unhex(h); std::copy(b.begin(), b.end(), a.begin()); };
    put(curve.p, "ffffffffffffffffffffffffffffffff7fffffff"), put(curve.a, "ffffffffffffffffffffffffffffffff7ffffffc");
    put(curve.b, "1c97befc54bd7a8b65acf89f81d4d4adc565fa45"), put(curve.n, "0100000000000000000001f4c8f927aed3ca752257");
    put(curve.gx, "4a96b5688ef573284664698968c38bb913cbfc82"), put(curve.gy, "23a628553168947d59dcc912042351377ac5fb32");
    uint8_t g[40];
    std::copy(curve.gx.begin(), curve.gx.end(), g), std::copy(curve.gy.begin(), curve.gy.end(), g + 20);
    check(ec_on_curve(curve, g), "secp160r1's base point lies on it");
    SignKeys keys;
    for (int i = 0; i < 32; ++i) keys.erk[i] = (uint8_t)(i * 3 + 1);
    for (int i = 0; i < 16; ++i)
        keys.riv[i] = (uint8_t)(i + 9), keys.klic_free[i] = (uint8_t)(i * 5), keys.klic_key[i] = (uint8_t)(200 - i), keys.np_tid[i] = (uint8_t)(i * 11), keys.np_ci[i] = (uint8_t)(i * 13);
    for (int i = 0; i < 21; ++i) keys.priv[i] = (uint8_t)(i ? i * 7 : 0);
    const auto pub = ec_public(curve, keys.priv);
    std::copy(pub.begin(), pub.end(), keys.pub);
    keys.curve = keys.vsh = curve;
    SelfIdentity id;
    id.auth_id = 0x1010000001000003, id.vendor_id = 0x01000002, id.app_version = 0x0001000000000000, id.np_app_type = 0x21;
    Bytes elf64 = elf;
    elf64[4] = 2;
    const Bytes signed_self = sign_self(elf64, id, "EP9000-TEST00000_00-V100202601010000", keys, Bytes(32, 7));
    check(check_signed_self(signed_self, elf64, keys).empty(), "signed SELF checks out");
    Bytes changed = signed_self;
    changed[be64(signed_self, 16) + 5] ^= 1;   // a byte of the first section
    check(!check_signed_self(changed, elf64, keys).empty(), "a changed section is noticed");
    std::printf("selftest: %s\n", failed ? "FAILED" : "passed");
    return failed ? 1 : 0;
}
}  // namespace

int main(int argc, char **argv) {
    try {
        const std::string c = argc > 1 ? argv[1] : "";
        if (c == "imports" && argc == 3) return cmd_imports(argv[2]);
        if (c == "layer" && argc == 3) return cmd_layer(argv[2]);
        if (c == "inject" && argc >= 5) return cmd_inject(argc, argv);
        if (c == "verify" && argc == 5) return cmd_verify(argv[2], argv[3], argv[4]);
        if (c == "eboot" && argc == 4) return cmd_eboot(argv[2], argv[3]);
        if (c == "sfo" && argc == 3) return cmd_sfo(argv[2]);
        if (c == "pkg" && argc == 3) return cmd_pkg(argv[2]);
        if (c == "unself" && argc == 4) return cmd_unself(argv[2], argv[3]);
        if (c == "selftest" && argc == 2) return cmd_selftest();
        std::fprintf(stderr,
                     "usage: ps3pkg_tool imports <elf> | layer <ps3net.bin> | inject <elf> <layer> <out.elf> [u2|u3|tlou] [title] [build] [version]\n"
                     "                   | verify <elf> <patched.elf> <layer> | eboot <elf> <EBOOT.BIN> | sfo <PARAM.SFO>\n"
                     "                   | pkg <file.pkg> | unself <EBOOT.BIN> <out.elf> | selftest\n");
        return 2;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
