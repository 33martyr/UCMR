// dctools/slicepak.cpp: a stand-alone PS3 package cut out of one that holds several art groups or sub-packages (the
// Lab maps' sources: lab-multi-34-pak-ingame12 holds map 34's level data and its spawners; anim-london-pub and others
// hold several Lab art groups). The pages the chosen part's login table reaches are kept in their order, renumbered;
// the header, page table, fixups and the kept login tables' page numbers are written for the new numbering. Was
// actor33/lib/slicepak.py (2026-11-01).
#include "slicepak.hpp"
#include "psarc.hpp"
#include "serverdata.hpp"
#include "u3fix.hpp"

#include <algorithm>
#include <mutex>
#include <regex>
#include <set>

namespace u3::slicepak {
namespace {

void put32(Bytes &b, size_t o, uint32_t v) {
    for (int i = 0; i < 4; i++) b.at(o + i) = uint8_t(v >> (24 - 8 * i));
}
void put16(Bytes &b, size_t o, uint16_t v) {
    b.at(o) = uint8_t(v >> 8);
    b.at(o + 1) = uint8_t(v);
}

// the pages reachable from `start` through the fixups, not entering `stop`
std::vector<uint32_t> reach(const Pak &q, uint32_t start, const std::set<uint32_t> &stop) {
    std::map<uint32_t, std::set<uint32_t>> out;
    for (const auto &f : q.fixups) out[f.src].insert(f.dst);
    std::set<uint32_t> keep{start};
    std::vector<uint32_t> todo{start};
    while (!todo.empty()) {
        const uint32_t p = todo.back();
        todo.pop_back();
        for (uint32_t t : out[p])
            if (!keep.count(t) && !stop.count(t)) {
                keep.insert(t);
                todo.push_back(t);
            }
    }
    return std::vector<uint32_t>(keep.begin(), keep.end());   // sorted: the pages keep their order
}

// the package of the kept pages: login table on `login_page` at `login_off`, VRAM descriptors on `vram_page` at
// `vram_off` (0, 0: none), then `vram` (the texel data, may be empty)
Bytes write(const Pak &q, const std::vector<uint32_t> &keep, uint32_t login_page, uint32_t login_off, bool has_vram_table,
            uint32_t vram_page, uint32_t vram_off, const Bytes &vram, bool strict) {
    std::map<uint32_t, uint32_t> remap;
    for (size_t k = 0; k < keep.size(); k++) remap[keep[k]] = uint32_t(k);
    std::vector<Pak::Fixup> fx;
    for (const auto &f : q.fixups) {
        const bool a = remap.count(f.src), b = remap.count(f.dst);
        if (a && b) fx.push_back({uint16_t(remap[f.src]), uint16_t(remap[f.dst]), f.off});
        else if (a && strict) throw Stop(fmt("AssertionError: dangling fixup from page %u to page %u", unsigned(f.src), unsigned(f.dst)));
    }
    std::vector<Bytes> pages;
    for (uint32_t p : keep) pages.emplace_back(q.d.begin() + q.pages[p].file, q.d.begin() + q.pages[p].file + q.pages[p].size);
    // the kept login tables: their (page, offset) entries name the new page numbers
    for (const PakItem &i : q.items_of("PAK_LOGIN_TABLE")) {
        auto r = remap.find(i.page);
        if (r == remap.end()) continue;
        Bytes &pg = pages[r->second];
        const size_t b = i.data_off();
        const uint32_t n = uint32_t(pg.at(b)) << 24 | uint32_t(pg.at(b + 1)) << 16 | uint32_t(pg.at(b + 2)) << 8 | pg.at(b + 3);
        for (uint32_t k = 0; k < n; k++) {
            const size_t e = b + 8 + 8ull * k;
            const uint32_t a = uint32_t(pg.at(e)) << 24 | uint32_t(pg.at(e + 1)) << 16 | uint32_t(pg.at(e + 2)) << 8 | pg.at(e + 3);
            if (auto m = remap.find(a); m != remap.end()) put32(pg, e, m->second);
        }
    }
    const size_t fxo = 0x2c + keep.size() * 12, fxd = fxo + 8 * 12;
    const size_t total = (fxd + fx.size() * 8 + 0xfff) & ~size_t(0xfff);
    Bytes h(total, 0);
    put32(h, 0, q.u32(0));   // magic
    const uint32_t hv[10] = {uint32_t(total), remap.at(login_page), login_off, uint32_t(keep.size()), 0x2c, 8, uint32_t(fxo),
                             uint32_t(vram.size()), has_vram_table ? remap.at(vram_page) : 0u, has_vram_table ? vram_off : 0u};
    for (int k = 0; k < 10; k++) put32(h, 4 + 4 * k, hv[k]);
    size_t pos = total;
    for (size_t k = 0; k < pages.size(); k++) {
        put32(h, 0x2c + k * 12, uint32_t(pos));
        put32(h, 0x2c + k * 12 + 4, uint32_t(pages[k].size()));
        put32(h, 0x2c + k * 12 + 8, 0);
        pos += pages[k].size();
    }
    put32(h, fxo, 0);   // one fixup directory: page 0, the entries, their count
    put32(h, fxo + 4, uint32_t(fxd));
    put32(h, fxo + 8, uint32_t(fx.size()));
    for (size_t k = 0; k < fx.size(); k++) {
        put16(h, fxd + k * 8, fx[k].src);
        put16(h, fxd + k * 8 + 2, fx[k].dst);
        put32(h, fxd + k * 8 + 4, fx[k].off);
    }
    Bytes out = std::move(h);
    for (const Bytes &p : pages) out.insert(out.end(), p.begin(), p.end());
    out.insert(out.end(), vram.begin(), vram.end());
    return out;
}

}  // namespace

std::vector<std::string> arts(const Pak &q) {
    std::vector<std::string> out;
    for (const PakItem &i : q.items_of("ARTGROUP_DATA")) out.push_back(i.name);
    return out;
}

Bytes slice_art(const Pak &q, const std::string &art) {
    if (!q.ps3) throw Stop("AssertionError: not a PS3 pak");
    std::vector<PakItem> ag;
    for (const PakItem &i : q.items_of("ARTGROUP_DATA"))
        if (i.name == art) ag.push_back(i);
    if (ag.size() != 1) throw Stop("AssertionError: art group " + art);
    // the art's own tail page: the first login table after the art's page that points back at it (not q's own login)
    std::map<uint32_t, std::set<uint32_t>> out;
    for (const auto &f : q.fixups) out[f.src].insert(f.dst);
    const std::vector<PakItem> logins = q.items_of("PAK_LOGIN_TABLE"), vts = q.items_of("VRAM_DESC_TABLE");
    std::optional<uint32_t> tail;
    for (const PakItem &i : logins)
        if (i.page > ag[0].page && out[i.page].count(ag[0].page) && i.page != q.h[2]) {
            tail = i.page;
            break;
        }
    if (!tail) {
        if (q.items_of("ARTGROUP_DATA").size() != 1) throw Stop("AssertionError: no tail page for " + art);
        tail = q.h[2];
    }
    const PakItem *lg = nullptr, *vt = nullptr;
    for (const PakItem &i : logins) if (i.page == *tail && !lg) lg = &i;
    for (const PakItem &i : vts) if (i.page == *tail && !vt) vt = &i;
    if (!lg || !vt) throw Stop("AssertionError: tail page tables of " + art);
    const Bytes vram(q.d.begin() + q.vram_base, q.d.end());
    return write(q, reach(q, *tail, {}), *tail, lg->off, true, *tail, vt->off, vram, false);
}

Bytes slice_art_items(const Pak &q, const std::string &art) {
    if (!q.ps3) throw Stop("AssertionError: not a PS3 pak");
    std::vector<PakItem> ag;
    for (const PakItem &i : q.items_of("ARTGROUP_DATA"))
        if (i.name == art) ag.push_back(i);
    if (ag.size() != 1) throw Stop("AssertionError: art group " + art);
    auto at = [&](uint64_t o) { return o + 4 <= q.d.size() ? q.u32(o) : 0u; };
    // an item header: its last three words are 0x12345
    auto is_item = [&](uint32_t pg, uint32_t off) {
        if (pg >= q.pages.size() || uint64_t(off) + 0x20 > q.pages[pg].size) return false;
        const uint64_t b = q.pbase(pg) + off;
        return at(b + 0x14) == 0x12345 && at(b + 0x18) == 0x12345 && at(b + 0x1c) == 0x12345;
    };
    // The art's own login table, left from the package it was made from (its entries count from that package's start
    // inside q: page k is q's page base + k, page 0 shifted to the art's offset); every entry of the right one names an
    // item header. It and the VRAM descriptor table after it on its page become the slice's tables. An item it names
    // that no page of q lists (its art's own PM_COLLECTION_2: q's login table names a collection of all of q's art
    // groups instead) kept the header of that package, its name and type pointers not moved with it: the slice lists it,
    // with them moved.
    const PakItem *lg = nullptr, *vt = nullptr;
    std::vector<std::pair<uint32_t, uint32_t>> entries;
    std::pair<uint32_t, uint32_t> from_pos;   // where that package starts in q
    const std::vector<PakItem> logins = q.items_of("PAK_LOGIN_TABLE"), vts = q.items_of("VRAM_DESC_TABLE");
    for (const PakItem &l : logins) {
        if (l.page == q.h[2] && l.off == q.h[3]) continue;   // q's own
        const uint64_t b = q.pbase(l.page) + l.data_off();
        const uint32_t n = q.u32(b);
        for (uint32_t k = 0; k < n && !lg; k++) {
            const uint32_t pg = q.u32(b + 8 + 8ull * k), off = q.u32(b + 12 + 8ull * k);
            if (pg > ag[0].page || (pg == 0 ? off > ag[0].off : off != ag[0].off)) continue;
            const uint32_t bp = ag[0].page - pg, bo = pg == 0 ? ag[0].off - off : 0;
            std::vector<std::pair<uint32_t, uint32_t>> e;
            for (uint32_t j = 0; j < n; j++) {
                const uint32_t p2 = q.u32(b + 8 + 8ull * j), o2 = q.u32(b + 12 + 8ull * j);
                e.push_back({bp + p2, p2 == 0 ? o2 + bo : o2});
                if (!is_item(e.back().first, e.back().second)) break;
            }
            if (e.size() == n && is_item(e.back().first, e.back().second)) {
                lg = &l;
                entries = e;
                from_pos = {bp, bo};
            }
        }
        if (lg) break;
    }
    // Folded: the package was made from more pages than it fills in q; the page holding the art group moved to the art's
    // offset, each of its other pages became a whole page of q: an entry there keeps its offset, on the one page of q
    // that has a listed item header at that offset.
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> shift_of;   // entry -> the offset its header's pointers moved by
    bool folded = false;
    auto whole_page = [&](uint32_t o2) -> std::pair<uint32_t, uint32_t> {
        uint32_t found = 0, hits = 0;
        for (uint32_t c = 0; c < q.pages.size(); c++)
            if (is_item(c, o2) && q.item_at(c, o2).listed) found = c, hits++;
        return {hits == 1 ? found : uint32_t(q.pages.size()), o2};
    };
    for (size_t li = 0; li < logins.size() && !lg; li++) {
        const PakItem &l = logins[li];
        if (l.page == q.h[2] && l.off == q.h[3]) continue;
        const uint64_t b = q.pbase(l.page) + l.data_off();
        const uint32_t n = q.u32(b);
        for (uint32_t k = 0; k < n && !lg; k++) {
            const uint32_t pk = q.u32(b + 8 + 8ull * k), ok = q.u32(b + 12 + 8ull * k);
            if (pk == 0 || ok > ag[0].off) continue;
            const uint32_t bo = ag[0].off - ok;
            std::vector<std::pair<uint32_t, uint32_t>> e;
            std::map<std::pair<uint32_t, uint32_t>, uint32_t> sh;
            bool all = true;
            for (uint32_t j = 0; j < n && all; j++) {
                const uint32_t p2 = q.u32(b + 8 + 8ull * j), o2 = q.u32(b + 12 + 8ull * j);
                e.push_back(p2 == pk ? std::make_pair(ag[0].page, o2 + bo) : whole_page(o2));
                sh[e.back()] = p2 == pk ? bo : 0;
                all = is_item(e.back().first, e.back().second);
            }
            if (all && e.size() == n) {
                lg = &l;
                entries = e;
                shift_of = sh;
                folded = true;
                from_pos = {ag[0].page, bo};
            }
        }
    }
    if (!lg) throw Stop("AssertionError: no login table for " + art);
    auto starts_listed = [&](uint32_t pg, uint32_t off) { return q.item_at(pg, off).listed; };
    std::vector<PakItem> unlisted;   // those items, their name and type read where the pointers now point
    for (const auto &[pg, off] : entries) {
        if (starts_listed(pg, off)) continue;
        if (pg != from_pos.first) throw Stop("AssertionError: " + art + " logs in an item no page lists");
        PakItem i = q.item_at(pg, off);
        const uint64_t hb = q.pbase(pg) + off;
        const uint32_t d = folded ? shift_of.at({pg, off}) : from_pos.second;
        i.name = q.pstr(pg, q.u64(hb) + d);
        i.type = q.pstr(pg, q.u64(hb + 8) + d);
        shift_of[{pg, off}] = d;
        unlisted.push_back(i);
    }
    for (const PakItem &v : vts)
        if (v.page == lg->page && v.off > lg->off && (!vt || v.off < vt->off)) vt = &v;
    if (!vt) throw Stop("AssertionError: no VRAM descriptor table for " + art);
    // the items the entries and the VRAM table reach through the pointers of their data
    std::map<uint32_t, std::vector<const PakItem *>> on;   // page -> its items
    for (const PakItem &i : q.items) on[i.page].push_back(&i);
    for (const PakItem &i : unlisted) on[i.page].push_back(&i);
    auto holder = [&](uint32_t pg, uint64_t o) -> const PakItem * {
        const auto it = on.find(pg);
        if (it == on.end()) return nullptr;
        for (const PakItem *i : it->second)
            if (o >= i->off && o < uint64_t(i->data_off()) + i->size) return i;
        return nullptr;
    };
    std::map<uint32_t, std::vector<const Pak::Fixup *>> from;
    for (const auto &f : q.fixups) from[f.src].push_back(&f);
    std::set<std::pair<uint32_t, uint32_t>> keep;
    std::vector<const PakItem *> todo;
    auto add = [&](const PakItem *i) {
        if (i && keep.insert({i->page, i->off}).second) todo.push_back(i);
    };
    add(holder(lg->page, lg->off));
    add(holder(vt->page, vt->off));
    // every item of that package (from its start to its VRAM descriptor table; its textures are the ones that table
    // names), then what the entries reach
    const std::pair<uint32_t, uint32_t> to_pos = {vt->page, vt->data_off() + vt->size};
    for (const PakItem &i : q.items)
        if (std::make_pair(i.page, i.off) >= from_pos && std::make_pair(i.page, i.off) < to_pos && i.type != "VRAM_DESC") add(&i);
    for (const auto &[pg, off] : entries) add(holder(pg, off));
    while (!todo.empty()) {
        const PakItem *i = todo.back();
        todo.pop_back();
        for (const Pak::Fixup *f : from[i->page])
            if (f->off >= i->data_off() && f->off < uint64_t(i->data_off()) + i->size)
                add(holder(f->dst, q.ptr(q.pbase(i->page) + f->off)));
    }
    for (const auto &[pg, off] : keep)
        if (const PakItem *i = holder(pg, off); i->type == "ARTGROUP_DATA" && i->name != art)
            throw Stop("AssertionError: " + art + " reaches art group " + i->name);
    // the pages from the first to the last one holding a kept item
    const uint32_t base = keep.begin()->first, last = keep.rbegin()->first;
    std::vector<uint32_t> pages;
    for (uint32_t pg = base; pg <= last; pg++) pages.push_back(pg);
    const Bytes vram(q.d.begin() + q.vram_base, q.d.end());
    Bytes out = write(q, pages, lg->page, lg->off, true, vt->page, vt->off, vram, false);
    const Pak s(out, "slice");
    {   // the login table: the entries, in the slice's page numbers
        const uint64_t b = s.pbase(lg->page - base) + lg->data_off();
        for (size_t k = 0; k < entries.size(); k++) {
            put32(out, size_t(b + 8 + 8 * k), entries[k].first - base);
            put32(out, size_t(b + 12 + 8 * k), entries[k].second);
        }
    }
    // each kept page lists only the art's items (the others' bytes stay, unlisted)
    for (size_t k = 0; k < pages.size(); k++) {
        const uint64_t eo = s.pages[k].file + s.pagehdr_size;
        const uint32_t n = s.u16(eo - 2);
        for (const auto &f : s.fixups)
            if (f.src == k && f.off >= s.pagehdr_size && f.off < s.pagehdr_size + 16ull * n)
                throw Stop("AssertionError: a pointer in the item list of page " + std::to_string(pages[k]));
        uint32_t m = 0;
        for (uint32_t j = 0; j < n; j++) {
            const uint32_t io = s.u32(eo + 16ull * j + 8);
            if (!keep.count({pages[k], io})) continue;
            if (m != j) std::copy_n(out.begin() + ptrdiff_t(eo + 16ull * j), 16, out.begin() + ptrdiff_t(eo + 16ull * m));
            m++;
        }
        std::fill_n(out.begin() + ptrdiff_t(eo + 16ull * m), 16ull * (n - m), uint8_t(0));
        for (const PakItem &i : unlisted) {   // listed now, its header's pointers moved
            if (i.page != pages[k]) continue;
            if (m == n) throw Stop("AssertionError: no room to list an item of " + art);
            const uint64_t hb = s.pbase(uint32_t(k)) + i.off;
            put32(out, size_t(hb + 4), uint32_t(q.u64(q.pbase(i.page) + i.off) + shift_of.at({i.page, i.off})));
            put32(out, size_t(hb + 12), uint32_t(q.u64(q.pbase(i.page) + i.off + 8) + shift_of.at({i.page, i.off})));
            const uint64_t e = eo + 16ull * m++;
            put32(out, size_t(e + 4), uint32_t(q.u64(q.pbase(i.page) + i.off) + shift_of.at({i.page, i.off})));   // the name
            put32(out, size_t(e + 8), i.off);
            put32(out, size_t(e + 12), s.u32(eo + 12));
        }
        put16(out, size_t(eo - 2), uint16_t(m));
    }
    return out;
}

Bytes slice_pages(const Pak &q, uint32_t page) {
    if (!q.ps3) throw Stop("AssertionError: not a PS3 pak");
    std::set<uint32_t> stop{q.h[2]};
    for (const PakItem &i : q.items_of("ARTGROUP_DATA")) stop.insert(i.page);
    const PakItem *lg = nullptr, *vt = nullptr;
    const std::vector<PakItem> logins = q.items_of("PAK_LOGIN_TABLE"), vts = q.items_of("VRAM_DESC_TABLE");
    for (const PakItem &i : logins) if (i.page == page && !lg) lg = &i;
    for (const PakItem &i : vts) if (i.page == page && !vt) vt = &i;
    if (!lg) throw Stop(fmt("AssertionError: no login table on page %u", unsigned(page)));
    return write(q, reach(q, page, stop), page, lg->off, vt != nullptr, page, vt ? vt->off : 0, {}, true);
}

const std::map<std::string, std::pair<std::string, size_t>> &lab_paks(const std::string &update, const std::string &data2) {
    static std::mutex mu;
    static std::map<std::string, std::map<std::string, std::pair<std::string, size_t>>> made;   // by (update, data2)
    std::lock_guard<std::mutex> l(mu);
    const std::string key = update + "\n" + data2;
    if (auto it = made.find(key); it != made.end()) return it->second;
    auto &idx = made[key];
    static const std::regex lab_name("^(lab|lt-box|mixer-map|chat-obj|cha-sound|cruise-ship|col-anim|ldn-pub|anim-|block-).*\\.pak$");
    auto add = [&](const std::string &path, const std::string &archive, size_t entry) {
        const std::string b = path.substr(path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/') + 1);
        if (std::regex_search(b, lab_name)) idx[b.substr(0, b.size() - 4)] = {archive, entry};
    };
    if (const std::string a = update + "/dlc-patch13.psarc"; !update.empty() && fs::exists(upath(a))) {
        Psarc p(upath(a));
        for (size_t i = 0; i < p.names.size(); i++) add(p.names[i], a, i + 1);
    }
    // then whatever the server's data gives (the packs its net18.bin lists, a later pack's file winning)
    for (const auto &[path, f] : serverdata::files(data2)) add(path, f.archive, f.entry);
    return idx;
}

Bytes lab_pak(const std::string &update, const std::string &data2, const std::string &name) {
    const auto &li = lab_paks(update, data2);
    auto l = li.find(name);
    if (l == li.end()) throw Stop("PS3 source " + name + " not in the Lab packs");
    return serverdata::File{l->second.first, l->second.second}.read();
}

std::optional<Bytes> lab_art(const std::string &update, const std::string &data2, const std::string &art) {
    const auto &li = lab_paks(update, data2);
    if (li.count(art)) return lab_pak(update, data2, art);
    // the PS3 paks that hold several Lab art groups (the Lab maps were built from these, 2026-11-01)
    for (const char *g : {"anim-col-square-tail", "anim-col-thrown-out", "anim-london-pub", "anim-london-pub-bathroom", "block-20x20x30",
                          "cruise-ship-ballroom-90-lod", "lab-multi-34-pak-ingame12"}) {
        if (!li.count(g)) continue;
        const Pak q(lab_pak(update, data2, g), std::string(g) + ".pak");
        const std::vector<std::string> a = arts(q);
        if (std::find(a.begin(), a.end(), art) != a.end()) return slice_art(q, art);
    }
    return std::nullopt;
}

}  // namespace u3::slicepak
