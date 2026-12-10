// dctools/slicepak.cpp: a stand-alone PS3 package cut out of one that holds several art groups or sub-packages (the
// Lab maps' sources: lab-multi-34-pak-ingame12 holds map 34's level data and its spawners; anim-london-pub and others
// hold several Lab art groups). The pages the chosen part's login table reaches are kept in their order, renumbered;
// the header, page table, fixups and the kept login tables' page numbers are written for the new numbering. Was
// actor33/lib/slicepak.py (2026-11-01).
#include "slicepak.hpp"
#include "psarc.hpp"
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
    const std::string d2 = data2 + "/build/main/";
    for (const std::string &a : {update + "/dlc-patch13.psarc", d2 + "lab-multi-01-7.psarc", d2 + "actor-parts-7.psarc",
                                 d2 + "lab-trench-v1-7.psarc"}) {
        if (update.empty() && a == update + "/dlc-patch13.psarc") continue;
        if (data2.empty() && a != update + "/dlc-patch13.psarc") continue;
        if (!fs::exists(upath(a))) continue;
        Psarc p(upath(a));
        for (size_t i = 0; i < p.names.size(); i++) {
            const std::string &n = p.names[i];
            const std::string b = n.substr(n.find_last_of('/') == std::string::npos ? 0 : n.find_last_of('/') + 1);
            if (std::regex_search(b, lab_name)) idx[b.substr(0, b.size() - 4)] = {a, i + 1};
        }
    }
    return idx;
}

Bytes lab_pak(const std::string &update, const std::string &data2, const std::string &name) {
    const auto &li = lab_paks(update, data2);
    auto l = li.find(name);
    if (l == li.end()) throw Stop("PS3 source " + name + " not in the Lab packs");
    Psarc a(upath(l->second.first));
    return a.read(l->second.second);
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
