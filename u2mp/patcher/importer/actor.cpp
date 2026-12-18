// importer/actor.cpp: Uncharted 2 PS3 foreground actors (skins, props) -> PS4.
//
// The geometry comes from the PS3 pak (decoded by dctools ps3bg: prototypes, blocks merged per material run);
// materials, compiled effects (one span copied from the template) and the joint-name table come from a retail PS4
// template pak of the same skeleton. Each PS3 material becomes the template material of the same name, else a
// shadow-blocker one for shadow blockers, else the template's first main material, re-bound to the converted PS3
// textures (by texture kind: -color, -normal, -spec-mask ...; the remastered PS4 texture when the material exists on
// PS4; flat textures for a missing kind).
//
// What Uncharted 2 differs in (found on the PS3/PS4 pairs mp-hero-elena, mp-hero-merc, ...):
//   * item names: U2 PS3 FOREGROUND_SECTION (0x10: ptr LOD record, 0, skeleton sid, f32 lod) and unnamed PM_COLLECTION_2
//     items {1, ptr LOD record}, one per prototype ('mesh.collision.*' ones are collision); a LOD record (0x20 bytes)
//     points at the prototype. PS4 uses FOREGROUND_SECTION_2 / GEOMETRY_1 as U3.
//   * retail U2 PS4 skins carry the second UV set (slot 12, half2) and the vertex colour (slot 4, half4) where the PS3
//     blocks have them; submesh flags are 0 (U3 0x10000 on all but the last LOD); names Prototype0_mp_hero_elena,
//     mp_hero_elena_Prototype0_Submesh0.
//   * ARTGROUP_DATA, LEVEL_PATS_1 (the PS3 value kept), PACKAGE_ITEM_LOOKUP and the login order in the U2 layouts
//     (actorparts.cpp); props carry their own skeleton, animations, collision and sound banks.
//   * a prototype's instance-scope cbuffer capacity is raised to the number of distinct scope-3 cbuffers of the pak
//     (the converter's fixed 2 overflowed MeshInstance's list: the Gompa first-frame crash, u2mp/docs/PORT-RENDER.md).
#include "actor.hpp"

#include <variant>

#include "ps3bg.hpp"
#include "ps3fp.hpp"
#include "ps4actor.hpp"
#include "texcodec.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <regex>

namespace u2imp {

using namespace u3;
using u3::actor::TMat;

namespace {

const uint32_t PAD32 = 0xaaaaaaaa;
const std::string PS3_COOK_MARK = "texture1/";

uint32_t sidl(const std::string &latin1) { return u3::sid(bg::utf8_of(latin1)); }
// The PS4 loader finds a texture by the id of its short path. The community tool that made the server level packages
// renamed textures ('.../<name>.tga/<hash>.ndb') and kept the old id, which the PS3 materials still use to bind it:
// those match on the PS3 id, and the PS4 descriptor gets the id of the path it is written with.
// A BC1 / BC3 texture with its colour multiplied by a factor per channel, in linear light when the format is sRGB.
// Only the two colour endpoints of each block change; the PS4 tiling moves whole blocks, so they are taken as they lie.
Bytes scale_bc_colour(Bytes d, uint32_t fmt4, const std::array<double, 3> &k) {
    const bool bc1 = fmt4 == 0x47 || fmt4 == 0x48, bc3 = fmt4 == 0x4d || fmt4 == 0x4e, srgb = fmt4 == 0x48 || fmt4 == 0x4e;
    const size_t step = bc1 ? 8 : 16, at = bc1 ? 0 : 8;
    if ((!bc1 && !bc3) || d.size() % step) return d;
    auto scaled = [&](uint32_t v, uint32_t top, double f) {
        double x = double(v) / top;
        if (srgb) x = x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
        x = std::min(1.0, x * f);
        if (srgb) x = x <= 0.0031308 ? x * 12.92 : 1.055 * std::pow(x, 1 / 2.4) - 0.055;
        return uint32_t(std::lround(x * top));
    };
    auto colour = [&](uint32_t c) { return scaled(c >> 11, 31, k[0]) << 11 | scaled((c >> 5) & 63, 63, k[1]) << 5 | scaled(c & 31, 31, k[2]); };
    for (size_t i = at; i + 8 <= d.size(); i += step) {
        const uint32_t c0 = d[i] | d[i + 1] << 8, c1 = d[i + 2] | d[i + 3] << 8;
        uint32_t n0 = colour(c0), n1 = colour(c1);
        uint32_t idx = d[i + 4] | d[i + 5] << 8 | d[i + 6] << 16 | uint32_t(d[i + 7]) << 24;
        if (bc1) {   // the order of the two colours selects four colours or three and transparent: keep the block's mode
            const bool four = c0 > c1;
            if (four && n0 == n1) idx = 0;   // one colour left: every texel the first
            else if (four && n0 < n1) std::swap(n0, n1), idx ^= 0x55555555;
            else if (!four && n0 > n1) std::swap(n0, n1), idx ^= ~(idx >> 1) & 0x55555555;
        }
        const uint32_t out[2] = {n0, n1};
        for (size_t j = 0; j < 2; j++) d[i + 2 * j] = uint8_t(out[j]), d[i + 2 * j + 1] = uint8_t(out[j] >> 8);
        for (size_t j = 0; j < 4; j++) d[i + 4 + j] = uint8_t(idx >> (8 * j));
    }
    return d;
}

// A PS3 DXT5 normal map keeps X in the alpha block and Y in green; red and blue are empty. The PS4 shaders take X and
// Y from red and green (the retail normal maps are BC5), so passed through as BC3 such a map gave every texel the same
// wrong X: heads and arms were lit without their surface detail. Told by its data: no colour end point has more than one
// step of red or blue (the encoder's noise; a three-channel normal map has blue near the top).
bool two_channel_normal(const Bytes &d) {
    if (d.empty() || d.size() % 16) return false;
    bool any = false;
    for (size_t i = 8; i + 8 <= d.size(); i += 16) {
        const uint32_t c = d[i] | d[i + 1] << 8 | d[i + 2] | d[i + 3] << 8;
        if (c & 0xf01e) return false;
        any = any || c;
    }
    return any;
}
// ... as BC5: the alpha block is the red block as it is; the green of the colour block is written as a second block of
// that kind. Its four greens are the two end points and the two thirds between them; a BC4 block has steps of a seventh,
// so the thirds go to the nearest step (2/7 and 5/7).
Bytes two_channel_normal_to_bc5(Bytes d) {
    for (size_t i = 8; i + 8 <= d.size(); i += 16) {
        auto green = [&](size_t at) {
            const uint32_t g = ((d[at] | d[at + 1] << 8) >> 5) & 63;
            return uint8_t(g << 2 | g >> 4);
        };
        const uint8_t a = green(i), b = green(i + 2);
        const uint32_t idx = d[i + 4] | d[i + 5] << 8 | d[i + 6] << 16 | uint32_t(d[i + 7]) << 24;
        static const uint8_t FIRST_HIGH[4] = {0, 1, 3, 6}, FIRST_LOW[4] = {1, 0, 6, 3};
        uint64_t bits = 0;
        if (a != b)
            for (size_t p = 0; p < 16; p++) bits |= uint64_t((a > b ? FIRST_HIGH : FIRST_LOW)[(idx >> (2 * p)) & 3]) << (3 * p);
        d[i] = std::max(a, b), d[i + 1] = std::min(a, b);
        for (size_t j = 0; j < 6; j++) d[i + 2 + j] = uint8_t(bits >> (8 * j));
    }
    return d;
}

uint32_t ps4_id(const std::string &shrt, uint32_t ps3_hash) { return sidl(shrt) == ps3_hash ? ps3_hash : sidl(shrt); }
std::string u8s(const std::string &latin1) { return bg::utf8_of(latin1); }
float f32be(const Bytes &d, uint64_t o) {
    const uint32_t v = uint32_t(d.at(o)) << 24 | uint32_t(d.at(o + 1)) << 16 | uint32_t(d.at(o + 2)) << 8 | d.at(o + 3);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

// ------------------------------------------------------------------------------------------------ PS3 side
// the material name of each block of a prototype: proto+4 u16 material count, +6 u16 block count, +0x10 the material
// table {ptr material desc, u16 first block, u16 block count, ...}; desc -> material -> name. U2: a name without '/'
// gets the folder 'u2mp/unnamed' (some blockers have none)
std::vector<std::string> block_materials(const U2Src &s, const Ref &proto) {
    const Pak &p = s.p;
    const auto [pg, po] = proto;
    const uint32_t nmat = p.u16(p.pbase(pg) + po + 4), nblk = p.u16(p.pbase(pg) + po + 6);
    const Ref t = bg::need(p, pg, po + 0x10);
    std::vector<std::optional<std::string>> out(nblk);
    for (uint32_t m = 0; m < nmat; m++) {
        const uint64_t e = t.second + 0x10ull * m;
        const Ref sd = bg::need(p, t.first, e);
        const uint32_t first = bg::be16(p, p.pbase(t.first) + e + 4), cnt = bg::be16(p, p.pbase(t.first) + e + 6);
        const Ref mr = bg::need(p, sd.first, sd.second);
        const Ref nr = bg::need(p, mr.first, mr.second);
        const std::string nm = p.pstr(nr.first, nr.second);
        for (uint32_t k = first; k < first + cnt; k++) {
            if (k >= out.size()) throw Stop("IndexError: list assignment index out of range");
            out[k] = nm;
        }
    }
    std::vector<std::string> names;
    for (const auto &n : out) {
        if (!n) throw Stop("AssertionError: a block without material");
        names.push_back(n->find('/') != std::string::npos ? *n : "u2mp/unnamed/" + (n->empty() ? std::string("none") : *n));
    }
    return names;
}

struct Tag {
    std::string type, name;
    Bytes data;
};
std::vector<Tag> read_tags(const Pak &p) {
    std::vector<Tag> out;
    for (const PakItem &it : p.items)
        if (it.type == "TAG_FLOAT" || it.type == "TAG_INT" || it.type == "TAG_VEC4") {
            const uint64_t b = p.pbase(it.page) + it.data_off();
            out.push_back({it.type, it.name, Bytes(p.d.begin() + std::ptrdiff_t(b), p.d.begin() + std::ptrdiff_t(std::min<uint64_t>(b + it.size, p.d.size())))});
        }
    return out;
}

// the artgroup's targets as the U3 reader sees them (the entries resolved on the item's page) and its bucket count
struct Artgroup3 {
    std::string name;
    std::vector<std::optional<PakItem>> targets;
};
Artgroup3 ps3_artgroup(const U2Src &s) {
    const Pak &p = s.p;
    const auto ags = p.items_of("ARTGROUP_DATA");
    if (ags.empty()) throw Stop("IndexError: no ARTGROUP_DATA");
    const PakItem &it = ags[0];
    const uint32_t pg = it.page;
    const uint64_t b = it.data_off();
    const uint32_t n = p.pu32(pg, b);
    const uint64_t ents = bg::need(p, pg, b + 8).second;
    Artgroup3 a;
    a.name = it.name;
    const bool bundle = p.pu32(pg, b + 4) != 1;   // a community bundle's first art group: see read_artgroup
    for (uint32_t k = 0; k < n; k++) {
        const ORef r = s.res(pg, ents + 8ull * k);
        std::optional<PakItem> t = r ? std::optional<PakItem>(p.item_at(r->first, uint32_t(r->second))) : std::nullopt;
        if (bundle && t && t->type == "COLLISION_DATA_FOREGROUND" && t->name != "mesh.collision." + a.name) continue;
        a.targets.push_back(t);
    }
    return a;
}

// ------------------------------------------------------------------------------------------------ PS4 template
struct FgInfo {
    uint32_t skel, hier, njoints;
    Bytes names;
};
FgInfo tmpl_fg_info(const Pak &q) {
    const auto fs_ = q.items_of("FOREGROUND_SECTION_2");
    if (fs_.empty()) throw Stop("IndexError: no FOREGROUND_SECTION_2 in the template");
    const PakItem &it = fs_[0];
    const uint64_t b = q.pbase(it.page) + it.data_off();
    FgInfo f;
    f.skel = rd32le(q.d, b + 8);
    f.hier = rd32le(q.d, b + 12);
    const Ref jr = bg::need(q, it.page, it.data_off() + 0x10);
    const PakItem jitem = q.item_at(jr.first, uint32_t(jr.second - 0x20));
    const uint64_t jb = q.pbase(jr.first) + jr.second;
    f.names = Bytes(q.d.begin() + std::ptrdiff_t(jb), q.d.begin() + std::ptrdiff_t(std::min<uint64_t>(jb + jitem.size, q.d.size())));
    const auto gs = q.items_of("GEOMETRY_1");
    if (gs.empty()) throw Stop("IndexError: no GEOMETRY_1 in the template");
    const uint64_t sm = bg::need(q, gs[0].page, gs[0].data_off() + 0x10).second;
    f.njoints = q.pu32(gs[0].page, sm + 0x58);
    return f;
}

// ------------------------------------------------------------------------------------------------ helpers
const std::vector<std::pair<std::string, std::vector<std::string>>> TEX_KINDS = {
    {"-detail-normal", {"g_tNdFetchDetail3Map", "g_tNdFetchDetail1Map", "g_tNdFetchDetail2Map", "g_tDetailMap", "g_tDetailNormalMap"}},
    {"-spec-mask", {"g_tNdFetchMask4Map", "g_tSpecMaskMap", "g_tNdFetchExponentMap"}},
    {"-tint-mask", {"g_tNdFetchColorTintMask1Map", "g_tTintMaskMap"}},
    {"-normal", {"g_tNdFetchNormal1Map", "g_tNdFetchNormal2Map", "g_tNormalMap", "g_tNormalMap1"}},
    {"-color", {"g_tNdFetchColor1Map", "g_tNdFetchColor2Map", "g_tColorMap", "g_tColorMap1"}},
    {"-trans", {"g_tNdFetchHairAlphaMap", "g_tNdFetchTransparencyMap", "g_tTransparencyMap"}},
    {"-incand", {"g_tIncandescenceMaskMap", "g_tIncandescenceMap"}},
    {"-frost", {"g_tNdFetchOccupancyMaskMap", "g_tOccupancyMaskMap"}},
};
std::optional<std::string> tex_kind(const std::string &shrt) {
    std::string base = shrt.substr(0, shrt.find(".tga"));
    base = base.substr(0, base.find(".dds"));
    for (const auto &[suf, _] : TEX_KINDS)
        if ((base.size() >= suf.size() && base.compare(base.size() - suf.size(), suf.size(), suf) == 0) || base.find(suf + "-") != std::string::npos) return suf;
    auto ends = [&](const char *s) {
        const std::string x = s;
        return base.size() >= x.size() && base.compare(base.size() - x.size(), x.size(), x) == 0;
    };
    if (ends("_c") || ends("_clr") || ends("-c") || ends("_color")) return "-color";
    if (ends("_n") || ends("_nmt") || ends("-n") || ends("_normal") || ends("-normals")) return "-normal";
    if (ends("_s") || ends("_spc") || ends("-s") || ends("_spec") || ends("-spec-mask")) return "-spec-mask";
    if (ends("_e") || ends("-e") || ends("_emissive") || ends("-emissive")) return "-incand";
    if (ends("-trans") || ends("_trans") || ends("-alpha") || ends("_alpha") || ends("-opacity") || ends("_opacity")) return "-trans";
    std::string low = base;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (low.find("incand") != std::string::npos) return "-incand";
    if (low.find("occupancy") != std::string::npos || low.find("frost") != std::string::npos || low.find("snow") != std::string::npos) return "-frost";
    if (low.find("hero_evil_") != std::string::npos) return "-color";
    return std::nullopt;
}
std::set<std::string> split_set(const std::string &s, const std::string &seps) {
    std::set<std::string> out;
    size_t a = 0;
    for (size_t i = 0; i <= s.size(); i++)
        if (i == s.size() || seps.find(s[i]) != std::string::npos) {
            out.insert(s.substr(a, i - a));
            a = i + 1;
        }
    return out;
}
std::string dir_of(const std::string &n) { return n.substr(0, n.rfind('/')); }
std::string last_of(const std::string &n) { return n.substr(n.rfind('/') + 1); }
std::string key_of(const std::string &mn) { return dir_of(mn) + ":" + last_of(mn); }
std::string ps3_mat_name(std::string n) {
    const size_t c = n.rfind(':'), s = n.rfind('/');
    if (c != std::string::npos && (s == std::string::npos || c > s)) n[c] = '/';
    return n;
}
std::string base_any(std::string n) {
    n = n.substr(0, n.find(','));
    const size_t c = n.rfind(':'), s = n.rfind('/');
    if (c != std::string::npos && (s == std::string::npos || c > s)) return n.substr(0, c);
    if (s == std::string::npos) return n;
    const std::string last = n.substr(s + 1);
    const bool variant = last == "mp" || last == "heist-mp" || last == "mp-scarred" || last == "default" ||
                         last == "default-costume" || last == "fma" || last == "lod0" || last == "lod0-scarred" ||
                         (last.size() > 3 && last.compare(last.size() - 3, 3, "-mp") == 0) ||
                         (last.size() > 5 && last.compare(last.size() - 5, 5, "-game") == 0) ||
                         (last.size() > 5 && last.compare(last.size() - 5, 5, "-lod0") == 0);
    return variant ? n.substr(0, s) : n;
}
std::string before_comma(const std::string &s) { return s.substr(0, s.find(',')); }

struct TexE {
    uint32_t hash;
    std::string shrt, full;
    std::optional<std::string> kind;
    std::shared_ptr<PakWItem> desc, name;
};
using TexP = std::shared_ptr<TexE>;
struct Ps3Tex {   // a PS3 texture whose VRAM_DESC is made the first time a material binds it
    std::string shrt, full;
    uint32_t hash;
    std::optional<std::string> kind;
    uint32_t fmt4, w, h, mips;
    Bytes tiled;
    TexP real;
    const actor::RetailTexRef *retail = nullptr;   // the same texture in a retail actor pak: used instead of this cook
};

// the GEOMETRY_1 texture entries and bindings name a texture by its full path without '.ndb'
std::string bindfull(const std::string &full) { return full.size() >= 4 && full.compare(full.size() - 4, 4, ".ndb") == 0 ? full.substr(0, full.size() - 4) : full; }

struct SpanTarget {
    std::shared_ptr<RawSpan> span;
    size_t pos;
};

}  // namespace

// The texture kinds a template material binds (by its sampler names, else by the texture name).
std::set<std::string> material_kinds(const TMat &m) {
    std::set<std::string> k;
    for (const auto &b : m.binds) {
        std::optional<std::string> v;
        for (const auto &[suf, ps] : TEX_KINDS)
            if (std::find(ps.begin(), ps.end(), b.pname) != ps.end()) {
                v = suf;
                break;
            }
        if (!v) v = tex_kind(b.shrt);
        if (v) k.insert(*v);
    }
    return k;
}
std::optional<std::string> texture_kind(const std::string &shrt) { return tex_kind(shrt); }
// The retail U2 prop shaders name what they draw: colour, + bump (a normal map), specular (a specular mask) or diffuse.
// A PS3 material is drawn with the one its texture kinds ask for; glass, uber, blend and the other special shaders
// are never a stand-in (they change how an object looks beyond its textures).
std::string prop_shader_for(const std::set<std::string> &want) {
    return std::string("color-") + (want.count("-normal") ? "bump-" : "") + (want.count("-spec-mask") ? "specular" : "diffuse") + ".fx";
}
size_t prop_material_cost(const std::set<std::string> &want, const std::string &shader, const std::set<std::string> &have) {
    static const std::set<std::string> plain = {"color-diffuse.fx", "color-specular.fx", "color-bump-diffuse.fx", "color-bump-specular.fx"};
    if (!plain.count(shader)) return SIZE_MAX;
    return kind_cost(want, want.count("-trans") > 0, have) + (shader == prop_shader_for(want) ? 0 : 16);
}
// How far a template material is from what a PS3 material draws: each texture kind it uses and the template lacks 8,
// each kind the template adds 1 (frost / incandescence are optional layers: free); transparency missing 8, added 4.
size_t kind_cost(const std::set<std::string> &want, bool need_tr, const std::set<std::string> &have) {
    size_t cost = 0;
    for (const std::string &k : want)
        if (k != "-frost" && k != "-incand") cost += have.count(k) ? 0 : 8;
    for (const std::string &k : have) cost += want.count(k) || k == "-frost" || k == "-incand" ? 0 : 1;
    if (need_tr && !have.count("-trans")) cost += 8;
    if (!need_tr && have.count("-trans")) cost += 4;
    return cost;
}
// a texture by its source path: lower case, from art/ to its .tga / .dds (no cook folder, no cook hash)
std::string tex_path_key(const std::string &path) {
    std::string s = path;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (const size_t a = s.find("art/"); a != std::string::npos) s = s.substr(a);
    for (const char *e : {".tga", ".dds"})
        if (const size_t k = s.find(e); k != std::string::npos) return s.substr(0, k + 4);
    return s;
}
std::vector<std::string> ps3_block_materials(const U2Src &s, const Ref &proto) { return block_materials(s, proto); }

// ------------------------------------------------------------------------------------------------ U2 source view
U2Src::U2Src(const fs::path &path) : p(path) {
    if (!p.ps3) return;
    for (const PakItem &i : p.items) {
        std::optional<Ref> slot;
        if (i.type == "FOREGROUND_SECTION") slot = Ref{i.page, i.data_off()};
        else if (i.type == "PM_COLLECTION_2" && i.name.empty() && p.pu32(i.page, i.data_off()) == 1) slot = Ref{i.page, i.data_off() + 4};
        if (!slot) continue;
        const ORef rec = bg::res(p, slot->first, slot->second);
        const ORef in = rec ? bg::res(p, rec->first, rec->second) : std::nullopt;
        if (in) inner[*slot] = *in;
    }
}
ORef U2Src::res(uint32_t page, uint64_t off) const {
    if (auto it = inner.find(Ref{page, off}); it != inner.end()) return it->second;
    return bg::res(p, page, off);
}
std::vector<PakItem> U2Src::fg_items() const {
    if (!p.ps3) return p.items_of("FOREGROUND_SECTION_2");
    std::vector<PakItem> v;
    for (const PakItem &i : p.items)
        if (i.type == "FOREGROUND_SECTION" || i.type == "FOREGROUND_SECTION_2") v.push_back(i);
    return v;
}
std::vector<PakItem> U2Src::fg_collections() const {
    std::set<Ref> fg;
    for (const PakItem &i : fg_items())
        if (const ORef r = res(i.page, i.data_off())) fg.insert(*r);
    std::vector<PakItem> out;
    for (const PakItem &i : p.items)
        if (i.type == "PM_COLLECTION_2" && i.name.empty() && p.pu32(i.page, i.data_off()) == 1)
            if (const ORef r = res(i.page, i.data_off() + 4); r && fg.count(*r)) out.push_back(i);
    return out;
}
std::set<std::string> U2Src::types() const {
    std::set<std::string> t;
    for (const PakItem &i : p.items) t.insert(i.type);
    return t;
}

std::set<std::string> ps3_material_names(const U2Src &s) {
    std::set<std::string> names;
    for (const PakItem &i : s.fg_collections()) {
        const ORef pr = s.res(i.page, i.data_off() + 4);
        if (!pr) continue;
        try {
            for (const std::string &n : block_materials(s, *pr)) names.insert(n);
        } catch (const std::exception &) {
        }
    }
    return names;
}

uint32_t skeleton_sid(const Pak &p) {
    if (p.ps3) {
        for (const PakItem &i : p.items)
            if (i.type == "FOREGROUND_SECTION" || i.type == "FOREGROUND_SECTION_2") return p.pu32(i.page, i.data_off() + 8);
        throw Stop("IndexError: no FOREGROUND_SECTION");
    }
    const auto fs_ = p.items_of("FOREGROUND_SECTION_2");
    if (fs_.empty()) throw Stop("IndexError: no FOREGROUND_SECTION_2");
    return rd32le(p.d, p.pbase(fs_[0].page) + fs_[0].data_off() + 8);
}

// ------------------------------------------------------------------------------------------------ conversion
void convert_actor_pak(const fs::path &ps3_path, const fs::path &tmpl_path, const fs::path &out_path, bool by_features) {
    const U2Src s(ps3_path);
    const Pak &src = s.p;
    const Pak T(tmpl_path);
    const bool character = S(ps3_path.filename()).rfind("mp-hero", 0) == 0;
    if (!src.ps3 || T.ps3) throw Stop("AssertionError: a PS3 actor and a PS4 template");
    const Artgroup3 ag3 = ps3_artgroup(s);
    const std::string art = ag3.name;
    const std::vector<TMat> tmats = actor::tmpl_materials(T);
    const FgInfo tinfo = tmpl_fg_info(T);
    const FgInfo fi = skeleton_info(s, [&] { return tinfo; });
    std::vector<const TMat *> sb_tmpl, main_tmpl;
    for (const TMat &m : tmats) (m.name.find("shadowblocker") != std::string::npos ? sb_tmpl : main_tmpl).push_back(&m);

    // ---------------- geometry
    struct ProtoInfo {
        Ref proto;
        std::vector<Ref> blocks;
    };
    std::vector<std::pair<std::string, ProtoInfo>> protos;   // FG name -> prototype (a later name replaces, first position)
    for (const PakItem &it : s.fg_items()) {
        const Ref pr = bg::need(s.res(it.page, it.data_off()));
        const uint32_t nsub = src.u16(src.pbase(pr.first) + pr.second + 6);
        const Ref t = bg::need(src, pr.first, pr.second + 0x14);
        ProtoInfo x{pr, {}};
        for (uint32_t k = 0; k < nsub; k++)
            if (const ORef r = bg::res(src, t.first, t.second + 4ull * k)) x.blocks.push_back(*r);
        auto e = std::find_if(protos.begin(), protos.end(), [&](const auto &y) { return y.first == it.name; });
        if (e == protos.end()) protos.push_back({it.name, x});
        else e->second = x;
    }
    const std::vector<PakItem> fg_items = s.fg_items();
    std::vector<Ref> proto_list;   // the prototypes in collection order
    for (const PakItem &pm : s.fg_collections()) proto_list.push_back(bg::need(s.res(pm.page, pm.data_off() + 4)));
    std::map<Ref, size_t> pindex;
    for (size_t i = 0; i < proto_list.size(); i++) pindex[proto_list[i]] = i;
    struct Sub {
        std::string mat;
        uint32_t first;
        std::vector<bg::FgBlock> blocks;
    };
    std::vector<std::vector<Sub>> proto_out;
    std::vector<std::string> used_mats;
    for (const Ref &pr : proto_list) {
        const ProtoInfo *info = nullptr;
        for (const auto &[n, v] : protos)
            if (v.proto == pr) {
                info = &v;
                break;
            }
        if (!info) throw Stop("IndexError: list index out of range");
        const std::vector<std::string> mnames = block_materials(s, pr);
        std::vector<bg::FgBlock> blocks;
        // stop_at_blend: the pre-2026-11-13 decoding (stops at PS3 vertex attribute 0x15, the blend factor). Uncharted 3
        // actors read it since then; U2 keeps the old output until it is checked against U2 PS3 data
        for (const Ref &b : info->blocks) blocks.push_back(bg::decode_fg_block(src, b.first, b.second, true, true));
        std::vector<Sub> subs;
        for (size_t bi = 0; bi < blocks.size() && bi < mnames.size(); bi++) {   // zip
            bg::FgBlock &blk = blocks[bi];
            if (!subs.empty() && subs.back().mat == mnames[bi]) subs.back().blocks.push_back(std::move(blk));
            else subs.push_back({mnames[bi], uint32_t(bi), {}}), subs.back().blocks.push_back(std::move(blk));
        }
        for (const Sub &x : subs)
            if (std::find(used_mats.begin(), used_mats.end(), x.mat) == used_mats.end()) used_mats.push_back(x.mat);
        proto_out.push_back(std::move(subs));
    }

    // ---------------- textures
    PakWriter w;
    actor::AutoPages p0(w, std::nullopt, 0x1c0000);
    Bytes vram;
    std::vector<TexP> tex_entries;
    auto add_texture = [&](const std::string &shrt, uint32_t hash, uint32_t fmt4, uint32_t w_, uint32_t h_, uint32_t mips, const Bytes &tiled,
                           std::optional<uint32_t> flags, std::optional<uint32_t> unk20) {
        while (vram.size() % 0x100) vram.push_back(0);
        const uint64_t voff = vram.size();
        vram.insert(vram.end(), tiled.begin(), tiled.end());
        auto nameb = std::make_shared<Blob>("texname");
        nameb->cstr(u8s(shrt));
        auto name_item = p0.item("RAW_DATA", nameb);
        const std::string full4 = cook_prefix() + shrt;
        auto db = std::make_shared<Blob>("vramdesc");
        db->u64(0).u64(voff).u32(tiled.size()).u32(hash);
        db->u32(1).u32(fmt4);
        db->u32(unk20 ? *unk20 : (fmt4 == 0x48 || fmt4 == 0x4b || fmt4 == 0x4e ? 0x010f0000 : 0x01000000));
        db->u32(mips).u32(w_).u32(h_).u32(0).u32(flags ? *flags : 3);
        db->ptr(db, 0x40);
        db->cstr(u8s(full4));
        auto desc_item = p0.item("VRAM_DESC", db);
        auto e = std::make_shared<TexE>(TexE{hash, shrt, full4, tex_kind(shrt), desc_item, name_item});
        tex_entries.push_back(e);
        return e;
    };
    std::vector<std::shared_ptr<Ps3Tex>> ps3tex;
    // PS4 first: the retail actor paks of the template's folder (actor27/ps4) by texture path
    const fs::path retail_dir = tmpl_path.parent_path();
    const std::map<std::string, actor::RetailTexRef> *retail_index =
        lower(S(retail_dir.parent_path().filename())) == "actor27" ? &actor::retail_texture_index(retail_dir) : nullptr;
    // A character texture whose name tells no kind ('pema-eyes', 'elena-eyes', 'hair-color2') is a colour map when every
    // PS3 program that reads it decodes gamma (the gamma field of its texture references): before, such a texture was
    // not bound at all and the part drew a flat grey (Pinkerton's eyes). Environment maps (.dds) are read that way too
    // and stay what they are.
    fp::Ps3Programs ps3_programs(src);
    auto colour_by_use = [&](const std::string &shrt) {
        if (shrt.find(".dds") != std::string::npos) return false;
        try {
            return fp::texture_gamma(ps3_programs, shrt.substr(0, shrt.rfind('/'))) == 1;
        } catch (const std::exception &) {
            return false;
        }
    };
    for (const PakTexture &t : src.textures()) {
        const size_t k3 = t.path.find(PS3_COOK_MARK);
        const std::string shrt = k3 == std::string::npos ? t.path : t.path.substr(k3 + PS3_COOK_MARK.size());
        const auto f3 = tc::ps3_format(t);
        if (!f3 || !f3->compressed) continue;
        // the same texture (same path, the PS4 cook) in a retail actor pak: that one is bound instead of this cook, so
        // the game draws the remastered texture at its full size (exact paths only). The PS3 cook is still converted: it
        // is bound when the retail copy cannot be made
        const actor::RetailTexRef *rref = nullptr;
        if (retail_index)
            if (auto r = retail_index->find(actor::texture_key(t.path)); r != retail_index->end() && actor::retail_twin_ok(r->second, t.width, t.height)) rref = &r->second;
        const Bytes texels = src.vram_bytes(t.vramOffset, t.vramSize);
        Bytes tiled = tc::ps3_to_ps4_texels(texels, t.width, t.height, t.mips, f3->bpb);
        auto k = tex_kind(shrt);
        if (!k && character && colour_by_use(shrt)) k = "-color";
        const bool color = k && *k == "-color";
        uint32_t fmt4;
        if (f3->kind == "DXT1") fmt4 = color ? 0x48 : 0x47;
        else if (f3->kind == "DXT5") fmt4 = color ? 0x4e : 0x4d;
        else if (f3->kind == "DXT3") fmt4 = color ? 0x4b : 0x4a;
        else throw Unsupported("NotImplementedError: " + f3->kind);
        if (fmt4 == 0x4d && k && (*k == "-normal" || *k == "-detail-normal") && two_channel_normal(tiled)) tiled = two_channel_normal_to_bc5(std::move(tiled)), fmt4 = 0x53;
        ps3tex.push_back(std::make_shared<Ps3Tex>(Ps3Tex{shrt, cook_prefix() + shrt, t.hash, k, fmt4, t.width, t.height, t.mips, tiled, nullptr}));
        ps3tex.back()->retail = rref;
    }
    std::map<std::string, std::vector<std::shared_ptr<Ps3Tex>>> mat_tex;
    {
        std::vector<bg::Material3> m3;
        std::vector<bg::Texture3> t3;
        try {
            bg::read_materials(src, m3, t3);
        } catch (const std::exception &) {
        }
        std::map<uint32_t, std::shared_ptr<Ps3Tex>> by_hash;
        for (const auto &e : ps3tex) by_hash.emplace(e->hash, e);
        for (const bg::Material3 &m : m3)
            for (uint32_t i : m.textures)
                if (i < t3.size())
                    if (auto it = by_hash.find(t3[i].hash); it != by_hash.end()) mat_tex[m.name].push_back(it->second);
    }
    std::map<std::string, bg::Params> ps3_params;
    try {
        ps3_params = bg::all_material_params(src);
    } catch (const std::exception &) {
    }
    // a binding target: a texture entry (made) or a PS3 texture (made on first use)
    struct Ref_ {
        TexP made;
        std::shared_ptr<Ps3Tex> lazy;
        explicit operator bool() const { return made || lazy; }
    };
    // a retail actor texture as its pak has it (description and resident mips), once per texture
    std::map<std::string, std::unique_ptr<Pak>> retail_paks;
    std::map<std::string, TexP> retail_made;
    auto retail_copy = [&](const actor::RetailTexRef &r) -> TexP {
        if (auto it = retail_made.find(r.path); it != retail_made.end()) return it->second;
        std::unique_ptr<Pak> &p = retail_paks[S(r.pak)];
        if (!p) p = std::make_unique<Pak>(r.pak);
        for (const PakTexture &t : p->textures()) {
            if (t.path != r.path) continue;
            const size_t k = t.path.find(cook_prefix());
            const std::string shrt = k == std::string::npos ? t.path : t.path.substr(k + cook_prefix().size());
            return retail_made[r.path] = add_texture(shrt, t.hash, t.format, t.width, t.height, t.mips, p->vram_bytes(t.vramOffset, t.vramSize), t.unk34, t.unk20);
        }
        return nullptr;
    };
    auto use = [&](const Ref_ &e) -> TexP {
        if (e.made) return e.made;
        if (!e.lazy) return nullptr;
        if (!e.lazy->real && e.lazy->retail) e.lazy->real = retail_copy(*e.lazy->retail);
        if (!e.lazy->real) e.lazy->real = add_texture(e.lazy->shrt, ps4_id(e.lazy->shrt, e.lazy->hash), e.lazy->fmt4, e.lazy->w, e.lazy->h, e.lazy->mips, e.lazy->tiled, std::nullopt, std::nullopt);
        return e.lazy->real;
    };
    // a PS3 colour map times a material's own colour factor, as its own texture (the plain one may be bound elsewhere)
    std::map<std::string, TexP> scaled_cache;
    auto scaled_texture = [&](const Ps3Tex &t, const std::array<double, 3> &k) -> TexP {
        std::string shrt = t.shrt;
        const size_t dot = shrt.find(".tga");
        if (dot == std::string::npos) return nullptr;
        shrt.insert(dot, fmt("-x%03d-%03d-%03d", int(std::lround(k[0] * 100)), int(std::lround(k[1] * 100)), int(std::lround(k[2] * 100))));
        if (auto it = scaled_cache.find(shrt); it != scaled_cache.end()) return it->second;
        return scaled_cache[shrt] = add_texture(shrt, sidl(shrt), t.fmt4, t.w, t.h, t.mips, scale_bc_colour(t.tiled, t.fmt4, k), std::nullopt, std::nullopt);
    };
    std::map<std::string, TexP> flat_cache;
    auto flat_texture = [&](const std::string &kind) {
        if (auto it = flat_cache.find(kind); it != flat_cache.end()) return it->second;
        static const std::map<std::string, std::array<uint32_t, 3>> RGB = {
            {"-spec-mask", {40, 40, 40}}, {"-normal", {128, 128, 255}}, {"-color", {128, 128, 128}}, {"-tint-mask", {0, 0, 0}}, {"-detail-normal", {128, 128, 255}},
            {"-trans", {255, 255, 255}}, {"-shift", {128, 128, 128}}, {"-incand", {0, 0, 0}}, {"-frost", {0, 0, 0}}, {"-white", {255, 255, 255}}};
        const auto [lin, mips] = actor::bc1_flat(64, 64, RGB.at(kind).data());
        const Bytes tiled = tc::ps3_to_ps4_texels(lin, 64, 64, mips, 8);
        const std::string shrt = fmt("art/generated/u3mp/flat%s.tga/%016llX.ndb", kind.c_str(), (unsigned long long)sidl(kind));
        TexP e = add_texture(shrt, sidl(shrt), 0x47, 64, 64, mips, tiled, std::nullopt, std::nullopt);
        flat_cache[kind] = e;
        return e;
    };
    std::map<std::string, PakTexture> ttex;
    for (const PakTexture &t : T.textures()) ttex[t.path] = t;
    std::map<std::string, TexP> tcache;
    std::set<std::string> tnone;
    auto tmpl_texture = [&](std::string tfull) -> TexP {
        const std::string req = tfull;
        if (auto it = tcache.find(tfull); it != tcache.end()) return it->second;
        if (tnone.count(tfull)) return nullptr;
        auto it = ttex.find(tfull);
        if (it == ttex.end()) it = ttex.find(tfull + ".ndb");
        if (it == ttex.end()) it = ttex.find(tfull + ".ndb.error");
        if (it == ttex.end()) {
            tnone.insert(tfull);
            return nullptr;
        }
        const PakTexture &t = it->second;
        tfull = t.path;
        const size_t k = tfull.find(cook_prefix());
        const std::string shrt = k == std::string::npos ? tfull : tfull.substr(k + cook_prefix().size());
        TexP e = add_texture(shrt, t.hash, t.format, t.width, t.height, t.mips, T.vram_bytes(t.vramOffset, t.vramSize), t.unk34, t.unk20);
        e->full = req;
        tcache[req] = e;
        return e;
    };
    auto ttab = p0.item("TEXTURE_TABLE");

    // ---------------- materials (template copies, re-bound)
    auto pick_template = [&](const std::string &mname, const std::vector<std::shared_ptr<Ps3Tex>> &own) -> const TMat & {
        const std::string key = key_of(mname);
        for (const TMat &m : tmats)
            if (before_comma(m.name) == key) return m;
        const std::string base = base_any(mname);
        auto by_base = [&](const std::string &b) -> const TMat * {
            for (const char *v : {"default", "default-costume", "lod0", "lod0-scarred", "fma"})
                for (const TMat &m : tmats)
                    if (base_any(m.name) == b && material_variant(m.name) == v) return &m;
            for (const TMat &m : tmats)
                if (base_any(m.name) == b) return &m;
            return nullptr;
        };
        if (const TMat *m = by_base(base)) return *m;
        if (base.size() > 5 && base.compare(base.size() - 5, 5, "/vest") == 0)
            if (const TMat *m = by_base(base.substr(0, base.size() - 5) + "/body")) return *m;
        // another variant of a template object (Anniversary Drake's 'hero-main-outfit-cloth/mp-year-one' against the
        // twin's 'hero-main-outfit-cloth:default'): that object's material, its shader and constants, re-bound to the
        // PS3 textures below (not exact: base_any keeps the variant); before, the cost scoring picked the hair material
        if (const TMat *m = by_base(material_base(mname)); m && material_base(mname) != base) return *m;
        if (mname.find("shadowblocker") != std::string::npos && !sb_tmpl.empty()) return *sb_tmpl[0];
        if (main_tmpl.empty()) throw Stop("IndexError: the template has no main material");
        if (!character && by_features) {   // the main material closest in texture kinds (the first of equals)
            std::set<std::string> want;
            for (const auto &x : own)
                if (x->kind) want.insert(*x->kind);
            if (want.empty())   // the table names none of its textures: the kinds of all of them (as the template was chosen)
                for (const auto &x : ps3tex)
                    if (x->kind) want.insert(*x->kind);
            // PS4 first: the template material that binds most of this material's own textures (its PS4 twin)
            std::set<std::string> mine;
            for (const auto &x : own)
                if (const std::string k = tex_path_key(x->shrt); k.rfind("art/general/", 0) != 0) mine.insert(k);
            const TMat *best = main_tmpl[0];
            size_t best_hits = 0, best_cost = SIZE_MAX;
            for (const TMat *m : main_tmpl) {
                size_t hits = 0;
                for (const auto &b : m->binds) hits += mine.count(tex_path_key(b.full));
                const size_t c = prop_material_cost(want, m->shader, material_kinds(*m));
                if (hits > best_hits || (hits == best_hits && c < best_cost)) best_hits = hits, best_cost = c, best = m;
            }
            return *best;
        }
        if (!character) return *main_tmpl[0];
        std::set<std::string> want;
        for (const auto &x : own)
            if (x->kind) want.insert(*x->kind);
        std::string ln = mname;
        std::transform(ln.begin(), ln.end(), ln.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        auto has = [](const std::string &s, const char *x) { return s.find(x) != std::string::npos; };
        const bool need_tr = want.count("-trans") || has(ln, "hair") || has(ln, "beard") || has(ln, "eyelash") || has(ln, "alpha") || has(ln, "trans");
        auto kind_of_bind = [](const TMat::Bind &b) {
            for (const auto &[suf, ps] : TEX_KINDS)
                if (std::find(ps.begin(), ps.end(), b.pname) != ps.end()) return std::optional<std::string>(suf);
            return tex_kind(b.shrt);
        };
        auto kinds_of = [&](const TMat &m) {
            std::set<std::string> k;
            for (const auto &b : m.binds)
                if (auto v = kind_of_bind(b)) k.insert(*v);
            return k;
        };
        const TMat *best = main_tmpl[0];
        size_t best_cost = SIZE_MAX;
        std::set<std::string> score_want = want;
        score_want.erase("-frost");
        score_want.erase("-incand");
        const bool cloth_part = has(ln, "jacket") || has(ln, "pants") || has(ln, "cloth") || has(ln, "glove") || has(ln, "pouch") ||
                                has(ln, "pack") || has(ln, "body") || has(ln, "torso") || has(ln, "outfit") || has(ln, "shirt") ||
                                has(ln, "boot") || has(ln, "collar") || has(ln, "gear");
        if (cloth_part) {
            score_want.erase("-spec-mask");
            score_want.erase("-detail-normal");
        }
        for (const TMat *m : main_tmpl) {
            std::set<std::string> have;
            for (const auto &b : m->binds)
                if (auto k = kind_of_bind(b)) have.insert(*k);
            size_t cost = 0;
            for (const std::string &k : score_want) cost += have.count(k) ? 0 : 8;
            for (const std::string &k : have) cost += score_want.count(k) || k == "-frost" || k == "-incand" ? 0 : 1;
            if (need_tr && !have.count("-trans")) cost += 8;
            if (!need_tr && have.count("-trans")) cost += 4;
            std::string cn = m->name;
            std::transform(cn.begin(), cn.end(), cn.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            const bool donor_cloth = has(cn, "cloth") || has(cn, "fabric") || has(cn, "shirt") || has(cn, "manufacturedcloth");
            const bool donor_bad = has(cn, "knee") || has(cn, "pad") || has(cn, "holster") || has(cn, "metal") || has(cn, "plastic");
            bool donor_feat_cloth = false;
            for (const std::string &f : m->feats)
                if (f.find("CLOTH") != std::string::npos) donor_feat_cloth = true;
            // a hair shader only for a part that is hair or has a transparency map (brows, the eye's outer layer): its
            // features name cloth lighting too, so it won the cloth parts of a donor whose cloth materials have other
            // names (Pinkerton's suit on mp-hero-udf's hair material: no highlight mask, no occlusion, hair translucency
            // over the whole suit)
            bool donor_hair = false;
            for (const std::string &f : m->feats)
                if (f.find("HAIR") != std::string::npos) donor_hair = true;
            if (donor_hair && !need_tr) cost += 20;
            if (cloth_part) {
                cost += donor_cloth || donor_feat_cloth ? 0 : 10;
                cost += donor_bad ? 10 : 0;
            } else if (donor_cloth) cost += 2;
            if (has(ln, "eye")) cost += has(cn, "eye") ? 0 : 6;
            else if (has(ln, "mouth") || has(ln, "teeth")) cost += (has(cn, "teeth") || has(cn, "skin") || has(cn, "head")) ? 0 : 6;
            else if (has(ln, "head") || has(ln, "skin") || has(ln, "hand") || has(ln, "feet") || has(ln, "foot"))
                cost += (has(cn, "skin") || has(cn, "head") || has(cn, "hand") || has(cn, "arm")) ? 0 : 4;
            else if (has(ln, "metal") || has(ln, "knife") || has(ln, "radio") || has(ln, "holster") || has(ln, "knee"))
                cost += (has(cn, "metal") || has(cn, "plastic")) ? 0 : 4;
            if (has(ln, "hair") || has(ln, "beard") || has(ln, "eyelash")) cost += has(cn, "hair") ? 0 : 4;
            // a head on the donor's head material, arms and hands on its arm material: the retail arm material tints the
            // screen-space occlusion red-brown and a head material does not, so a head on it got a dark red neck
            if (has(ln, "arm") || has(ln, "hand")) cost += has(cn, "arm") || has(cn, "hand") ? 0 : 3;
            else if (has(ln, "head") || has(ln, "face")) cost += has(cn, "head") || has(cn, "face") ? 0 : 3;
            if (cost < best_cost) best_cost = cost, best = m;
        }
        return *best;
    };
    auto textures_for = [&](const std::string &mname) {
        if (auto it = mat_tex.find(ps3_mat_name(mname)); it != mat_tex.end() && !it->second.empty()) {
            std::vector<std::shared_ptr<Ps3Tex>> own = it->second;
            auto base_of = [](const Ps3Tex &e) {
                std::string b = e.shrt;
                const size_t t = b.find(".tga");
                if (t != std::string::npos) b.resize(t);
                const size_t d = b.find(".dds");
                if (d != std::string::npos) b.resize(d);
                if (e.kind && b.size() >= e.kind->size() && b.compare(b.size() - e.kind->size(), e.kind->size(), *e.kind) == 0)
                    b.resize(b.size() - e.kind->size());
                else if (const size_t p = b.rfind('_'); p != std::string::npos)
                    b.resize(p);
                else if (const size_t p = b.rfind('-'); p != std::string::npos)
                    b.resize(p);
                return b;
            };
            std::set<std::string> bases;
            for (const auto &e : own)
                if (e->kind) bases.insert(base_of(*e));
            for (const auto &e : ps3tex)
                if (e->kind && bases.count(base_of(*e)) && std::find(own.begin(), own.end(), e) == own.end()) own.push_back(e);
            return own;
        }
        const std::string stem = last_of(dir_of(mname));   // .../<file>/<material>
        std::vector<std::shared_ptr<Ps3Tex>> own;
        for (const auto &e : ps3tex)
            if (e->shrt.find(stem) != std::string::npos) own.push_back(e);
        if (own.empty()) {
            std::set<std::string> toks = split_set(stem, "-/");
            for (const char *x : {"mp", "a", "b", "c", "00", "01"}) toks.erase(x);
            std::vector<std::pair<size_t, std::shared_ptr<Ps3Tex>>> sc;
            for (const auto &e : ps3tex) {
                const std::set<std::string> t2 = split_set(e->shrt, "-/.");
                size_t n = 0;
                for (const std::string &t : toks) n += t2.count(t);
                sc.push_back({n, e});
            }
            std::stable_sort(sc.begin(), sc.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
            for (size_t i = 0; i < sc.size() && i < 4; i++) own.push_back(sc[i].second);
        }
        return own;
    };
    struct Bind {
        std::string pname;
        TexP e;
        std::string tshort, tfull;
    };
    struct MatRec {
        std::string ps3, name;
        const TMat *tm;
        std::vector<TMat::Param> params;
        std::vector<Bind> binds;
        std::vector<std::string> feats;
    };
    std::vector<MatRec> mat_recs;
    for (const std::string &mn : used_mats) {
        const auto own = textures_for(mn);
        const TMat &tm = pick_template(mn, own);
        const std::string mbase = base_any(mn);
        const bool exact = base_any(tm.name) == mbase ||
                           (mbase.size() > 5 && mbase.compare(mbase.size() - 5, 5, "/vest") == 0 &&
                            base_any(tm.name) == mbase.substr(0, mbase.size() - 5) + "/body");
        std::vector<TMat::Param> params = tm.params;
        std::set<std::string> own_params;
        std::string lm = mn;
        std::transform(lm.begin(), lm.end(), lm.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        const bool skin_mat = lm.find("head") != std::string::npos || lm.find("skin") != std::string::npos ||
                              lm.find("hand") != std::string::npos || lm.find("feet") != std::string::npos ||
                              lm.find("foot") != std::string::npos || lm.find("mouth") != std::string::npos ||
                              lm.find("teeth") != std::string::npos || lm.find("face") != std::string::npos;
        auto norm = [](std::string s) {
            const bool fl = s.size() > 3 && s[0] == 'g' && s[1] == '_' && s[2] == 'f' && std::isupper(static_cast<unsigned char>(s[3]));
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (fl) s = "g_" + s.substr(3);
            return s;
        };
        auto put = [](Bytes &b, size_t i, double v) {
            float f = float(v);
            uint32_t u = 0;
            std::memcpy(&u, &f, 4);
            for (size_t j = 0; j < 4 && 4 * i + j < b.size(); j++) b[4 * i + j] = uint8_t(u >> (8 * j));
        };
        auto set_param = [&](const std::string &name, const std::vector<double> &v) {
            for (auto &p : params)
                if (norm(p.name) == norm(name)) {
                    for (size_t j = 0; j < v.size() && 4 * j + 3 < p.vals.size(); j++) put(p.vals, j, v[j]);
                    own_params.insert(norm(p.name));
                    return true;
                }
            return false;
        };
        std::map<std::string, const std::vector<double> *> p3;
        const std::string pn = ps3_mat_name(mn);
        if (auto it = ps3_params.find(pn); it != ps3_params.end())
            for (const auto &[k, v] : it->second) p3[norm(k)] = &v;
        for (auto &p : params)
            if (auto it = p3.find(norm(p.name)); it != p3.end()) {
                for (size_t j = 0; j < it->second->size() && 4 * j + 3 < p.vals.size(); j++) put(p.vals, j, (*it->second)[j]);
                own_params.insert(norm(p.name));
            }
        auto p3v = [&](const char *n) -> const std::vector<double> * {
            auto it = p3.find(norm(n));
            return it == p3.end() ? nullptr : it->second;
        };
        if (!exact)
            if (const auto *v = p3v("g_cCheapSssDiffuseBase"); v && v->size() >= 3)
                set_param("g_cCheapSss", {(*v)[0], (*v)[1], (*v)[2]});
        // the colour of occluded ambient light is the PS3 material's own, as the retail pairs have it (mp-hero-roman and
        // mp-hero-sullivan skin: the same numbers on both); before, it was reset to white with the other tints
        if (character && !exact)
            if (const auto *v = p3v("g_cAmbientOcclColor"); v && v->size() >= 3)
                set_param("g_ambientOcclusionTint", {(*v)[0], (*v)[1], (*v)[2]});
        if (!exact) {
            bool cloth_lit = false;
            for (const std::string &f : tm.feats)
                if (f == "DIFFUSE_LIGHT_CHEAP_CLOTH") cloth_lit = true;
            if (cloth_lit) {
                std::vector<double> av = {0.5, 0.5, 0.5};
                if (const auto *v = p3v("g_cAmbientOcclColor"))
                    for (size_t j = 0; j < 3 && j < v->size(); j++) av[j] = std::max(av[j], (*v)[j]);
                if (!set_param("g_cAmbientOcclColor", av) && !own_params.count(norm("g_cAmbientOcclColor"))) {
                    TMat::Param p;
                    p.name = "g_cAmbientOcclColor";
                    p.cnt = 1;
                    p.vals.assign(16, 0);   // one vector, as every constant of a material (4 bytes left the other components to the next constant)
                    for (size_t j = 0; j < 3; j++) put(p.vals, j, av[j]);
                    params.push_back(std::move(p));
                }
            }
        }
        // A character part on another material's shader keeps its PS3 highlight too (before: none, so skin, leather and
        // metal were matt). The retail pairs keep brightness, exponent and metalness (mp-hero-eddie boots 0.3 / 8 / 0.55
        // and knife 0.55 / 12 / 0.15 on both); the environment strength was re-tuned there (knife 0.3 -> 0.55, jewellery
        // 0.4 -> 0.3), the PS3 value is the nearest we have. Not on a cloth-lit donor, whose retail materials have no
        // highlight (Eddie's trousers and shirt: PS3 0.03 and 0.2, PS4 0), and not where the PS3 highlight is masked and
        // the donor has no mask slot. A donor with an exponent range (skin) keeps its exponents: retail re-made them
        // (Eddie's skin: PS3 10, PS4 13..109). An eye material was re-made as a whole (Eddie's eyes: PS3 0.95 / 256,
        // PS4 10 / 1582), so an eye donor (the one with a cornea map) keeps its own highlight.
        const bool eye_donor = character && !exact && std::any_of(tm.binds.begin(), tm.binds.end(), [](const TMat::Bind &b) { return b.pname == "g_tNdFetchCorneaMap"; });
        bool own_highlight = false;
        if (character && !exact && !eye_donor) {
            auto has_feat = [&](const char *f) { return std::find(tm.feats.begin(), tm.feats.end(), f) != tm.feats.end(); };
            const bool mask_slot = std::any_of(tm.binds.begin(), tm.binds.end(), [](const TMat::Bind &b) { return b.pname == "g_tNdFetchMask4Map" || b.pname == "g_tSpecMaskMap"; });
            const bool masked = std::any_of(own.begin(), own.end(), [](const std::shared_ptr<Ps3Tex> &x) { return x->kind && *x->kind == "-spec-mask"; });
            own_highlight = !has_feat("DIFFUSE_LIGHT_CHEAP_CLOTH") && (mask_slot || !masked);
        }
        if (exact || own_highlight) {
            const bool exponent_range = own_highlight && std::any_of(params.begin(), params.end(), [&](const TMat::Param &p) { return norm(p.name) == "g_specularexponentmin"; });
            if (const auto *v = p3v("g_fSpecularScale_fSpecularExponentMax_fMetalness")) {
                if (v->size() > 0) set_param("g_specularBrightness", {(*v)[0]});
                if (v->size() > 1 && !exponent_range) set_param("g_specularExponentMax", {(*v)[1]});
                if (v->size() > 2) set_param("g_specularMetalness", {(*v)[2]});
            }
            if (const auto *v = p3v("g_fSpecular2Scale"); v && !v->empty()) set_param("g_specularSecondLobeBrightness", {(*v)[0]});
            if (const auto *v = p3v("g_fSpecular2ExponentMax"); v && !v->empty() && !exponent_range) set_param("g_specularSecondLobeExponent", {(*v)[0]});
            if (const auto *v = p3v("g_fSpecularScaleEnvMap"); v && !v->empty()) set_param("g_specularEnvironmentStrength", {(*v)[0]});
        }
        if (const auto *v = p3v("g_fDetailScale"); v && !v->empty()) set_param("g_uvScale2", {(*v)[0]});
        if (!exact)
            for (auto &p : params) {
                if (own_params.count(norm(p.name))) continue;
                const std::string n = norm(p.name);
                std::optional<double> v;
                if (n.rfind("g_colortint", 0) == 0 || n.rfind("g_uvscale", 0) == 0 ||
                    n.rfind("g_facingtint", 0) == 0 || n == "g_diffusecolorbordertint" ||
                    n == "g_ambientocclusiontint" || (skin_mat && n.rfind("g_colorbrightness", 0) == 0))
                    v = 1.0;
                else if (n.rfind("g_uvoffset", 0) == 0 || n.rfind("g_timescroll", 0) == 0 || n == "g_distortionstrength" ||
                         n.rfind("g_distortionintensity", 0) == 0 || n.rfind("g_rim", 0) == 0 ||
                         (!eye_donor && (n == "g_specularbrightness" || n == "g_specularenvironmentstrength" ||
                                         n == "g_specularsecondlobebrightness" || n == "g_specularmetalness")))
                    v = 0.0;
                if (v)
                    for (size_t j = 0; j < p.vals.size() / 4; j++) put(p.vals, j, *v);
            }
        // A PS3 hair material (it has the hair highlight constants) on another character's hair shader. Its highlight colours, exponents and shifts are its
        // own (the retail pairs keep them: mp-hero-eddie, mp-hero-roman), not the donor's (Drake's bluish highlight on
        // every head). Its colour map is multiplied by 'g_fDiffuseScale' and 'g_cDiffuse' on the PS3; such a donor has
        // no constant for that, so the factor goes into the texture (Pinkerton's hair and beard: 0.2, and drew white).
        std::optional<std::array<double, 3>> colour_factor;
        if (character && !exact && p3v("g_cHairSpecularColor1") &&
            std::any_of(tm.feats.begin(), tm.feats.end(), [](const std::string &f) { return f.find("GLOBAL_HAIR") != std::string::npos; })) {
            for (const char *n : {"1", "2"})
                if (const auto *v = p3v((std::string("g_cHairSpecularColor") + n).c_str()); v && v->size() >= 3)
                    set_param(std::string("g_hairSpecularColor") + n, {(*v)[0], (*v)[1], (*v)[2]});
            if (const auto *v = p3v("g_fAlphaTransValue_fAmbientScale_fNoiseRepeat_fHairShift1"); v && v->size() >= 4)
                set_param("g_noiseRepeat", {(*v)[2]}), set_param("g_hairShift1", {(*v)[3]});
            if (const auto *v = p3v("g_fHairShift2_fHairShiftScalar_fHairSpecularExp1_fHairSpecularExp2"); v && v->size() >= 4) {
                set_param("g_hairShift2", {(*v)[0]}), set_param("g_hairShiftScalar", {(*v)[1]});
                set_param("g_hairSpecularExp1", {(*v)[2]}), set_param("g_hairSpecularExp2", {(*v)[3]});
            }
            std::array<double, 3> k{1, 1, 1};
            if (const auto *v = p3v("g_cDiffuse"); v && v->size() >= 3) k = {(*v)[0], (*v)[1], (*v)[2]};
            if (const auto *v = p3v("g_fDiffuseScale"); v && !v->empty())
                for (double &x : k) x *= (*v)[0];
            if (std::any_of(k.begin(), k.end(), [](double x) { return std::abs(x - 1) > 0.01; })) colour_factor = k;
        }
        std::map<std::string, std::shared_ptr<Ps3Tex>> by_path;
        for (const auto &x : ps3tex) by_path[dir_of(x->shrt)] = x;
        MatRec rec{mn, "", &tm, std::move(params), {}, tm.feats};
        TexP hair_alpha;   // what this material's hair alpha slot got
        for (const auto &b : tm.binds) {
            std::vector<std::string> want;
            for (const auto &[suf, ps] : TEX_KINDS)
                if (std::find(ps.begin(), ps.end(), b.pname) != ps.end()) want.push_back(suf);
            Ref_ e;
            if (exact) {
                if (TexP t = tmpl_texture(b.full)) e.made = t;
                else if (auto it = by_path.find(b.shrt); it != by_path.end()) e.lazy = it->second;
            }
            // the template slot's own texture path in the PS3 pak only when it is this PS3 material's (its table and their
            // siblings, else the textures found for it): another material's texture of that path drew on the wrong part
            auto mine = [&](const std::shared_ptr<Ps3Tex> &x) {
                return exact || own.empty() || std::any_of(own.begin(), own.end(), [&](const std::shared_ptr<Ps3Tex> &y) { return dir_of(y->shrt) == dir_of(x->shrt); });
            };
            if (e) {
            } else if (auto it = by_path.find(b.shrt); it != by_path.end() && mine(it->second))
                e.lazy = it->second;
            else if (!exact && !want.empty()) {
                std::shared_ptr<Ps3Tex> c;
                for (const auto &x : own)
                    if (x->kind && *x->kind == want[0]) {
                        c = x;
                        break;
                    }
                if (c) e.lazy = c;
                else if (character || by_features) e.made = flat_texture(want[0]);   // (by kinds: not the template object's own picture)
                else if (TexP t = tmpl_texture(b.full)) e.made = t;
                else e.made = flat_texture(want[0]);
            } else if (character && !exact && (b.pname == "g_tNdFetchMask1Map" || b.pname == "g_tNdFetchMask2Map" || b.pname == "g_tNdFetchMask3Map")) {
                // a colour layer the donor multiplies by its Mask<n> texture; retail fills it with the material's
                // '-detail' map (mp-hero-eddie: PS3 'eddie-pants-detail' -> Mask3). This PS3 material's own '-detail' map,
                // else white, which leaves the colour as it is: the donor's map drew that character's cloth pattern over
                // this one (Eddie's camouflage on Zeke's collar, cuffs and trousers)
                std::shared_ptr<Ps3Tex> c;
                for (const auto &x : own)
                    if (std::string n = x->shrt.substr(0, x->shrt.find(".tga")); n.size() > 7 && n.compare(n.size() - 7, 7, "-detail") == 0) {
                        c = x;
                        break;
                    }
                if (c) e.lazy = c;
                else e.made = flat_texture("-white");
            } else if (character && !exact && b.pname == "g_tNdFetchAmbientOcclusionMap") {
                // the part's own occlusion map ('head-ao', 'cloth-ao'), else white: the donor's map (Drake's arms) put
                // its shadows on this character's face and clothes
                std::shared_ptr<Ps3Tex> c;
                for (const auto &x : own)
                    if (std::string n = x->shrt.substr(0, x->shrt.find(".tga")); n.size() > 3 && n.compare(n.size() - 3, 3, "-ao") == 0) {
                        c = x;
                        break;
                    }
                if (c) e.lazy = c;
                else e.made = flat_texture("-white");
            } else if (character && !exact && b.pname == "g_tNdFetchWrinkleNormalMap") {
                e.made = flat_texture("-normal");   // no wrinkles of the donor's own body on this one
            } else if (character && !exact && b.pname == "g_tNdFetchHairAlphaWetMap" && hair_alpha) {
                e.made = hair_alpha;   // wet hair keeps its shape: retail binds one texture to both (Sullivan, Roman), not the donor's hair
            } else
                e.made = tmpl_texture(b.full);   // environment maps, cornea, hair noise ...: the template's texture
            if (colour_factor && e.lazy && b.pname == "g_tNdFetchColor1Map")
                if (TexP t = scaled_texture(*e.lazy, *colour_factor)) e = Ref_{t, nullptr};
            if (b.pname == "g_tNdFetchHairAlphaMap") hair_alpha = use(e);
            rec.binds.push_back({b.pname, use(e), b.shrt, b.full});
        }
        if (!exact) {
            std::shared_ptr<Ps3Tex> inc;
            for (const auto &x : own)
                if (x->kind && *x->kind == "-incand") { inc = x; break; }
            if (inc) {
                auto has_bind = [&](const char *n) {
                    return std::any_of(rec.binds.begin(), rec.binds.end(), [&](const Bind &b) { return b.pname == n; });
                };
                if (!has_bind("g_tIncandescenceMaskMap")) {
                    Ref_ ce;
                    ce.lazy = inc;
                    rec.binds.push_back({"g_tIncandescenceMaskMap", use(ce), inc->shrt, ""});
                }
                if (std::find(rec.feats.begin(), rec.feats.end(), "ND_INCANDESCENCE") == rec.feats.end())
                    rec.feats.push_back("ND_INCANDESCENCE");
                auto ensure = [&](const char *n, double v) {
                    for (auto &pp : rec.params)
                        if (norm(pp.name) == norm(n)) { put(pp.vals, 0, v); return; }
                    TMat::Param pp;
                    pp.name = n;
                    pp.cnt = 1;
                    pp.vals.assign(16, 0);
                    put(pp.vals, 0, v);
                    rec.params.push_back(std::move(pp));
                };
                ensure("g_fIncandescenceStrength", 4.0);
                ensure("g_fIncandescenceMaskStength", 1.0);
            }
        }
        rec.name = dir_of(mn) + ":" + last_of(mn) + fmt(",00000000-0000-0000-0000-%012llx,", (unsigned long long)sidl(mn)) + tm.shader;
        mat_recs.push_back(std::move(rec));
    }
    {   // the texture table (every texture, by hash)
        std::vector<TexP> order = tex_entries;
        std::stable_sort(order.begin(), order.end(), [](const TexP &a, const TexP &b) { return a->hash < b->hash; });
        auto namesb = std::make_shared<Blob>("ttnames");
        for (const TexP &e : order) namesb->ptr(e->name->data);
        auto names_item = p0.item("RAW_DATA", namesb);
        auto hashb = std::make_shared<Blob>("tthash");
        for (const TexP &e : order) hashb->u32(e->hash);
        auto hash_item = p0.item("RAW_DATA", hashb);
        auto tb = ttab->data;
        tb->u64(order.size()).ptr(hash_item->data).ptr(names_item->data);
        tb->ptr(tb, 0x20);
        for (const TexP &e : order) tb->ptr(e->desc->data);
    }

    // ---------------- effects (verbatim from the template)
    auto [span, span_items] = actor::extract_effect_span(T);
    p0.span(span);

    // ---------------- geometry buffers
    auto strs = std::make_shared<Blob>("geostrings");
    std::map<std::string, size_t> spool;
    auto S = [&](const std::string &x) -> int64_t {
        auto it = spool.find(x);
        if (it == spool.end()) it = spool.emplace(x, strs->cstr(u8s(x))).first;
        return int64_t(it->second);
    };
    auto raw = [&](const Bytes &data, const std::string &name = "") {
        auto b = std::make_shared<Blob>("raw");
        b->raw(data);
        return p0.item("RAW_DATA", b, name)->data;
    };
    auto fmtb = std::make_shared<Blob>("vtxfmt");
    // slots 0 position, 1 uv, 2 normal, 3 tangent; U2 adds 12 (second uv) and 4 (vertex colour)
    const std::vector<std::pair<int, std::array<uint8_t, 4>>> FMT = {
        {0, {0, 0, 0x0c, 0x06}}, {1, {1, 0, 0x04, 0x22}}, {2, {2, 0, 0x08, 0x0a}}, {3, {3, 0, 0x08, 0x0a}}, {12, {12, 0, 0x04, 0x22}}, {4, {4, 0, 0x08, 0x0a}}};
    std::map<int, size_t> fmt_off;
    for (const auto &[slot, f] : FMT) {
        fmt_off[slot] = fmtb->size();
        fmtb->raw(Bytes(f.begin(), f.end()));
    }
    p0.item("RAW_DATA", fmtb);
    auto halfs = [](const std::vector<double> &v) {
        Bytes o;
        for (double x : v) {
            const uint16_t h = actor::f16b(x);
            o.push_back(uint8_t(h));
            o.push_back(uint8_t(h >> 8));
        }
        return o;
    };
    // the rows of an attribute over a submesh's blocks, with `extra` columns of 1.0 appended (concatenate + ones)
    auto rows = [](const std::vector<bg::FgBlock> &bl, const char *k, size_t pad_to) {
        std::vector<double> out;
        for (const auto &b : bl) {
            const Mat &m = *b.get(k);
            for (size_t r = 0; r < m.rows; r++) {
                for (size_t c = 0; c < m.cols; c++) out.push_back(m.at(r, c));
                for (size_t c = m.cols; c < pad_to; c++) out.push_back(1.0);
            }
        }
        return out;
    };
    auto all_have = [](const std::vector<bg::FgBlock> &bl, const char *k) {
        for (const auto &b : bl)
            if (!b.get(k)) return false;
        return true;
    };
    struct SubRec {
        std::string name, mat;
        uint32_t nv, ni, ns, flags;
        std::shared_ptr<PakWItem> st, skin;
        std::shared_ptr<Blob> ib;
        bool sb;
    };
    std::vector<SubRec> sub_records;
    struct ProtoRec {
        std::string name;
        std::vector<std::string> subnames;
        size_t off = 0;
    };
    std::vector<ProtoRec> proto_records;
    for (size_t pi = 0; pi < proto_out.size(); pi++) {
        ProtoRec pr{proto_name(pi, art), {}, 0};
        for (const Sub &x : proto_out[pi]) {
            uint32_t nv = 0;
            for (const auto &b : x.blocks) nv += b.nverts;
            Bytes pos;
            for (const auto &b : x.blocks) {
                const Mat &m = *b.get("pos");
                for (double v : m.v) {
                    const float f = float(v);
                    uint8_t q[4];
                    std::memcpy(q, &f, 4);
                    pos.insert(pos.end(), q, q + 4);
                }
            }
            Bytes idx;
            uint32_t base = 0;
            for (const auto &b : x.blocks) {
                for (const auto &t : b.tris)
                    for (uint32_t v : t) {
                        const uint16_t u = uint16_t(v + base);
                        idx.push_back(uint8_t(u));
                        idx.push_back(uint8_t(u >> 8));
                    }
                base += b.nverts;
            }
            std::vector<std::tuple<int, int, Bytes>> streams = {{0, 12, pos}};
            if (all_have(x.blocks, "uv0")) streams.push_back({1, 4, halfs(rows(x.blocks, "uv0", 0))});
            if (all_have(x.blocks, "uv1")) streams.push_back({12, 4, halfs(rows(x.blocks, "uv1", 0))});
            if (all_have(x.blocks, "normal")) {
                std::vector<double> n;
                for (const auto &b : x.blocks) {
                    const Mat &m = *b.get("normal");
                    for (size_t r = 0; r < m.rows; r++) {
                        for (size_t c = 0; c < m.cols; c++) n.push_back(m.at(r, c));
                        n.push_back(1.0);
                    }
                }
                streams.push_back({2, 8, halfs(n)});
            }
            if (all_have(x.blocks, "tangent")) {
                const size_t cols = x.blocks[0].get("tangent")->cols;
                streams.push_back({3, 8, halfs(rows(x.blocks, "tangent", cols == 3 ? 4 : cols))});
            }
            if (all_have(x.blocks, "color0")) {
                std::vector<double> c = rows(x.blocks, "color0", 0);
                const size_t cols = x.blocks[0].get("color0")->cols;
                double mn = c.empty() ? 0 : c[0];
                for (double v : c) mn = std::min(mn, v);
                if (mn < 0)
                    for (double &v : c) v = (v + 1.0) / 2.0;
                if (cols == 3) {
                    std::vector<double> c4;
                    for (size_t i = 0; i < c.size(); i += 3) c4.insert(c4.end(), {c[i], c[i + 1], c[i + 2], 1.0});
                    c = c4;
                }
                streams.push_back({4, 8, halfs(c)});
            }
            std::shared_ptr<PakWItem> sk_item;
            std::shared_ptr<Blob> ib;
            bool skinned = true;
            for (const auto &b : x.blocks) skinned = skinned && b.has_skin;
            struct SkinRaw {
                uint32_t total;
                std::shared_ptr<Blob> counts, offs, joints, wts;
            };
            std::optional<SkinRaw> skin;
            if (skinned) {
                Bytes counts, offs, joints, wts;
                uint64_t total = 0;
                for (const auto &b : x.blocks)
                    for (const auto &inf : b.skin) {
                        const uint16_t c = uint16_t(inf.size());
                        counts.push_back(uint8_t(c)), counts.push_back(uint8_t(c >> 8));
                        offs.push_back(uint8_t(total)), offs.push_back(uint8_t(total >> 8));
                        total += c;
                        for (const auto &[j, wv] : inf) {
                            joints.push_back(uint8_t(j)), joints.push_back(uint8_t(j >> 8));
                            const float f = float(double(wv) / 255.0);
                            uint8_t q[4];
                            std::memcpy(q, &f, 4);
                            wts.insert(wts.end(), q, q + 4);
                        }
                    }
                skin = SkinRaw{uint32_t(total), raw(counts), raw(offs), raw(joints), raw(wts)};
            }
            ib = raw(idx);
            auto st = std::make_shared<Blob>("streams");
            for (const auto &[slot, stride, data] : streams) {
                auto db = raw(data);
                st->u32((uint32_t(stride) << 16) | 1).u32(data.size()).ptr(fmtb, int64_t(fmt_off.at(slot))).ptr(db);
            }
            auto st_item = p0.item("RAW_DATA", st);
            if (skin) {
                auto skb = std::make_shared<Blob>("skin");
                skb->u32(0).u32(skin->total).ptr(skin->counts).ptr(skin->offs).ptr(skin->joints).ptr(skin->wts);
                sk_item = p0.item("RAW_DATA", skb);
            }
            const MatRec *mrec = nullptr;
            for (const MatRec &m : mat_recs)
                if (m.ps3 == x.mat) {
                    mrec = &m;
                    break;
                }
            const std::string sname = submesh_name(art, pi, x.first);
            pr.subnames.push_back(sname);
            const bool sb = x.mat.find("shadowblocker") != std::string::npos;
            sub_records.push_back({sname, mrec->name, nv, uint32_t(idx.size() / 2), uint32_t(streams.size()), sb ? 0x01000100u : 0u, st_item, sk_item, ib, sb});
        }
        proto_records.push_back(std::move(pr));
    }
    auto subs_blob = std::make_shared<Blob>("submeshes");
    for (const SubRec &r : sub_records) {
        Blob &b = *subs_blob;
        b.u64(0).ptr(strs, S(r.name)).u32(1).u32(r.flags).u32(r.sb ? 1 : 0).u32(0);
        b.u32(r.nv).u32(r.ni).u32(r.ns).u32(0).ptr(r.st->data).u64(0).ptr(r.ib);
        b.ptr(strs, S(r.mat)).i32(-1).u32(0).u32(fi.njoints).u32(0);
        b.ptr(r.skin ? r.skin->data : nullptr);
        b.raw(Bytes(0x20, 0));
    }
    p0.item("RAW_DATA", subs_blob);
    auto protob = std::make_shared<Blob>("prototypes"), plist = std::make_shared<Blob>("protolist"), flagsb = std::make_shared<Blob>("protoflags"),
         snl = std::make_shared<Blob>("subnames");
    for (ProtoRec &pr : proto_records) {
        const size_t foff = flagsb->size();
        flagsb->raw(Bytes{1, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0});
        const size_t soff = snl->size();
        for (const std::string &n : pr.subnames) snl->ptr(strs, S(n)).i32(-1).u32(0);
        pr.off = protob->size();
        protob->u32(3).u32(pr.subnames.size()).u32(0).u32(0x5791a421);
        protob->ptr(strs, S(pr.name)).ptr(snl, int64_t(soff)).ptr(flagsb, int64_t(foff)).u64(0);
        protob->u32(2).u32(1);
        protob->raw(Bytes(0x78 - 0x38, 0));
    }
    for (const ProtoRec &pr : proto_records) plist->ptr(protob, int64_t(pr.off));
    for (const auto &b : {protob, flagsb, snl, plist}) p0.item("RAW_DATA", b);
    // the textures the materials bind (GEOMETRY_1 texture entries)
    auto texb = std::make_shared<Blob>("geotextures");
    std::vector<TexP> gtex;
    for (const MatRec &m : mat_recs)
        for (const Bind &b : m.binds)
            if (b.e && std::find(gtex.begin(), gtex.end(), b.e) == gtex.end()) gtex.push_back(b.e);
    for (const TexP &e : gtex) texb->ptr(strs, S(bindfull(e->full))).u32(e->hash).u32(0x200).u32(0x101).i32(-1).u32(0).u32(4).u64(0);
    auto featb = std::make_shared<Blob>("features"), parb = std::make_shared<Blob>("params"), valb = std::make_shared<Blob>("paramvalues"),
         bindb = std::make_shared<Blob>("bindings"), matb = std::make_shared<Blob>("materials");
    for (const MatRec &m : mat_recs) {
        const TMat &tm = *m.tm;
        const size_t foff = featb->size();
        for (const std::string &f : m.feats) featb->ptr(strs, S(f));
        const size_t poff = parb->size();
        for (const auto &pa : m.params) {
            const size_t voff = valb->size();
            valb->raw(pa.vals);
            parb->ptr(strs, S(pa.name)).ptr(valb, int64_t(voff)).u32(pa.cnt).u32(0);
        }
        const size_t boff = bindb->size();
        for (const Bind &b : m.binds) {
            std::string shrt, full;
            if (b.e) {
                shrt = b.e->shrt.size() >= 4 && b.e->shrt.compare(b.e->shrt.size() - 4, 4, ".ndb") == 0 ? dir_of(b.e->shrt) : b.e->shrt;
                full = bindfull(b.e->full);
            } else
                shrt = b.tshort, full = b.tfull;
            bindb->ptr(strs, S(b.pname)).ptr(strs, S(shrt)).ptr(strs, S(full)).i32(-1).u32(0).u64(0);
        }
        matb->ptr(strs, S(m.name)).ptr(strs, S(tm.shader));
        matb->ptr(m.feats.empty() ? nullptr : featb, int64_t(foff)).ptr(strs, S(tm.hash));
        matb->ptr(m.params.empty() ? nullptr : parb, int64_t(poff)).ptr(m.binds.empty() ? nullptr : bindb, int64_t(boff));
        matb->u32(m.feats.size()).u32(m.params.size()).u32(m.binds.size()).u32(tm.x3);
        matb->u32(tm.tail).u32(0);
    }
    for (const auto &b : {featb, parb, valb, bindb, matb, texb})
        if (b->size()) p0.item("RAW_DATA", b);
    p0.item("RAW_DATA", strs);
    auto gb = std::make_shared<Blob>("geometry");
    gb->u32(0x10).u32(1);
    gb->u64(sub_records.size()).ptr(subs_blob);
    gb->u64(proto_records.size()).ptr(plist);
    gb->u64(0).ptr(nullptr);
    gb->u64(gtex.size()).ptr(gtex.empty() ? nullptr : texb);
    gb->u64(mat_recs.size()).ptr(matb);
    gb->u64(0).u64(0);
    auto geo = p0.item("GEOMETRY_1", gb);

    // ---------------- FOREGROUND_SECTION_2 (+ joint names)
    std::vector<std::shared_ptr<PakWItem>> fg_out;
    for (const PakItem &it : fg_items) {
        const Ref pr = bg::need(s.res(it.page, it.data_off()));
        const float lod = f32be(src.d, src.pbase(it.page) + it.data_off() + 0xc);
        const size_t pi = pindex.at(pr);
        auto jn = raw(fi.names, "debugMeshJointNameLoc");
        auto fb = std::make_shared<Blob>("fg");
        fb->ptr(fb, 0x1c).u32(fi.skel).u32(fi.hier).ptr(jn);
        uint8_t q[4];
        std::memcpy(q, &lod, 4);
        fb->raw(Bytes(q, q + 4));
        fb->cstr(u8s(proto_records[pi].name));
        fg_out.push_back(p0.item("FOREGROUND_SECTION_2", fb, u8s(it.name)));
    }
    // ---------------- tags
    std::vector<std::shared_ptr<PakWItem>> tag_items;
    for (const Tag &t : read_tags(src)) {
        auto tb = std::make_shared<Blob>("tag");
        Bytes d = t.data;
        const size_t n = t.type == "TAG_VEC4" ? 4 : 1;
        if (d.size() < 4 * n) throw Stop("struct.error: tag size");
        Bytes o;
        for (size_t k = 0; k < n; k++)
            for (int j = 3; j >= 0; j--) o.push_back(d[4 * k + size_t(j)]);
        tb->raw(o);
        tag_items.push_back(p0.item(t.type, tb, u8s(t.name)));
    }
    // ---------------- U2: the items a prop carries, the U2 artgroup
    const ExtraItems ex = extra_items(s, p0, ag3.targets);
    const ArtgroupU2 ag = read_artgroup(src);
    auto artgroup = p0.item("ARTGROUP_DATA", build_artgroup(ag.name, artgroup_entries(ag.targets, ex.made), keys_for(ag.targets), ag.nb, ag.lists), u8s(art));
    auto lp = std::make_shared<Blob>("levelpats");
    lp->raw(level_pats(src));
    auto levelpats = p0.item("LEVEL_PATS_1", lp);
    auto pkglookup = p0.item("PACKAGE_ITEM_LOOKUP", lookup_blob(art, artgroup));
    // ---------------- page 1 + login
    Page &p1 = w.page();
    auto span_item = std::make_shared<PakWItem>();
    span_item->type = "EFFECT_TABLE";
    span_item->span_ref = span;
    for (const PakItem &i : span_items)
        if (i.type == "EFFECT_TABLE") {
            span_item->span_pos = i.off - span_items[0].off;
            break;
        }
    std::map<std::string, std::vector<std::shared_ptr<PakWItem>>> by = {{"ARTGROUP_DATA", {artgroup}}, {"LEVEL_PATS_1", {levelpats}}, {"EFFECT_TABLE", {span_item}},
                                                                        {"TEXTURE_TABLE", {ttab}},       {"GEOMETRY_1", {geo}},          {"FOREGROUND_SECTION_2", fg_out},
                                                                        {"PACKAGE_ITEM_LOOKUP", {pkglookup}}};
    for (const auto &[t, it] : ex.order) by[t].push_back(it);
    std::vector<std::shared_ptr<PakWItem>> descs;
    for (const TexP &e : tex_entries) descs.push_back(e->desc);
    make_login_and_vram_page(w, p1, login_order(src, by, tag_items), descs);
    w.vram = vram;
    Bytes data = w.build();
    for (const auto &pg : w.pages)   // break the self-reference cycles
        for (auto &part : pg->parts)
            if (auto *it = std::get_if<std::shared_ptr<PakWItem>>(&part)) (*it)->data->relocs.clear();
    fix_cbuffer_capacity(data);
    write_bytes(out_path, data);
}

// ------------------------------------------------------------------------------------------------ cbuffer capacity
// A GEOMETRY_1 prototype states at +0x30 how many instance-scope (scope 3) constant buffers its materials' programs
// declare; MeshInstance::Init allocates that many slots per instance and appends one per distinct cbuffer unchecked.
// Every prototype states at least the number of distinct scope-3 cbuffer records of the pak ({ptr members, u32 n, u32
// size, u32 name, u32 scope sid 0x6bbcf890, u32 id, u32 1, ...}).
namespace {
const uint32_t CB_SCOPE_INSTANCE = 0x6bbcf890;
size_t scope3_cbuffers(const Bytes &d) {
    std::set<std::pair<uint32_t, uint32_t>> out;
    for (size_t i = 0; i + 4 <= d.size(); i++) {
        if (rd32le(d, i) != CB_SCOPE_INSTANCE) continue;
        if (i >= 4 && i % 4 == 0 && i + 12 <= d.size()) {
            const uint32_t name = rd32le(d, i - 4), cid = rd32le(d, i + 4), one = rd32le(d, i + 8);
            if (one == 1 && name && cid) out.insert({name, cid});
        }
    }
    return out.size();
}
}  // namespace
size_t fix_cbuffer_capacity(Bytes &d) {
    const Pak q(d, "converted");
    const size_t need = scope3_cbuffers(q.d);
    const auto gs = q.items_of("GEOMETRY_1");
    if (gs.empty()) return 0;
    size_t raised = 0;
    const ORef pl = bg::res(q, gs[0].page, gs[0].data_off() + 0x20);
    const uint64_t n = rd64le(q.d, q.pbase(gs[0].page) + gs[0].data_off() + 0x18);
    for (uint64_t i = 0; i < (pl ? n : 0); i++) {
        const Ref r = bg::need(q, pl->first, pl->second + 8 * i);
        const uint64_t off = q.pbase(r.first) + r.second + 0x30;
        if (rd32le(q.d, off) < need) wr32le(&d[off], uint32_t(need)), raised++;
    }
    return raised;
}

}  // namespace u2imp
