// dctools/ps4stage.cpp: see ps4stage.hpp.
#include "ps4stage.hpp"

#include "collision.hpp"
#include "normal_blend.hpp"
#include "proc.hpp"
#include "ps3fp.hpp"
#include "ps4writer.hpp"
#include "texcodec.hpp"
#include "u3fix.hpp"
#include "visinfo.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <regex>
#include <set>
#include <unordered_map>

#if defined(__clang__)
#pragma clang fp contract(off)   // float results must match numpy's
#endif

namespace u3::stage {
namespace {

const size_t PAGE_LIMIT = 0x1c0000;
const uint32_t PAD32 = 0xaaaaaaaa;
const uint32_t MAX_BLOCKS = 20;   // PS4 splits a PS3 material group every 20 blocks

// PS3 attribute id -> (PS4 slot, components, PS4 type); type 6 f32x3, 0x22 f16x2, 0x0a f16x4. 0x78 is the second vertex
// colour (U3 only): on the retail pairs slot 6 holds its values unchanged, alpha 1 (Desert Village's sliding sand keeps
// its flow direction there)
struct AttrMap {
    int slot, nc, ty;
};
const std::vector<std::pair<int, AttrMap>> ATTR = {{1, {0, 3, 6}},     {0x11, {1, 2, 0x22}}, {0x12, {12, 2, 0x22}},
                                                   {2, {2, 4, 0x0a}},  {3, {3, 4, 0x0a}},    {0x15, {4, 4, 0x0a}},
                                                   {0x4c, {8, 4, 0x0a}}, {0x13, {5, 2, 0x22}}, {0x4e, {255, 3, 6}},
                                                   {0x78, {6, 4, 0x0a}}};
const AttrMap *attr_map(int aid) {
    for (const auto &[a, m] : ATTR)
        if (a == aid && !(g_u2 && a == 0x78)) return &m;
    return nullptr;
}
bool inst_attr(int aid) { return aid == 0x4c || aid == 0x13 || aid == 0x4e; }
size_t tsize(int ty) { return ty == 6 ? 12 : ty == 0x22 ? 4 : 8; }

bool starts_with(const std::string &s, const std::string &e) { return s.compare(0, e.size(), e) == 0; }
bool ends_with(const std::string &s, const std::string &e) { return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0; }
bool has(const std::string &s, const char *x) { return s.find(x) != std::string::npos; }
std::string after_prefix(const std::string &s) {   // s.split(cook_prefix(), 1)[-1]
    const size_t k = s.find(cook_prefix());
    return k == std::string::npos ? s : s.substr(k + cook_prefix().size());
}
uint32_t sidu(const std::string &latin1) { return sid(bg::utf8_of(latin1)); }

// a float32 as Python gives it back after struct.unpack + struct.pack (a signalling NaN comes out quiet)
uint32_t quiet(uint32_t bits) { return ((bits & 0x7f800000u) == 0x7f800000u && (bits & 0x7fffffu)) ? bits | 0x400000u : bits; }
// a shader constant name as its parts: 'g_fUvScale_fUv2Scale' -> {g_fUvScale, g_fUv2Scale},
// 'g_slopeParamIn_slopeParamOut' -> {g_slopeParamIn, g_slopeParamOut} (every part after 'g_' camelCase, one float each);
// any other name is one part
std::vector<std::string> name_parts(const std::string &k) {
    if (k.compare(0, 2, "g_") != 0) return {k};
    std::vector<std::string> parts;
    size_t a = 2;
    for (;;) {
        const size_t e = k.find('_', a);
        parts.push_back(k.substr(a, e == std::string::npos ? std::string::npos : e - a));
        if (e == std::string::npos) break;
        a = e + 1;
    }
    if (parts.size() < 2) return {k};
    for (const std::string &s : parts) {
        if (s.size() < 2 || !std::islower((unsigned char)s[0])) return {k};
        if (g_u2) {
            if (!(std::isupper((unsigned char)s[1]) || std::isdigit((unsigned char)s[1]))) return {k};
            continue;
        }
        bool camel = false;
        for (size_t j = 1; j < s.size(); j++) camel = camel || std::isupper((unsigned char)s[j]) || std::isdigit((unsigned char)s[j]);
        if (!camel) return {k};
    }
    for (std::string &s : parts) s = "g_" + s;
    return parts;
}
// the scalar parts of a material's constants: each part of a packed name, and every one-float constant
std::map<std::string, double> packed_parts(const bg::Params &ps) {
    std::map<std::string, double> out;
    for (const auto &[k, v] : ps) {
        const std::vector<std::string> pn = name_parts(k);
        if (pn.size() > 1 && (g_u2 || pn.size() == v.size())) {
            for (size_t j = 0; j < pn.size() && j < v.size(); j++) out.emplace(pn[j], v[j]);
        } else if (v.size() == 1)
            out.emplace(k, v[0]);
    }
    // the old surface shaders' one scroll speed (UV per second) is the prime-shader's layer-1 scroll
    if (auto x = out.find("g_fTimeScrollX"); x != out.end()) out.emplace("g_timeScrollU1", x->second);
    if (auto y = out.find("g_fTimeScrollY"); y != out.end()) out.emplace("g_timeScrollV1", y->second);
    return out;
}
// the prime-shader constants that move a surface over time
bool motion_param(const std::string &n) {
    auto digit_end = [&](const char *pre) {
        const size_t l = std::strlen(pre);
        return n.size() == l + 1 && n.compare(0, l, pre) == 0 && std::isdigit((unsigned char)n.back());
    };
    return digit_end("g_timeScrollU") || digit_end("g_timeScrollV") || digit_end("g_distortionSpeed") || digit_end("g_distortionIntensity") ||
           digit_end("g_tiltVelocity") || digit_end("g_animAmplitude") || n == "g_flowTiltVelocity";
}

uint32_t f32b(double d) {
    const float f = float(d);
    uint32_t v;
    std::memcpy(&v, &f, 4);
    return quiet(v);   // a NaN from a double is quiet in Python too
}
float as_float(uint32_t v) {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
double py_round5(double x) {   // Python round(x, 5): the decimal rounding of the exact value
    if (!std::isfinite(x)) return x;
    char b[512];
    std::snprintf(b, sizeof b, "%.5f", x);
    return std::strtod(b, nullptr);
}
// struct.pack of a value array with its first float replaced (the others come back as Python gives them)
void set_first_float(Bytes &vals, double v) {
    if (vals.size() < 4) throw Stop("IndexError: list assignment index out of range");
    Bytes nv;
    for (size_t j = 0; j + 4 <= vals.size(); j += 4) {
        const uint32_t x = j == 0 ? f32b(v) : quiet(rd32le(vals, j));
        for (int k = 0; k < 4; k++) nv.push_back(uint8_t(x >> (8 * k)));
    }
    vals = nv;
}
// numpy float64 -> float16 (round half to even, overflow to inf, NaN payload kept)
uint16_t f16b(double v) {
    uint64_t d;
    std::memcpy(&d, &v, 8);
    const uint16_t h_sgn = uint16_t((d & 0x8000000000000000ull) >> 48);
    uint64_t d_exp = d & 0x7ff0000000000000ull, d_sig;
    if (d_exp >= 0x40f0000000000000ull) {
        if (d_exp == 0x7ff0000000000000ull) {
            d_sig = d & 0x000fffffffffffffull;
            if (d_sig) {
                uint16_t ret = uint16_t(0x7c00u + (d_sig >> 42));
                if (ret == 0x7c00u) ret++;
                return uint16_t(h_sgn + ret);
            }
        }
        return uint16_t(h_sgn + 0x7c00u);
    }
    if (d_exp <= 0x3f00000000000000ull) {
        if (d_exp < 0x3e60000000000000ull) return h_sgn;
        d_exp >>= 52;
        d_sig = 0x0010000000000000ull + (d & 0x000fffffffffffffull);
        d_sig <<= (d_exp - 998);
        if ((d_sig & 0x003fffffffffffffull) != 0x0010000000000000ull) d_sig += 0x0010000000000000ull;
        return uint16_t(h_sgn + uint16_t(d_sig >> 53));
    }
    const uint16_t h_exp = uint16_t((d_exp - 0x3f00000000000000ull) >> 42);
    d_sig = d & 0x000fffffffffffffull;
    if ((d_sig & 0x000007ffffffffffull) != 0x0000020000000000ull) d_sig += 0x0000020000000000ull;
    const uint16_t h_sig = uint16_t(d_sig >> 42);
    return uint16_t(h_sgn + h_exp + h_sig);
}

void put16(Bytes &o, uint32_t v) { o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8)); }
void put32(Bytes &o, uint32_t v) { for (int k = 0; k < 4; k++) o.push_back(uint8_t(v >> (8 * k))); }
void put64(Bytes &o, uint64_t v) { for (int k = 0; k < 8; k++) o.push_back(uint8_t(v >> (8 * k))); }
void set32(Bytes &o, size_t at, uint32_t v) { for (int k = 0; k < 4; k++) o.at(at + k) = uint8_t(v >> (8 * k)); }
void set64(Bytes &o, size_t at, uint64_t v) { for (int k = 0; k < 8; k++) o.at(at + k) = uint8_t(v >> (8 * k)); }

Bytes stream_bytes(int ty, const Mat &a) {
    Bytes o;
    const size_t nc = ty == 6 ? 3 : ty == 0x22 ? 2 : 4;
    o.reserve(a.rows * nc * (ty == 6 ? 4 : 2));
    for (size_t i = 0; i < a.rows; i++)
        for (size_t c = 0; c < nc; c++) {
            if (c >= a.cols) throw Stop("IndexError: stream with too few components");
            if (ty == 6) put32(o, f32b(a.at(i, c)));
            else put16(o, f16b(a.at(i, c)));
        }
    return o;
}

Mat concat(const std::vector<Mat> &parts, size_t cols) {
    size_t rows = 0;
    for (const Mat &m : parts) {
        rows += m.rows;
        if (m.cols != cols) throw Stop("ValueError: all the input array dimensions must match");
    }
    Mat o(rows, cols);
    size_t r = 0;
    for (const Mat &m : parts) {
        std::copy(m.v.begin(), m.v.end(), o.v.begin() + std::ptrdiff_t(r * cols));
        r += m.rows;
    }
    return o;
}

// PS3 decoded attribute -> PS4 stream array (components per PS4 type)
Mat to_ps4(int aid, const Mat &val, size_t nv) {
    const AttrMap &m = *attr_map(aid);
    Mat v(nv, size_t(m.nc));
    const size_t k = std::min<size_t>(size_t(m.nc), val.cols);
    if (val.rows != nv) throw Stop("ValueError: attribute rows");
    for (size_t i = 0; i < nv; i++)
        for (size_t c = 0; c < k; c++) v.at(i, c) = val.at(i, c);
    if ((aid == 2 || aid == 0x15 || aid == 0x78) && val.cols < 4)
        for (size_t i = 0; i < nv; i++) v.at(i, 3) = 1.0;
    if (aid == 0x15 && val.cols < 3)
        for (size_t i = 0; i < nv; i++)
            for (size_t c = val.cols; c < 3; c++) v.at(i, c) = 0.0;
    if (aid == 3 && val.cols < 4)
        for (size_t i = 0; i < nv; i++) v.at(i, 3) = 1.0;
    if (aid == 0x4e)
        for (double &x : v.v) x = std::nearbyint(x * 16.0) / 16.0;   // PS4 keeps 1/16 steps
    return v;
}

Mat attr_values(const Pak &p, uint32_t fpg, uint64_t fmt, const bg::Attr &a, const ORef &data, uint32_t nv, const std::map<int, int> &prec) {
    auto pi = prec.find(a.id);
    Mat val = bg::decode_attr(p, fpg, fmt, a, data ? data->first : 0, data ? data->second : 0, nv, pi == prec.end() ? -1 : pi->second);
    if ((a.id == 0x15 || a.id == 0x4e || a.id == 0x78) && (a.fmt & 0xf0) == 0)
        for (double &x : val.v) x = (x + 1.0) / 2.0;   // colour / instance constant: unorm
    return val;
}

struct Block {
    uint32_t nv = 0;
    std::vector<std::pair<int, Mat>> attrs;   // in format order
    std::map<int, Mat> base_inst;
    std::vector<std::map<int, Mat>> inst;      // per instance
    std::vector<bool> inst_lm;                 // the instance carries its own lightmap uvs
    std::vector<int> order;
    std::vector<std::array<uint32_t, 3>> tris;
    bool has_skin = false;
    std::vector<bg::Influence> skin;
    const Mat *attr(int aid) const {
        for (const auto &[a, m] : attrs)
            if (a == aid) return &m;   // dict(b['attrs']): the last of an id wins
        return nullptr;
    }
};
const Mat *last_attr(const Block &b, int aid) {
    const Mat *r = nullptr;
    for (const auto &[a, m] : b.attrs)
        if (a == aid) r = &m;
    return r;
}

Block decode_block3(const Pak &p, const Ref &blk, const std::vector<std::pair<ORef, ORef>> &insts, bool sky) {
    const auto [pg, bo] = blk;
    Block out;
    const Ref cnt = bg::need(p, pg, bo + 0x24);
    out.nv = p.pu32(cnt.first, cnt.second);
    const Ref f = bg::need(p, pg, bo + 0x28), s = bg::need(p, pg, bo);
    const std::vector<bg::Attr> attrs = bg::read_format(p, f.first, f.second);
    const std::map<int, int> prec = bg::block_prec(p, f.first, f.second, attrs);
    for (const bg::Attr &a : attrs) out.order.push_back(a.id);
    for (size_t ai = 0; ai < attrs.size(); ai++) {
        const bg::Attr &a = attrs[ai];
        if (!attr_map(a.id)) continue;
        const ORef r = bg::res(p, s.first, s.second + 8 * ai);
        Mat v = to_ps4(a.id, attr_values(p, f.first, f.second, a, r, out.nv, prec), out.nv);
        if (inst_attr(a.id)) out.base_inst[a.id] = std::move(v);
        else out.attrs.push_back({a.id, std::move(v)});
    }
    const Ref ii = bg::need(p, pg, bo + 4);
    const uint64_t ib = p.pbase(ii.first) + ii.second;
    const uint32_t ntris = bg::be16(p, ib), isz = bg::be16(p, ib + 4);
    bg::be16(p, ib + 6);
    const Ref idat = bg::need(p, ii.first, ii.second + 8);
    const uint64_t bi = p.pbase(idat.first) + idat.second;
    const uint64_t s0 = std::min<uint64_t>(bi, p.d.size());
    out.tris = bg::decode_indices(p.d.data() + s0, bg::index_bytes(p, s0, isz), ntris);
    if (const ORef sk = bg::res(p, pg, bo + 0xc)) {
        try {
            out.skin = bg::decode_skin(p, sk->first, sk->second, out.nv);
            out.has_skin = true;
        } catch (const std::exception &) {
        }
    }
    for (const auto &[stbl, ifmt] : insts) {
        std::map<int, Mat> d;
        bool lm = false;
        if (ifmt) {
            const std::vector<bg::Attr> iattrs = bg::read_format(p, ifmt->first, ifmt->second);
            const std::map<int, int> iprec = bg::block_prec(p, ifmt->first, ifmt->second, iattrs);
            uint32_t k = 0;
            for (const bg::Attr &a : iattrs) {
                if (!inst_attr(a.id)) continue;
                const ORef r = stbl ? bg::res(p, stbl->first, stbl->second + 4 * k) : std::nullopt;
                k++;
                d[a.id] = to_ps4(a.id, attr_values(p, ifmt->first, ifmt->second, a, r, out.nv, iprec), out.nv);
                if (a.id == 0x13 && r) {
                    // the sky converter: a vertex-lit PS3 block still carries a placeholder lightmap-uv stream (every value
                    // an integer: atlas corners); only real lightmap uvs flag the instance
                    bool integ = false;
                    if (sky) {
                        const Mat &v13 = d[a.id];
                        integ = !v13.v.empty();
                        for (double x : v13.v) integ = integ && std::fabs(x - std::nearbyint(x)) < 1e-4;
                    }
                    if (!integ) lm = true;
                }
            }
        }
        out.inst.push_back(std::move(d));
        out.inst_lm.push_back(lm);
    }
    return out;
}

// ------------------------------------------------------------------------------------------------ fxremap
// PS4 prime-shader EFFECT: the string-table index fields (techniques, inputs, samplers, textures, cbuffer variables)
// header +0 ptr passes, +8 u64 npasses; pass 0xd0: +0 u16 x3 names, +0x10 inputs (16 B, u32 name), +0x18 ninputs,
// +0x68 nVSCbuf, +0x80 VS cbuffers, +0x98 nSamplers, +0x9c nTextures, +0xa0 nPSCbuf, +0xa8 samplers (0x3c, u32 name),
// +0xb0 textures (8 B, u16 texture name, u16 sampler name), +0xb8 PS cbuffers; cbuffer 0x30 {vars*, u32 nvars};
// cbvar 0x20 {u16 x3 names}
Bytes remap(const Bytes &data, const std::map<uint64_t, std::optional<int64_t>> &ptrs, const std::map<uint32_t, uint32_t> &mapping) {
    auto P = [&](uint64_t o) -> std::optional<int64_t> {
        auto it = ptrs.find(o);
        return it == ptrs.end() ? std::nullopt : it->second;
    };
    auto u32 = [&](int64_t o) { if (o < 0) throw Stop("struct.error: negative offset"); return rd32le(data, uint64_t(o)); };
    std::set<std::pair<int64_t, int>> out;
    const auto passes = P(0);
    const uint32_t npass = u32(8);
    if (!passes || npass == 0 || npass > 64) throw Stop("FxLayoutError: header");
    std::set<int64_t> seen_cb, seen;
    auto cbufs = [&](std::optional<int64_t> lst, uint32_t n) {
        if (n == 0) return;
        if (!lst) throw Stop("FxLayoutError: cbuffer list");
        for (uint32_t k = 0; k < n; k++) {
            const int64_t r = *lst + 0x30 * int64_t(k);
            if (seen_cb.count(r)) continue;
            seen_cb.insert(r);
            const auto vars = P(uint64_t(r));
            const uint32_t nv = u32(r + 8);
            if (nv && !vars) throw Stop("FxLayoutError: cbvars");
            for (uint32_t j = 0; j < nv; j++) {
                const int64_t v = *vars + 0x20 * int64_t(j);
                out.insert({v, 2});
                out.insert({v + 2, 2});
                out.insert({v + 4, 2});
            }
        }
    };
    for (uint32_t i = 0; i < npass; i++) {
        const int64_t p = *passes + 0xd0 * int64_t(i);
        out.insert({p, 2});
        out.insert({p + 2, 2});
        out.insert({p + 4, 2});
        const auto inp = P(uint64_t(p + 0x10));
        const uint32_t nin = u32(p + 0x18);
        if (nin && !inp) throw Stop("FxLayoutError: inputs");
        if (nin && !seen.count(*inp)) {
            seen.insert(*inp);
            for (uint32_t k = 0; k < nin; k++) out.insert({*inp + 16 * int64_t(k), 4});
        }
        cbufs(P(uint64_t(p + 0x80)), u32(p + 0x68));
        const uint32_t ns = u32(p + 0x98), nt = u32(p + 0x9c), npc = u32(p + 0xa0);
        const auto sm = P(uint64_t(p + 0xa8)), tx = P(uint64_t(p + 0xb0));
        if ((ns && !sm) || (nt && !tx)) throw Stop("FxLayoutError: samplers/textures");
        if (ns && !seen.count(*sm)) {
            seen.insert(*sm);
            for (uint32_t k = 0; k < ns; k++) out.insert({*sm + 0x3c * int64_t(k), 4});
        }
        if (nt && !seen.count(*tx)) {
            seen.insert(*tx);
            for (uint32_t k = 0; k < nt; k++) {
                out.insert({*tx + 8 * int64_t(k), 2});
                out.insert({*tx + 8 * int64_t(k) + 2, 2});
            }
        }
        cbufs(P(uint64_t(p + 0xb8)), npc);
    }
    Bytes b = data;
    for (const auto &[o, sz] : out) {
        if (o < 0 || uint64_t(o) + sz > b.size()) throw Stop("struct.error: index field past the end");
        const uint32_t v = sz == 2 ? uint32_t(b[o] | b[o + 1] << 8) : rd32le(b, uint64_t(o));
        auto m = mapping.find(v);
        if (m == mapping.end()) throw Stop(u3::fmt("FxLayoutError: index %u at %#llx outside the source string table", v, (long long)o));
        if (sz == 2) {
            if (m->second > 0xffff) throw Stop("struct.error: 'H' format requires 0 <= number <= 65535");
            b[o] = uint8_t(m->second);
            b[o + 1] = uint8_t(m->second >> 8);
        } else
            set32(b, size_t(o), m->second);
    }
    return b;
}

// ------------------------------------------------------------------------------------------------ resources
struct RTex {
    std::string path, shrt;
    Bytes desc, texels;
    std::optional<Bytes> gtex;
};
struct Resources {
    const Bundle *bundle;
    std::map<std::pair<std::string, std::string>, const MatRec *> mats;
    std::vector<RTex> tex;   // in insertion order
    std::map<std::string, size_t> tex_at;
    std::map<std::string, Bytes> gtex;
    std::map<std::string, std::vector<std::string>> dict;   // TextureDictionaries.csv: short -> row

    void add_tex(RTex t, bool replace) {
        auto it = tex_at.find(t.path);
        if (it != tex_at.end()) {
            if (replace) tex[it->second] = std::move(t);
            return;
        }
        t.shrt = short_of(t.path);
        tex_at[t.path] = tex.size();
        tex.push_back(std::move(t));
    }
    const RTex *get(const std::string &path) const {
        auto it = tex_at.find(path);
        return it == tex_at.end() ? nullptr : &tex[it->second];
    }
    const RTex *by_short(const std::string &s) const {
        for (const RTex &t : tex)
            if (t.shrt == s) return &t;
        return nullptr;
    }
};

std::vector<std::string> csv_row(const std::string &line) {   // csv.reader (no quotes in the PS4 dictionary)
    std::vector<std::string> f;
    size_t a = 0;
    for (size_t i = 0;; i++)
        if (i == line.size() || line[i] == ',') {
            f.push_back(line.substr(a, i - a));
            if (i == line.size()) break;
            a = i + 1;
        }
    return f;
}

std::string strip(const std::string &s) {
    size_t a = 0, e = s.size();
    while (a < e && py_space((unsigned char)s[a])) a++;
    while (e > a && py_space((unsigned char)s[e - 1])) e--;
    return s.substr(a, e - a);
}

std::mutex g_dict_lock;
std::map<std::string, std::shared_ptr<std::map<std::string, std::vector<std::string>>>> g_dicts;

std::shared_ptr<std::map<std::string, std::vector<std::string>>> load_dict(const fs::path &dp) {
    std::lock_guard<std::mutex> lock(g_dict_lock);
    auto &slot = g_dicts[utf8(dp)];
    if (slot) return slot;
    slot = std::make_shared<std::map<std::string, std::vector<std::string>>>();
    if (!dp.empty() && u3::ps4_exists(utf8(dp))) {
        const Bytes d = read_file(dp);
        const std::string t(d.begin(), d.end());
        size_t a = 0;
        while (a < t.size()) {
            size_t e = t.find('\n', a);
            if (e == std::string::npos) e = t.size();
            std::string line = t.substr(a, e - a);
            a = e + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            std::vector<std::string> row = csv_row(line);
            if (row.size() < 11 || row[0] == "dictionary") continue;
            for (std::string &x : row) x = strip(x);
            (*slot)[row[2]] = row;
        }
    }
    return slot;
}

// ------------------------------------------------------------------------------------------------ writer helpers
struct AutoPages {
    PakWriter &w;
    Page *cur;
    size_t size = 0x200;
    explicit AutoPages(PakWriter &w_) : w(w_), cur(&w_.page()) {}
    void room(size_t n) {
        if (size + n > PAGE_LIMIT && size > 0x200) {
            cur = &w.page();
            size = 0x200;
        }
        size += n;
    }
    std::shared_ptr<PakWItem> item(const std::string &type, const std::shared_ptr<Blob> &data, const std::string &name = "",
                                   std::optional<std::pair<size_t, size_t>> phase = std::nullopt) {
        size_t n = (data ? data->size() : 0) + 0x60 + type.size() + name.size();
        if (phase) n += phase->first;
        room((n + 15) & ~size_t(15));
        auto it = cur->item(type, data, name);
        // the Uncharted 2 import keeps the room but places the item 16-aligned only, as its earlier converter did (the U2
        // maps were tested with that)
        if (phase && !g_u2) it->phase = phase;
        return it;
    }
};

std::shared_ptr<Blob> blob(const char *name) { return std::make_shared<Blob>(name); }

struct TexE {
    std::string full, path;
    uint32_t hash = 0, fmt = 0;
    std::shared_ptr<PakWItem> desc, name;
    std::optional<Bytes> gtex;
};
using TexP = std::shared_ptr<TexE>;

struct Uni {   // uniform-stream sharing between the two passes
    bool collecting = false;
    std::map<std::pair<int, Bytes>, size_t> collect, plan;
    std::map<std::pair<int, Bytes>, std::shared_ptr<Blob>> bufs;
    std::set<std::pair<int, Bytes>> seen;
};

struct BytesHash {
    size_t operator()(const Bytes &b) const {
        uint64_t h = 1469598103934665603ull;
        for (uint8_t c : b) h = (h ^ c) * 1099511628211ull;
        return size_t(h);
    }
};

// ------------------------------------------------------------------------------------------------ the converter
struct Submesh {
    std::string name, mat, ps3mat;
    size_t nv = 0, ni = 0, ns = 0, ns2 = 0;
    std::shared_ptr<Blob> st, st2, ib;
    uint32_t flags = 0, njoints = 0;
    bool skin = false;
    uint64_t skin_tot = 0;
    std::shared_ptr<Blob> sk_c, sk_o, sk_j, sk_w;
    std::vector<uint32_t> chunk;
    std::vector<int> iorder;
    bool has_infl = false;
    std::vector<uint16_t> counts, joints;
    std::vector<float> wts;
    Mat pos;
    std::vector<uint32_t> tri;   // the index list as written
};
struct ProtoW {
    std::string name;
    std::vector<size_t> subs;
    uint32_t hw0 = 0, hw14 = 0, cb3 = 0;
    bool skinned = false;
    std::optional<std::pair<uint32_t, uint32_t>> fade;
    size_t off = 0;
};
struct InstSub {
    size_t sub;
    std::shared_ptr<Blob> st;
    size_t n = 0;
    double mn[3] = {}, mx[3] = {};
    uint32_t flags = 0, flags2 = 0;
};
struct InstW {
    std::string proto;
    uint32_t id = 0, x8 = 0, nj = 0;
    std::vector<InstSub> subs;
    double M[16] = {};
    double mn[3] = {}, mx[3] = {};
    std::shared_ptr<Blob> jm;
    size_t off = 0;
};
struct MatW {
    std::string name, pak;
    MatRec rec;
    struct B {
        std::string param, shrt, full;
        TexP e;
    };
    std::vector<B> binds;
};

// the sky converter's extra texture roles for names tex_role_final calls 'color': '-height', '-blend<n>', '-inc'
std::optional<std::string> xrole(const std::string &shrt) {
    std::string b = shrt;
    for (char &c : b) c = char(std::tolower((unsigned char)c));
    b = b.substr(b.rfind('/') == std::string::npos ? 0 : b.rfind('/') + 1);
    static const std::regex COL(R"(-(color|diffuse|col)\.[a-z]+$)"), HEIGHT(R"(-height(?=[-._]))"), BLENDN(R"(-blend\d+(?=[-._]))"),
        INC(R"(-(inc|incan|incand)(?=[-._]))");
    if (std::regex_search(b, COL)) return std::nullopt;
    if (std::regex_search(b, HEIGHT)) return std::string("height");
    if (std::regex_search(b, BLENDN)) return std::string("blend");
    if (std::regex_search(b, INC)) return std::string("inc");
    return std::nullopt;
}

// invert a BC1 texel blob value-wise (v -> 1 - v), block by block: 4-colour blocks exactly (endpoints NOT and swapped,
// indices XOR 1), 3-colour blocks re-fitted as a 4-colour block (transparent black has no inverse: white)
Bytes bc1_invert(const Bytes &blob) {
    Bytes out = blob;
    auto d565 = [](uint32_t c, int p[3]) {
        p[0] = int((c >> 11) & 31) * 255 / 31;
        p[1] = int((c >> 5) & 63) * 255 / 63;
        p[2] = int(c & 31) * 255 / 31;
    };
    auto e565 = [](const int c[3]) { return uint32_t(((c[0] * 31 + 127) / 255) << 11 | ((c[1] * 63 + 127) / 255) << 5 | ((c[2] * 31 + 127) / 255)); };
    for (size_t o = 0; o + 8 <= blob.size(); o += 8) {
        const uint32_t c0 = blob[o] | blob[o + 1] << 8, c1 = blob[o + 2] | blob[o + 3] << 8, ix = rd32le(blob, o + 4);
        uint32_t n0, n1, ni;
        if (c0 > c1) {
            n0 = c1 ^ 0xffff;
            n1 = c0 ^ 0xffff;
            ni = ix ^ 0x55555555u;
        } else {
            int pal[4][3];
            d565(c0, pal[0]);
            d565(c1, pal[1]);
            for (int j = 0; j < 3; j++) {
                pal[2][j] = (pal[0][j] + pal[1][j]) / 2;
                pal[3][j] = 0;
            }
            int px[16][3], lo[3] = {255, 255, 255}, hi[3] = {0, 0, 0};
            for (int k = 0; k < 16; k++)
                for (int j = 0; j < 3; j++) {
                    px[k][j] = 255 - pal[(ix >> (2 * k)) & 3][j];
                    lo[j] = std::min(lo[j], px[k][j]);
                    hi[j] = std::max(hi[j], px[k][j]);
                }
            n0 = e565(hi);
            n1 = e565(lo);
            ni = 0;
            if (n0 != n1) {
                if (n0 < n1) std::swap(n0, n1);
                int q[4][3];
                d565(n0, q[0]);
                d565(n1, q[1]);
                for (int j = 0; j < 3; j++) {
                    q[2][j] = (2 * q[0][j] + q[1][j]) / 3;
                    q[3][j] = (q[0][j] + 2 * q[1][j]) / 3;
                }
                for (int k = 0; k < 16; k++) {
                    int best = 0, bd = 0;
                    for (int i = 0; i < 4; i++) {
                        int d = 0;
                        for (int j = 0; j < 3; j++) d += (px[k][j] - q[i][j]) * (px[k][j] - q[i][j]);
                        if (i == 0 || d < bd) { bd = d; best = i; }
                    }
                    ni |= uint32_t(best) << (2 * k);
                }
            }
        }
        out[o] = uint8_t(n0);
        out[o + 1] = uint8_t(n0 >> 8);
        out[o + 2] = uint8_t(n1);
        out[o + 3] = uint8_t(n1 >> 8);
        set32(out, o + 4, ni);
    }
    return out;
}

// ---- look rules of single levels and submeshes (formerly the fix-up steps facility-collapse and map-colors) -----------
//
// Facility (facility-multi): its Prototype360 is a coarse low-poly shell of the building, meant to be seen from far away;
// drawn up close it put a wall across the walk-through doorway. Every triangle of that prototype that spans more than 6 m
// is written degenerate (its first corner three times: same layout, nothing drawn), and so is the remaining box of
// Submesh1 (x -32.2..-28.4, y 0.2..4.9, z -14.2..-10.25). Positions are the prototype-local float32 ones the pak holds.
void collapse_far_shell(const std::string &stage, size_t proto, uint32_t chunk, const Mat &pos, Bytes &idx) {
    if (stage != "facility-multi" || proto != 360) return;
    const bool sub1 = chunk == 1;
    auto at = [&](size_t k) { return uint32_t(idx[2 * k] | idx[2 * k + 1] << 8); };
    for (size_t k = 0; k + 2 < idx.size() / 2; k += 3) {
        const uint32_t x[3] = {at(k), at(k + 1), at(k + 2)};
        if (x[0] == x[1] && x[1] == x[2]) continue;
        double v[3][3];
        for (int t = 0; t < 3; t++)
            for (int c = 0; c < 3; c++) v[t][c] = double(float(pos.at(x[t], size_t(c))));
        double ext = -1e300;
        for (int c = 0; c < 3; c++) ext = std::max(ext, std::max({v[0][c], v[1][c], v[2][c]}) - std::min({v[0][c], v[1][c], v[2][c]}));
        bool inbox = sub1;
        for (int t = 0; t < 3; t++)
            inbox = inbox && -32.2 <= v[t][0] && v[t][0] <= -28.4 && -14.2 <= v[t][2] && v[t][2] <= -10.25 && 0.2 <= v[t][1] && v[t][1] <= 4.9;
        if (ext > 6 || inbox)
            for (size_t q = 1; q < 3; q++) idx[2 * (k + q)] = uint8_t(x[0]), idx[2 * (k + q) + 1] = uint8_t(x[0] >> 8);
    }
}

// The pass-exclusion word (+0x24) of a shadow-only blocker submesh: bit 0x1 leaves it out of the rain / snow occluder
// depth map, bit 0x100 out of the surface-reflection pass. Retail's own blockers by material: the general blocker
// boxes (general/shadowblocker, -double) keep both passes (0), so a roof box still keeps snow and rain off the ground
// under it (Facility's hangar); canopy shadows only leave the reflection pass (0x100); the library blockers, the
// layout-texture ones and ik-only blockers leave both (0x101). 'pml' is the PS3 material name in lower case
uint32_t blocker_pass_flags(uint32_t shadow_only, const std::string &pml) {
    if (!shadow_only) return 0;
    if (shadow_only != 0x10000) return 0x101;   // ik-only
    if (pml.compare(0, 21, "general/shadowblocker") == 0) return 0;
    if (has(pml, "canopy-shadow")) return 0x100;
    return 0x101;
}

// An instance submesh merges up to MAX_BLOCKS PS3 blocks and gets the "own lightmap UVs" flag (0x100) when any of them
// has lightmap UVs. A triangle whose three corners all have zero lightmap UVs (the half-float components' maximum is 0)
// then samples lightmap texel (0, 0) instead of its vertex light: Airstrip's black floor. Such a submesh keeps vertex
// light (the few lightmapped triangles in it lose their lightmap detail). 'tri' is the prototype submesh's index list,
// 'lm' the instance's lightmap-uv stream (slot 5, half2); one shorter than the prototype's vertices is left alone.
bool zero_lightmap_triangle(const std::vector<uint32_t> &tri, size_t nv, const Bytes &lm) {
    const size_t rows = lm.size() / 4;
    if (rows < nv) return false;
    auto zero = [&](uint32_t v) {
        bool nan = false;
        double mx = -INFINITY;
        for (size_t c = 0; c < 2; c++) {
            const uint32_t h = uint32_t(lm.at(4 * size_t(v) + 2 * c) | lm.at(4 * size_t(v) + 2 * c + 1) << 8);
            const int e = int(h >> 10 & 31), m = int(h & 1023);
            double x = e == 0 ? std::ldexp(m, -24) : e == 31 ? (m ? NAN : INFINITY) : std::ldexp(m + 1024, e - 25);
            if (h & 0x8000) x = -x;
            nan = nan || std::isnan(x);
            mx = std::max(mx, x);
        }
        return !nan && mx == 0;
    };
    for (size_t k = 0; k + 2 < tri.size(); k += 3)
        if (zero(tri[k]) && zero(tri[k + 1]) && zero(tri[k + 2])) return true;
    return false;
}
// U3: a PS3 material that multiplies its diffuse colour by a '-detail' grime map and by one layer's tint and brightness
// (colour * g_colorTint<d> * g_colorBrightness<d> * detail, d one of the colour layers 1..3: Fort co-op's walls,
// brightness 2 on a dark erosion map; Ruins' customs floor tiles, 0.4), on a template that binds the detail to a mask
// layer but has no tint for layer d: the factor is lost (Fort's walls drew at half their PS3 brightness). The template's colour layers blend linearly, so the factor moves onto each colour layer's
// own tint and brightness (the same product). Only when layer d is no colour layer of the template and every colour
// layer has a tint; 'params' are the template's parameter names. paramfix keeps those colour-layer values.
struct GrimeTint {
    int d = 0;                 // the PS3 layer whose tint / brightness moves (0: the rule does not apply)
    double b = 1, t[3] = {1, 1, 1};
    std::vector<int> layers;   // the template's colour layers that take it
};
GrimeTint grime_tint(const PlanMat &e, const std::vector<std::string> &params) {
    GrimeTint g;
    if (g_u2 || e.exact) return g;
    auto has_param = [&](const std::string &x) { return std::find(params.begin(), params.end(), x) != params.end(); };
    auto bound = [&](const std::string &x) {
        return std::any_of(e.binds.begin(), e.binds.end(), [&](const auto &b) { return b.first == x; });
    };
    // the PS3 material has a grime map and the template a '-detail' mask slot (the PS3 map is bound there)
    bool detail = false;
    for (const auto &[pn, tx] : e.binds)
        detail = detail || (starts_with(pn, "g_tNdFetchMask") && tex_role_final(tx) == std::optional<std::string>("detail"));
    if (!detail || std::find(e.roles.begin(), e.roles.end(), "detail") == e.roles.end()) return g;
    for (int d = 1; d <= 3; d++) {   // (layers 4..6 are the specular colour layers)
        const std::string ds = std::to_string(d);
        const std::vector<double> *b3 = bg::param(e.ps3params, "g_colorBrightness" + ds), *t3 = bg::param(e.ps3params, "g_colorTint" + ds);
        if ((!b3 && !t3) || has_param("g_colorBrightness" + ds) || has_param("g_colorTint" + ds) || bound("g_tNdFetchColor" + ds + "Map")) continue;
        if (g.d) return GrimeTint();   // two such layers: unclear which one the detail belongs to
        g.d = d;
        if (b3 && !b3->empty()) g.b = (*b3)[0];
        if (t3)
            for (size_t j = 0; j < 3 && j < t3->size(); j++) g.t[j] = (*t3)[j];
    }
    if (!g.d || (g.b == 1 && g.t[0] == 1 && g.t[1] == 1 && g.t[2] == 1)) return GrimeTint();
    for (int c = 1; c <= 3; c++) {
        const std::string cs = std::to_string(c);
        if (!bound("g_tNdFetchColor" + cs + "Map")) continue;
        if (!has_param("g_colorBrightness" + cs) || !has_param("g_colorTint" + cs)) return GrimeTint();
        g.layers.push_back(c);
    }
    if (g.layers.empty()) return GrimeTint();
    return g;
}

// Fort (fort-multi, fort-multi-stage): PS3's fragment program for ground/stone-steps draws the stone layer where the
// converted material draws the grass one, so the two colour and the two normal bindings trade places (each colour keeps
// its normal map). Applies to the level's only material of that name while Colour2 is not yet the stone colour.
struct BindW {   // one material binding as written: string pool offsets of its parameter, short and full texture path
    std::string param;
    int64_t name, shrt, full;
    std::string fullp;
};
void swap_stone_step_layers(const std::string &stage, const std::string &mat, bool unique, std::vector<BindW> &bw) {
    if ((stage != "fort-multi" && stage != "fort-multi-stage") || !unique || !ends_with(mat.substr(0, mat.find(',')), "ground/stone-steps:default")) return;
    auto find = [&](const char *p) -> BindW * {
        for (BindW &b : bw)
            if (b.param == p) return &b;
        return nullptr;
    };
    BindW *c1 = find("g_tNdFetchColor1Map"), *c2 = find("g_tNdFetchColor2Map"), *n1 = find("g_tNdFetchNormal1Map"), *n2 = find("g_tNdFetchNormal2Map");
    if (!c1 || !c2 || !n1 || !n2 || has(c2->fullp, "stone-step-color")) return;
    for (auto [x, y] : {std::make_pair(c1, c2), std::make_pair(n1, n2)}) {
        std::swap(x->shrt, y->shrt);
        std::swap(x->full, y->full);
        std::swap(x->fullp, y->fullp);
    }
}
// ---- end of the level and submesh look rules ------------------------------------------------------------------------

std::shared_ptr<Blob> convert_light_table(const Pak &p, AutoPages &P, const std::function<std::optional<std::vector<std::string>>(const std::vector<uint32_t> &)> &gobo,
                                          std::shared_ptr<PakWItem> &item, bool tunnel_probes = false, size_t *approx = nullptr,
                                          const std::string &stage = "");
std::shared_ptr<Blob> water_blob(const Pak &p, const std::function<std::string(const std::string &)> &matkey);

// CAMERA_TABLE_1: {name, 13 words, 0} per camera, then the names, each 16-aligned; nothing when the PS3 level has none
std::shared_ptr<Blob> camera_blob(const Pak &p) {
    const auto its = p.items_of("CAMERA_TABLE_1");
    const uint32_t n = its.empty() ? 0 : p.pu32(its[0].page, its[0].data_off());
    if (!n) return nullptr;
    auto o = blob("cameras");
    o->u32(n).u32(PAD32).ptr(o, 0x10);
    const Ref cams = bg::need(p, its[0].page, its[0].data_off() + 4);
    auto align16 = [](uint64_t v) { return (v + 15) / 16 * 16; };
    uint64_t at = align16(0x10 + 0x48ull * n);
    std::vector<std::string> names;
    for (uint32_t k = 0; k < n; k++) {
        const uint64_t c = cams.second + 0x3cull * k;
        const Ref s = bg::need(p, cams.first, c);
        names.push_back(p.pstr(s.first, s.second));
        o->ptr(o, int64_t(at));
        for (uint32_t j = 1; j < 14; j++) o->u32(p.pu32(cams.first, c + 4 * j));
        o->u32(PAD32).u64(0);
        at = align16(at + names.back().size() + 1);
    }
    for (const std::string &s : names) {
        while (o->size() % 16) o->u32(PAD32);
        o->cstr(s);
        o->raw(Bytes(align16(o->size()) - o->size(), 0));
    }
    return o;
}
// ATTACHED_FG_MAPPING: the background pieces that follow a movable object (Graveyard's boats and buoys). PS3: the count,
// a pointer to one 4x4 matrix per piece, then {instance, 0, object id, joint id} each. PS4 names the instance by its
// place in the instance list and has the matrices right behind the entries.
std::shared_ptr<Blob> attached_blob(const Pak &p, const std::map<Ref, uint32_t> &inst_index) {
    auto o = blob("afm");
    const auto its = p.items_of("ATTACHED_FG_MAPPING");
    const uint32_t pg = its.empty() ? 0 : its[0].page;
    const uint64_t b = its.empty() ? 0 : its[0].data_off();
    const uint32_t n = its.empty() ? 0 : p.pu32(pg, b);
    if (!n) {
        o->u32(0).u32(PAD32).u64(0).u64(0);
        return o;
    }
    const uint64_t mats = (0x18 + 0x18ull * n + 15) / 16 * 16;
    o->u32(n).u32(PAD32).ptr(o, int64_t(mats)).u64(0);
    for (uint32_t k = 0; k < n; k++) {
        const uint64_t e = b + 0x10 + 0x10ull * k;
        o->u64(0).u32(inst_index.at(bg::need(p, pg, e))).u32(p.pu32(pg, e + 8)).u32(p.pu32(pg, e + 12)).u32(PAD32);
    }
    while (o->size() < mats) o->u32(PAD32);
    const Ref m = bg::need(p, pg, b + 4);
    for (uint32_t k = 0; k < 16 * n; k++) o->u32(p.pu32(m.first, m.second + 4ull * k));
    return o;
}

Bytes convert_once(const Pak &p, const std::string &stage, const Plan &plan, const Bundle &bundle, const Options &opt, Uni &U, bool build,
                   std::map<std::string, std::set<std::string>> *uv_kept = nullptr) {
    auto approx = [&] {   // counted in the writing pass (each pass has its own report)
        if (build && opt.approx) ++*opt.approx;
    };
    Resources R;
    R.bundle = &bundle;
    // the records by (pak, key) in first-seen order, the last record of a key winning (a dict)
    std::vector<std::pair<std::pair<std::string, std::string>, const MatRec *>> mats_order;
    for (const auto &[k, r] : bundle.mats) {
        R.mats[k] = &r;
        auto it = std::find_if(mats_order.begin(), mats_order.end(), [&](const auto &x) { return x.first == k; });
        if (it == mats_order.end()) mats_order.push_back({k, &r});
        else it->second = &r;
    }
    for (const BundleTex &t : bundle.tex) R.add_tex({t.path, "", t.desc, t.texels, t.gtex}, true);
    // material lightmap slots of unlit props fall back to the retail default-lightmap0/1: always carry the two copies
    if (opt.default_lightmaps)
        for (const BundleTex &t : *opt.default_lightmaps) R.add_tex({t.path, "", t.desc, t.texels, std::nullopt}, false);
    for (const auto &[k, r] : mats_order)
        for (const auto &[full, e] : r->textures)
            if (e.has_desc) R.add_tex({e.path, "", e.desc, e.texels, e.gtex}, false);
    for (const auto &[k, r] : mats_order)
        for (const auto &[full, e] : r->textures)
            if (e.gtex && !e.gtex->empty()) R.gtex[full] = *e.gtex;
    if (opt.sky && !plan.mats.empty()) {
        // the sky converter: the GEOMETRY_1 texture entry of a shared retail texture comes from the donors this level's
        // plan uses (first in plan order), then any donor except the engine default textures (those fall back to the
        // neutral entry unless a used donor binds them)
        std::vector<std::pair<std::string, std::string>> used;
        for (const auto &[n, e] : plan.mats) {
            const std::pair<std::string, std::string> k{e.pak, e.key};
            if (R.mats.count(k) && std::find(used.begin(), used.end(), k) == used.end()) used.push_back(k);
        }
        std::map<std::string, Bytes> pinned;
        for (const auto &k : used)
            for (const auto &[full, e] : R.mats.at(k)->textures)
                if (e.gtex && !e.gtex->empty() && !pinned.count(full)) pinned[full] = *e.gtex;
        for (const auto &[full, g] : R.gtex)
            if (!pinned.count(full) && full.find("/textures/default/") == std::string::npos) pinned[full] = g;
        R.gtex = pinned;
    }
    const auto dict = load_dict(opt.texdict);

    const std::vector<bg::Proto> C = bg::wall_collection(p);
    std::vector<bg::Material3> mats3;
    std::vector<bg::Texture3> texs3;
    bg::read_materials(p, mats3, texs3);
    std::map<std::string, const bg::Material3 *> m3;
    for (const bg::Material3 &m : mats3) m3[m.name] = &m;

    const std::vector<PakTexture> ps3_textures = p.textures();
    // PS3 textures by short path (the first of a short wins)
    std::vector<std::pair<std::string, PakTexture>> ps3tex;
    std::map<std::string, size_t> ps3tex_at;
    for (const PakTexture &t : ps3_textures) {
        const std::string s = short_of(t.path);
        if (!ps3tex_at.count(s)) {
            ps3tex_at[s] = ps3tex.size();
            ps3tex.push_back({s, t});
        }
    }
    auto ps3tex_get = [&](const std::string &s) -> const PakTexture * {
        auto it = ps3tex_at.find(s);
        return it == ps3tex_at.end() ? nullptr : &ps3tex[it->second].second;
    };

    PakWriter w;
    AutoPages P(w);
    auto strs = blob("strings");
    std::map<std::string, size_t> spool;
    auto S = [&](const std::string &s) -> int64_t {
        auto it = spool.find(s);
        if (it == spool.end()) it = spool.emplace(s, strs->cstr(bg::utf8_of(s))).first;
        return int64_t(it->second);
    };
    auto raw = [&](const Bytes &data, const std::string &name = "") {
        auto b = blob("raw");
        b->raw(data);
        return P.item("RAW_DATA", b, name)->data;
    };

    // ---------------- textures
    Bytes vram;
    std::map<std::string, TexP> tex_entries;
    std::vector<TexP> tex_order;
    auto add_texture_desc = [&](const std::string &path_ndb, const Bytes &descraw, const Bytes &texels, const std::optional<Bytes> &gtex) -> TexP {
        const std::string full = ends_with(path_ndb, ".ndb") ? path_ndb.substr(0, path_ndb.size() - 4) : path_ndb;
        if (auto it = tex_entries.find(full); it != tex_entries.end()) return it->second;
        while (vram.size() % 0x100) vram.push_back(0);
        const uint64_t voff = vram.size();
        vram.insert(vram.end(), texels.begin(), texels.end());
        Bytes d(descraw.begin(), descraw.begin() + std::ptrdiff_t(std::min<size_t>(0x38, descraw.size())));
        if (d.size() < 0x14) throw Stop("struct.error: pack_into requires a buffer of at least 20 bytes");
        set64(d, 0, 0);
        set64(d, 8, voff);
        set32(d, 0x10, uint32_t(texels.size()));
        auto db = blob("vramdesc");
        db->raw(d);
        db->ptr(db, 0x40);
        db->cstr(bg::utf8_of(path_ndb));
        auto nb = blob("texname");
        nb->cstr(bg::utf8_of(after_prefix(path_ndb)));   // retail: short path incl. '/<HASH>.ndb', sid(name) == hash
        auto e = std::make_shared<TexE>();
        e->name = P.item("RAW_DATA", nb);
        e->desc = P.item("VRAM_DESC", db);
        e->full = full;
        e->path = path_ndb;
        e->hash = rd32le(d, 0x14);
        e->fmt = rd32le(d, 0x1c);
        if (gtex && !gtex->empty()) e->gtex = gtex;
        tex_entries[full] = e;
        tex_order.push_back(e);
        return e;
    };
    auto desc_bytes = [](uint32_t hsh, uint32_t type, uint32_t fmt4, uint32_t w20, uint32_t mips, uint32_t wd, uint32_t ht, uint32_t flag) {
        Bytes d;
        put64(d, 0);
        put64(d, 0);
        put32(d, 0);
        put32(d, hsh);
        put32(d, type);
        put32(d, fmt4);
        put32(d, w20);
        put32(d, mips);
        put32(d, wd);
        put32(d, ht);
        put32(d, 0);
        put32(d, flag);
        return d;
    };
    auto gtex_bytes = [](uint32_t hsh, uint32_t w4, uint32_t cls) {
        Bytes g;
        put32(g, hsh);
        put32(g, w4);
        put32(g, 0x101);
        put32(g, 0xffffffffu);
        put32(g, 0);
        put32(g, cls);
        put64(g, 0);
        return g;
    };
    auto convert_ps3_cubemap = [&](const PakTexture &t, const Bytes &texels, std::string kind, int bpb, const std::string &path_ndb, uint32_t flag) -> TexP {
        std::optional<Bytes> out;
        if (kind == "A8R8G8B8") {
            out = cube_texels_argb(t, texels, t.gcmRemapCtl & 0xffff, opt.sky);
            kind = "DXT5";
        } else
            out = cube_texels(t, texels, bpb);
        if (!out) {
            approx();   // a cube map with short PS3 data: skipped
            return nullptr;
        }
        const uint32_t fmt4 = kind == "DXT1" ? 0x48 : kind == "DXT5" ? 0x4e : 0x4b;
        const uint32_t hsh = sidu(after_prefix(path_ndb));
        const Bytes d = desc_bytes(hsh, 2, fmt4, 0x060f0000, t.mips, t.width, t.height, flag);
        return add_texture_desc(path_ndb, d, *out, gtex_bytes(hsh, 0x100, fmt4 == 0x48 ? 4 : 5));
    };
    // U3: a PS3 '-detail' (grime / streak) map is stored as the PS3 programs read it: sRGB when one of them decodes it on
    // the read (gamma bits 20-22 of its texture reference: 74 of Ruins' 75 reads, 79 of Museum's 81), linear when every
    // read is without decode. File names say nothing about it: the spec maps are mostly read linear (Facility 64 of 64)
    std::optional<std::set<std::string>> detail_lin;   // file names ('x-detail.tga') read linear only
    auto linear_detail = [&](const std::string &shrt) {
        if (!detail_lin) {
            detail_lin.emplace();
            fp::Ps3Programs P3(p);
            fp::texture_coords(P3, "");   // builds the reference table of every material
            std::map<std::string, bool> gam;
            if (P3.table)
                for (const auto &[nm, t] : *P3.table)
                    for (const auto &r : t.second) gam[r.shrt] = gam[r.shrt] || ((r.fl[2] >> 20) & 7) != 0;
            for (const auto &[s, g] : gam)
                if (!g) detail_lin->insert(s);
        }
        return detail_lin->count(shrt.substr(shrt.rfind('/') == std::string::npos ? 0 : shrt.rfind('/') + 1)) != 0;
    };
    // U3: a PS3 texture is sRGB exactly when the PS3 programs read it with gamma (its references' gamma bits), as retail
    // stores the textures of its PS3 twins (427 levels, per texture: colour maps read with gamma 3160 sRGB / 7 linear,
    // the level colour maps read raw linear (the sRGB ones are HUD icons); spec maps with gamma 127 / 1, raw 668 linear /
    // 1; blend maps raw 484 linear). The role from the file name guessed wrong on ~50 bindings of the problem maps:
    // Museum's wall stone (read raw) came out 2.4 x darker in the mid tones, Oasis' spec maps (read with gamma) brighter.
    // A texture read both ways keeps the role rule
    std::optional<fp::Ps3Programs> gam_progs;
    auto ps3_gamma = [&](const std::string &shrt) -> std::optional<bool> {
        if (!g_u2 && !opt.fixes) return std::nullopt;
        if (!gam_progs) gam_progs.emplace(p);
        const int g = fp::texture_gamma(*gam_progs, shrt);
        return g < 0 ? std::nullopt : std::optional<bool>(g == 1);
    };
    auto convert_ps3_texture = [&](const PakTexture &t, const std::string &path_ndb, const std::string &shrt, uint32_t flag,
                                   std::optional<bool> srgb, bool invert = false) -> TexP {
        const auto fmt3 = tc::ps3_format(t);
        if (!fmt3) return nullptr;
        std::string kind = fmt3->kind;
        int bpb = fmt3->bpb;
        const bool comp = fmt3->compressed;
        Bytes texels = p.vram_bytes(t.vramOffset, t.vramSize);
        uint32_t w_ = t.width, h_ = t.height, mips_ = t.mips;
        if (t.type == 2 && (comp || kind == "A8R8G8B8")) return convert_ps3_cubemap(t, texels, kind, bpb, path_ndb, flag);
        if (!comp) {
            // uncompressed swizzled A8R8G8B8 (sky colour maps, cloud / moon masks): kept uncompressed as PS4 B8G8R8A8, as
            // retail keeps the same PS3 maps (sky-coop-airport-no-stars-color, sky-des-multi-color, sky-london-clouds-mask,
            // the highrise moon maps): every PS3 mip deswizzled and remapped, no lossy re-encode. A map whose alpha is 0 in
            // every texel was cooked from a source without alpha: alpha 255, as retail's cook of the same sources (every
            // retail sky colour map is opaque; sky-des-multi-color: PS3 alpha 0, PS4 alpha 255)
            if (kind != "A8R8G8B8" || (w_ & (w_ - 1)) || (h_ & (h_ - 1))) return nullptr;
            const uint32_t rm = t.gcmRemapCtl & 0xffff;
            std::vector<tc::Img> lv;
            uint64_t o = 0;
            for (auto [mw, mh] : tc::mip_dims(w_, h_, std::max(1u, mips_))) {
                const uint64_t n = uint64_t(mw) * mh * 4;
                if (o + n > texels.size()) break;   // short PS3 data: the mips it has
                lv.push_back(tc::ps3_deswizzle_argb8(Bytes(texels.begin() + std::ptrdiff_t(o), texels.begin() + std::ptrdiff_t(o + n)), mw, mh, rm ? rm : 0xaae4));
                o += n;
            }
            if (lv.empty()) return nullptr;
            bool no_alpha = true;
            for (size_t i = 3; i < lv[0].px.size() && no_alpha; i += 4) no_alpha = lv[0].px[i] == 0;
            Bytes tiled8;
            for (const tc::Img &m : lv) {
                Bytes bgra(m.px.size());
                for (size_t i = 0; i < m.px.size(); i += 4) {
                    bgra[i] = m.px[i + 2];
                    bgra[i + 1] = m.px[i + 1];
                    bgra[i + 2] = m.px[i];
                    bgra[i + 3] = no_alpha ? 255 : m.px[i + 3];
                }
                const Bytes tl = tc::tile_mip(bgra.data(), bgra.size(), m.w, m.h, 4);
                tiled8.insert(tiled8.end(), tl.begin(), tl.end());
            }
            std::string role8 = tex_role_final(shrt).value_or("color");
            if ((opt.sky || opt.fixes) && role8 == "color") {
                const auto xr = xrole(shrt);
                if (xr == "height" || xr == "inc" || xr == "blend") role8 = "mask";
            }
            const std::optional<bool> g8 = role8 == "normal" ? std::nullopt : ps3_gamma(shrt);
            const bool sr8 = srgb ? *srgb : g8 ? *g8 : (role8 == "color" || (role8 == "detail" && !g_u2 && (!opt.fixes || !linear_detail(shrt))));   // spec & U2 detail: linear (below)
            const uint32_t fmt8 = sr8 ? 0x5b : 0x57;   // B8G8R8A8_UNORM_SRGB / _UNORM
            const uint32_t hsh = sidu(after_prefix(path_ndb));
            const Bytes d = desc_bytes(hsh, 1, fmt8, sr8 ? 0x010f0000 : 0x01000000, uint32_t(lv.size()), w_, h_, flag);
            return add_texture_desc(path_ndb, d, tiled8, gtex_bytes(hsh, starts_with(shrt, "lightmaps/") ? 0x1000 : 0x400, 1));   // class 1 = uncompressed (retail)
        }
        const uint32_t rm_ = t.gcmRemapCtl & 0xffff;
        if (comp && rm_ != 0xaae4 && (kind == "DXT5" || kind == "DXT3")) {
            // a non-identity GCM remap (0xaae1 = R<->A on PS3 normal maps): decode every mip, remap, re-encode BC3
            Bytes out;
            uint64_t o = 0;
            for (auto [mw, mh] : tc::mip_dims(w_, h_, mips_)) {
                const uint64_t n_ = tc::ps3_linear_size(mw, mh, 1, bpb);
                const uint64_t s = std::min<uint64_t>(o, texels.size()), e = std::min<uint64_t>(o + n_, texels.size());
                tc::Img img = tc::decode(Bytes(texels.begin() + std::ptrdiff_t(s), texels.begin() + std::ptrdiff_t(std::max(s, e))), mw, mh, kind);
                o += n_;
                for (size_t i = 0; i < size_t(mw) * mh; i++) {
                    uint8_t *px = &img.px[i * 4];
                    const uint8_t argb[4] = {px[3], px[0], px[1], px[2]};
                    if (opt.sky) tc::sky::gcm_remap(argb, rm_, px);
                    else tc::gcm_remap(argb, rm_, px);
                }
                const Bytes e2 = opt.sky ? tc::sky::encode_bc3(img) : tc::encode_bc3(img);
                out.insert(out.end(), e2.begin(), e2.end());
            }
            texels = out;
            kind = "DXT5";
            bpb = 16;
            approx();   // the PS3 remap applied (BC3 re-encode)
        }
        std::string role = tex_role_final(shrt).value_or("color");
        if ((opt.sky || opt.fixes) && role == "color") {   // retail keeps '-height' / '-inc' maps BC1 UNORM (linear)
            const auto xr = xrole(shrt);
            if (xr == "height" || xr == "inc" || xr == "blend") role = "mask";
        }
        // Specular maps (and U2 '-detail' multiply maps: 293 of 296 retail U2 '-detail', 383 of 385 '-spec-mask') are
        // linear, as retail PS4 keeps them: read as sRGB a detail mid-grey 138/255 * 2 gave 0.52x instead of 1.08x (darkening
        // Flooded Ruins' central fountain statue and stone surfaces by half), and specular masks lost half their strength.
        const bool spec_linear = (g_u2 && (role == "spec" || role == "detail")) ||
                                 (!g_u2 && (role == "spec" || (role == "detail" && opt.fixes && linear_detail(shrt))));
        const std::optional<bool> g4 = role == "normal" ? std::nullopt : ps3_gamma(shrt);
        const bool sr = srgb ? *srgb : g4 ? *g4 : ((role == "color" || role == "spec" || role == "detail") && !spec_linear);
        uint32_t fmt4;
        if (kind == "DXT1") fmt4 = sr ? 0x48 : 0x47;
        else if (kind == "DXT5") fmt4 = sr ? 0x4e : 0x4d;
        else if (kind == "DXT3") fmt4 = sr ? 0x4b : 0x4a;
        else throw Stop("KeyError: " + kind);
        const uint32_t hsh = sidu(after_prefix(path_ndb));
        const Bytes d = desc_bytes(hsh, 1, fmt4, sr ? 0x010f0000 : 0x01000000, mips_, w_, h_, flag);
        const uint32_t cls = (fmt4 == 0x47 || fmt4 == 0x48) ? 4 : 5;
        // A missing resident donor can still have its exact colour or mask in the PS4 streaming dictionary.
        // Keep this material's sampler, geometry entry and mip budget, and preserve authored transforms.
        std::optional<Bytes> retail;
        if (!g_u2 && opt.fixes && t.type == 1 && !invert && !srgb.has_value() && (kind == "DXT1" || rm_ == 0xaae4))
            retail = dict_mips(opt.pak_dir, path_ndb, fmt4, w_, h_, mips_);
        Bytes tiled = retail ? std::move(*retail) : tc::ps3_to_ps4_texels(texels, w_, h_, mips_, bpb);
        if (invert) {   // the sky converter: a blend map of the opposite polarity (BC1 only)
            if (kind != "DXT1") return nullptr;
            tiled = bc1_invert(tiled);
        }
        return add_texture_desc(path_ndb, d, tiled, gtex_bytes(hsh, starts_with(shrt, "lightmaps/") ? 0x1000 : 0x400, cls));
    };
    auto cap_raw_texture = [&](const Bytes &desc, const Bytes &texels, Bytes &d_out, Bytes &t_out) {
        d_out = desc;
        t_out = texels;
        const uint64_t cap = 4u << 20;
        const uint32_t fmt = rd32le(desc, 0x1c), typ = rd32le(desc, 0x18);
        if (!(fmt == 0x1c || fmt == 0x1d || fmt == 0x57 || fmt == 0x5b) || typ != 1 || texels.size() <= cap) return;
        const uint32_t mips = rd32le(desc, 0x24), w = rd32le(desc, 0x28), h = rd32le(desc, 0x2c);
        uint64_t cut = 0;
        uint32_t n = 0;
        while (texels.size() - cut > cap && mips - n > 1) {
            const uint64_t mw = std::max(1u, n < 32 ? w >> n : 0), mh = std::max(1u, n < 32 ? h >> n : 0);
            cut += ((mw + 7) / 8 * 8) * ((mh + 7) / 8 * 8) * 4;
            n++;
        }
        if (!n) return;
        approx();   // retail uncompressed: the top mips dropped (VRAM cap)
        set32(d_out, 0x24, mips - n);
        set32(d_out, 0x28, std::max(1u, w >> n));
        set32(d_out, 0x2c, std::max(1u, h >> n));
        t_out = Bytes(texels.begin() + std::ptrdiff_t(std::min<uint64_t>(cut, texels.size())), texels.end());
    };
    std::function<TexP(const std::string &, const std::string &)> texture_for_full = [&](const std::string &full, const std::string &hint) -> TexP {
        if (auto it = tex_entries.find(full); it != tex_entries.end()) return it->second;
        const RTex *t = R.get(full + ".ndb");
        if (!t) t = R.get(full);
        if (t) {
            Bytes dsc, txl, d0 = t->desc, t0 = t->texels;
            // a retail level pak's copy of a texture the game streams is only its small resident copy (64x64): the PS3
            // level has the texture at full size, so the full size from the PS4 texture dictionary (up to the PS3 size),
            // else the PS3 texture itself. Desert drew 139 of its 143 textures from 64x64 copies.
            const PakTexture *t3 = d0.size() >= 0x30 ? ps3tex_get(t->shrt) : nullptr;
            if (t3 && t3->type != 2 && uint64_t(t3->width) * t3->height > uint64_t(rd32le(d0, 0x28)) * rd32le(d0, 0x2c) &&
                !dict_texture(opt.pak_dir, t->path, t3->width, t3->height, d0, t0))
                if (TexP e = convert_ps3_texture(*t3, t->path, t->shrt, 3, std::nullopt)) return e;
            // U3: a retail donor texture the PS3 level lacks (a template's own map: Chateau's cha-moss-blend,
            // cha-wood-panel-spec-mask) gets its full size from the dictionary as well, its top mips above 512 x 512 left
            // out: the size of the PS3 level's own textures around it (Chateau's are 512 / 256; at the dictionary's 1024
            // its texture VRAM grew by a third). Chateau kept 50 of them as 64x64 resident copies
            if (!t3 && opt.fixes && !g_u2 && d0.size() >= 0x30) dict_texture(opt.pak_dir, t->path, 512, 512, d0, t0);
            cap_raw_texture(d0, t0, dsc, txl);
            std::optional<Bytes> g;
            if (auto gi = R.gtex.find(full); gi != R.gtex.end() && !gi->second.empty()) g = gi->second;
            else g = t->gtex;
            return add_texture_desc(t->path, dsc, txl, g);
        }
        const std::string shrt = hint.empty() ? short_of(full) : hint;
        if (const PakTexture *t3 = ps3tex_get(shrt)) return convert_ps3_texture(*t3, full + ".ndb", shrt, 3, std::nullopt);
        return nullptr;
    };
    auto no_ndb = [](const std::string &s) { return ends_with(s, ".ndb") ? s.substr(0, s.size() - 4) : s; };
    auto texture_for_short = [&](const std::string &shrt) -> TexP {
        if (const RTex *t = R.by_short(shrt)) return texture_for_full(no_ndb(t->path), "");
        const PakTexture *t3 = ps3tex_get(shrt);
        if (!t3) return nullptr;
        auto row = dict->find(shrt);
        std::string full;
        if (row != dict->end()) full = row->second.at(1);
        else {
            std::string b = t3->path.substr(t3->path.rfind('/') == std::string::npos ? 0 : t3->path.rfind('/') + 1);
            b = b.substr(0, b.find('.'));
            full = cook_prefix() + shrt + "/" + b;
        }
        return convert_ps3_texture(*t3, full + ".ndb", shrt, 3, std::nullopt);
    };
    std::map<std::string, TexP> flat_cache;
    auto flat_texture = [&](const std::optional<std::string> &role, const std::string &pname) -> TexP {
        std::string low = pname;
        for (char &c : low) c = char(std::tolower((unsigned char)c));
        std::string kind;
        uint32_t r_, g_, b_;
        bool srgb;
        if (role == "clear") { kind = "clear"; r_ = g_ = b_ = 0; srgb = true; }   // alpha 0 (BC3): an overlay that is not there
        else if (has(low, "normal") || role == "normal") { kind = "normal"; r_ = 128; g_ = 128; b_ = 255; srgb = false; }
        else if (role == "mask" || role == "spec" || role == "blend" || role == "inc") { kind = "mask"; r_ = g_ = b_ = 0; srgb = false; }
        else if (role == "trans") { kind = "trans"; r_ = g_ = b_ = 255; srgb = false; }
        else if (role == "white") { kind = "white"; r_ = g_ = b_ = 255; srgb = true; }   // the sky converter: neutral for a detail-multiply colour layer
        else if (role == "detail") { kind = "detail"; r_ = g_ = b_ = 128; srgb = false; }
        else { kind = "color"; r_ = g_ = b_ = 128; srgb = true; }
        if (auto it = flat_cache.find(kind); it != flat_cache.end()) return it->second;
        const uint32_t c = ((r_ >> 3) << 11) | ((g_ >> 2) << 5) | (b_ >> 3);
        Bytes lin;
        uint32_t w_ = 64, h_ = 64, mips_ = 0;
        while (true) {
            const uint32_t n = std::max(1u, (w_ + 3) / 4) * std::max(1u, (h_ + 3) / 4);
            for (uint32_t i = 0; i < n; i++) {
                if (kind == "clear") {
                    put32(lin, 0);
                    put32(lin, 0);
                }
                put16(lin, c);
                put16(lin, c);
                put32(lin, 0);
            }
            mips_++;
            if (w_ == 1) break;
            w_ /= 2;
            h_ /= 2;
        }
        const std::string shrt = "art/generated/u3mp/flat-" + kind + ".tga";
        const bool bc3 = kind == "clear";
        const Bytes tiled = tc::ps3_to_ps4_texels(lin, 64, 64, mips_, bc3 ? 16 : 8);
        const std::string path_ndb = cook_prefix() + shrt + "/" + u3::fmt("%016llX", (unsigned long long)sidu(shrt)) + ".ndb";
        const uint32_t hsh = sidu(after_prefix(path_ndb));
        const Bytes d = desc_bytes(hsh, 1, bc3 ? 0x4e : srgb ? 0x48 : 0x47, srgb ? 0x010f0000 : 0x01000000, mips_, 64, 64, 3);
        TexP e = add_texture_desc(path_ndb, d, tiled, gtex_bytes(hsh, 0x400, bc3 ? 5 : 4));
        flat_cache[kind] = e;
        return e;
    };
    // lightmap textures of the stage (resident, renamed like retail)
    std::map<std::string, TexP> lm_entries;
    for (const auto &[s, t] : ps3tex)
        if (has(s, ".geom.atgi/") || has(t.path, "/lightmap0/")) {
            std::string base = s.substr(s.rfind('/') == std::string::npos ? 0 : s.rfind('/') + 1);
            std::string hx = t.path.substr(t.path.rfind('/') == std::string::npos ? 0 : t.path.rfind('/') + 1);
            hx = hx.substr(0, hx.find('.'));
            // Uncharted 2 cooks a lightmap without the hash folder ('.../x.geom.atgi/indirect.rgbmax.tga.ndb'): the name
            // without '.ndb' is the role lightmap_entry looks for, and the hash comes from the new path. Without this the
            // map pack levels carried their lightmaps but every material bound the retail default-lightmap0/1, whose
            // texels the lightmap UVs sample as random dark patches (black walls and floors)
            if (g_u2 && ends_with(base, ".ndb")) {
                base.resize(base.size() - 4);
                hx = u3::fmt("%016llX", (unsigned long long)sidu("lightmaps/" + stage + "/" + base));
            }
            const std::string path_ndb = cook_prefix() + "lightmaps/" + stage + "/" + base + "/" + hx + ".ndb";
            lm_entries[base] = convert_ps3_texture(t, path_ndb, "lightmaps/" + stage + "/" + base, 3, false);
        }
    if (!lm_entries.empty() && !(lm_entries.count("indirect.rgbmax.tga") && lm_entries.count("indirect.rgbmaxdelta.tga"))) approx();   // incomplete set
    auto lightmap_entry = [&](const std::string &pname) -> TexP {
        const char *lm = pname == "g_tLightMap" ? "indirect.rgbmax.tga" : pname == "g_tLightMap1" ? "indirect.rgbmaxdelta.tga" : nullptr;
        if (!lm) return nullptr;
        if (auto it = lm_entries.find(lm); it != lm_entries.end() && it->second) return it->second;
        const RTex *t = R.by_short(std::string("art/general/textures/default/") + (pname == "g_tLightMap" ? "default-lightmap0.tga" : "default-lightmap1.tga"));
        if (t) return texture_for_full(no_ndb(t->path), "");
        return nullptr;
    };

    // ---------------- material records
    std::vector<std::string> names3;
    auto add_name = [&](const std::string &n) {
        if (std::find(names3.begin(), names3.end(), n) == names3.end()) names3.push_back(n);
    };
    for (const bg::Proto &c : C)
        for (const bg::Group &g : c.groups) add_name(g.mat);
    // water surfaces (WATER_DATA): their materials join the material table through one dummy prototype each
    std::vector<std::string> water_mats;
    const auto wobjs = bg::water_objects(p);
    const auto all_water_mats = bg::water_materials(p);
    for (const std::string &m : all_water_mats)
        if (plan.get(m)) water_mats.push_back(m);
    if (!wobjs.empty() && water_mats.size() < all_water_mats.size()) approx();   // water materials missing from the plan
    for (const std::string &n : water_mats) add_name(n);
    // the sky converter: the last template material's spec maps and detail flag (read by exact materials after it), the
    // blend softness of vertex-colour-only blends, the PS3 fragment programs
    std::optional<std::map<std::string, std::vector<std::string>>> own_leak;
    std::optional<bool> detail_leak;
    std::map<std::string, double> soft_override;
    std::map<std::string, double> vc_pow;   // material -> exponent of its vertex colour (see the blend offset rule)
    std::set<std::string> ov_uvscale2;   // materials whose PS3 overlay pair sits on a template overlay with a scaled UV 2
    fp::Ps3Programs progs(p);
    // noodler waterfall sheets: the PS3 waterfall vertex program passes vertex colour blue on, and its fragment program
    // multiplies the sheet colour by it (alpha comes from the texture colour and the depth fade); the material's
    // Water_Brightness is the other factor of that product. Retail PS4 noodler sheets always carry blue >= 0.5 (1 on the
    // blending ones). Sanctuary's foam sheets were authored with blue 0.03..0.14 and a brightness of 4.46: on PS4 they
    // drew almost invisible (a thin line). Such a sheet (blue at most 0.5 over the material) gets its blue divided by the
    // material's largest blue and its Water_Brightness multiplied by it: the PS3 colour product is kept, the blue reaches
    // the range retail authors (sheets with a blue above 0.5 somewhere are untouched)
    std::map<std::string, double> noodler_blue;
    if (!g_u2)
        for (const bg::Proto &c : C)
            for (size_t k = 0; k < c.blocks.size(); k++) {
                if (!c.mats[k]) continue;
                const PlanMat *e = plan.get(*c.mats[k]);
                if (!e || e->name.find("noodler-shaders/waterfall.material") == std::string::npos) continue;
                const Block b = decode_block3(p, c.blocks[k], {}, false);
                double mx = 0;
                if (const Mat *col = last_attr(b, 0x15); col && col->cols >= 3)
                    for (size_t i = 0; i < col->rows; i++) mx = std::max(mx, col->at(i, 2));
                else
                    mx = 1.0;
                auto it = noodler_blue.find(*c.mats[k]);
                noodler_blue[*c.mats[k]] = it == noodler_blue.end() ? mx : std::max(it->second, mx);
            }
    for (auto it = noodler_blue.begin(); it != noodler_blue.end();)
        it = (it->second > 0.5 || it->second <= 0.0) ? noodler_blue.erase(it) : std::next(it);
    // U3: materials whose PS3 program multiplies layer 1 diffuse colour by vertex colour (COLOR_1_APPLY_VERTEX_TINT,
    // e.g. Oasis' oas-rock-simple-smooth-01-tint with brightness 5 on pow(vcol, 2.2) ~0.13): mean linear vertex tint
    std::map<std::string, std::array<double, 3>> vcol_tint;
    std::set<std::string> flow_crust;   // U3: materials whose flowing hot layer is masked by a flowing map (Ruins' lava)
    std::map<std::string, double> uv_pre;   // U3: material -> the factor its meshes' texture coordinates are written with
    if (!g_u2 && opt.fixes) {
        std::map<std::string, std::pair<std::array<double, 3>, size_t>> acc;
        std::map<std::string, fp::VertexTint> vt_cache;
        for (const bg::Proto &c : C)
            for (size_t k = 0; k < c.blocks.size(); k++) {
                if (!c.mats[k]) continue;
                const std::string &mn = *c.mats[k];
                auto [it, fresh] = vt_cache.try_emplace(mn);
                if (fresh) it->second = fp::vertex_tint(progs, mn);
                if (it->second.layer != 1) continue;
                const Block b = decode_block3(p, c.blocks[k], {}, false);
                if (const Mat *col = last_attr(b, 0x15); col && col->cols >= 3) {
                    auto &a = acc[mn];
                    for (size_t i = 0; i < col->rows; i++) {
                        for (int ch = 0; ch < 3; ch++) {
                            double v = std::min(std::max(col->at(i, size_t(ch)), 0.0), 1.0);
                            if (it->second.gamma) v = std::pow(v, 2.2);
                            a.first[size_t(ch)] += v;
                        }
                        a.second++;
                    }
                }
            }
        for (const auto &[mn, a] : acc)
            if (a.second > 0) vcol_tint[mn] = {a.first[0] / double(a.second), a.first[1] / double(a.second), a.first[2] / double(a.second)};
    }
    std::map<std::string, MatW> matrec;
    for (const std::string &n : names3) {
        const PlanMat *pe = plan.get(n);
        if (!pe) throw Stop("KeyError: " + n);
        auto ri = R.mats.find({pe->pak, pe->key});
        if (ri == R.mats.end() || !ri->second->has_fx) throw Stop("bundle lacks material " + pe->key + " from " + pe->pak);
        const MatRec &rec0 = *ri->second;
        MatW mw;
        struct Baked {
            std::string full;   // the colour map a tinted copy was made from
            double rgb[3];
        };
        std::map<std::string, Baked> baked;   // U3: tinted copy -> what is baked into it
        std::map<std::string, std::string> made_from;   // U3: a texture derived from a PS3 one (tinted, inverted, one channel) -> its short path
        mw.pak = pe->pak;
        mw.rec = rec0;
        if (pe->exact) {
            mw.name = rec0.name;
            for (const MatBind &b : rec0.binds) {
                TexP e = lightmap_entry(b.param);
                // the sky converter only (a leak of its Python original, not one of the level fixes): the spec-colour slots of an
                // exact material take the PS3 '-spec' maps and detail flag the last template material left behind.
                if (opt.sky && !e && (b.param == "g_tNdFetchColor4Map" || b.param == "g_tNdFetchColor5Map" || b.param == "g_tNdFetchMask4Map")) {
                    if (!own_leak) throw Stop("NameError: name 'own' is not defined");
                    auto si = own_leak->find("spec3");
                    if (si != own_leak->end() && !si->second.empty()) {
                        if (!detail_leak) throw Stop("NameError: name 'detail_layer' is not defined");
                        if (!*detail_leak) e = texture_for_short(si->second[(b.param == "g_tNdFetchColor5Map" && si->second.size() > 1) ? 1 : 0]);
                    }
                }
                if (!e) e = texture_for_full(b.full, b.shrt);
                mw.binds.push_back({b.param, b.shrt, b.full, e});
            }
        } else {
            // template material re-bound to the PS3 material's textures (same role)
            std::map<std::string, std::vector<std::string>> own;
            auto add_own = [&](const std::string &r, const std::string &s3) {
                auto &v = own[r];
                if (std::find(v.begin(), v.end(), s3) == v.end()) v.push_back(s3);
            };
            if (auto mi = m3.find(n); mi != m3.end()) {
                std::vector<uint32_t> idxs = mi->second->textures;
                if (m3.size() == 1)   // single-material level (skies): every texture of the pak belongs to it
                    for (uint32_t i = 0; i < texs3.size(); i++)
                        if (std::find(idxs.begin(), idxs.end(), i) == idxs.end()) idxs.push_back(i);
                static const std::regex HASHTAIL(R"(/[0-9A-F]{16}\.ndb(\.error)?$)");
                for (uint32_t i : idxs) {
                    const std::string s3 = std::regex_replace(short_of(texs3.at(i).name), HASHTAIL, "");
                    auto r = tex_role_final(s3);
                    if (r == "spec") {
                        if ((opt.sky || opt.fixes)) add_own("spec3", s3);   // kept apart for the spec-colour slots
                        r = "mask";
                    }
                    if ((opt.sky || opt.fixes) && r == "color")
                        if (auto xr = xrole(s3)) r = xr;   // '-height' / '-blend2' / '-inc' maps get their own role
                    if (r) add_own(*r, s3);
                }
            }
            auto own_get = [&](const std::string &r) -> const std::vector<std::string> * {
                auto it = own.find(r);
                return it == own.end() || it->second.empty() ? nullptr : &it->second;
            };
            // U3: Ruins' lava has no colour map: its flowing layer 1 is the '-detail' map times the '-trans' map (both at the
            // same moving coordinates) times g_flowMaskStrength and the second vertex colour, over the dark layer 2. The
            // colour slots take the '-detail' map, layer 1 a copy with the '-trans' map multiplied in, its brightness the
            // strength, and the vertex blend, which on PS4 is the amount of layer 2, the inverse of the vertex colour
            if (!g_u2 && opt.fixes && !pe->twin && !own_get("color") && own_get("detail") && own_get("trans") && bg::param(pe->ps3params, "g_flowMaskStrength")) {
                own["color"] = own["detail"];
                flow_crust.insert(n);
            }
            // U3: when a material lists multiple '-normal' textures, pass 0 (main lighting pass) may list a
            // normal map only read for its .z specular mask (e.g. Lab maps: des-vil-stucco-002-normal.tga in pass 0,
            // lab-concrete-001-normal.tga in pass 1 G-buffer normal pass). Put pass 1's normal map(s) first so
            // g_tNdFetchNormal1Map binds the actual surface normal map.
            if (!g_u2 && opt.fixes && !pe->twin && own.count("normal") && own["normal"].size() >= 2) {
                const auto mts_ = p.items_of("MATERIAL_TABLE_1");
                if (!mts_.empty()) {
                    const uint32_t pg_ = mts_[0].page;
                    const uint64_t b_ = mts_[0].data_off();
                    const uint32_t nmat_ = p.pu32(pg_, b_ + 0xc);
                    const ORef ma_ = bg::res(p, pg_, b_ + 0x20), th_ = bg::res(p, pg_, b_ + 0x18);
                    static const std::regex HASHTAIL_(R"(/[0-9A-F]{16}\.ndb(\.error)?$)");
                    std::vector<std::string> p1n;
                    for (uint32_t i_ = 0; i_ < nmat_ && ma_ && th_ && p1n.empty(); i_++) {
                        const ORef m_ = bg::res(p, ma_->first, ma_->second + 4 * i_);
                        if (!m_) continue;
                        const ORef nmr_ = bg::res(p, m_->first, m_->second);
                        if (!nmr_ || p.pstr(nmr_->first, nmr_->second) != n) continue;
                        const ORef pl_ = bg::res(p, m_->first, m_->second + 0x10);
                        const uint32_t c_ = p.pu32(m_->first, m_->second + 0xc);
                        const uint32_t np_ = c_ > 0 && c_ <= 32 ? std::min<uint32_t>(c_, 8u) : 8u;
                        for (uint32_t k_ = 0; pl_ && k_ < np_; k_++) {
                            const ORef ps_ = bg::res(p, pl_->first, pl_->second + 4 * k_);
                            if (!ps_ || p.pu32(ps_->first, ps_->second) != 0 || p.pu32(ps_->first, ps_->second + 8) != 1) continue;
                            const ORef nd_ = bg::res(p, ps_->first, ps_->second + 0x10);
                            const ORef tl_ = nd_ ? bg::res(p, nd_->first, nd_->second + 0x18) : std::nullopt;
                            for (uint64_t y_ = 0; tl_ && y_ < 0x100; y_ += 0x10) {
                                const ORef r_ = bg::res(p, tl_->first, tl_->second + y_);
                                if (!(r_ && r_->first == th_->first && th_->second <= r_->second && r_->second < th_->second + 4ull * texs3.size())) break;
                                const std::string s3_ = std::regex_replace(short_of(texs3[(r_->second - th_->second) / 4].name), HASHTAIL_, "");
                                if (tex_role_final(s3_) == "normal" && std::find(p1n.begin(), p1n.end(), s3_) == p1n.end())
                                    p1n.push_back(s3_);
                            }
                        }
                    }
                    if (!p1n.empty()) {
                        auto &nv_ = own["normal"];
                        if (std::find(p1n.begin(), p1n.end(), nv_[0]) == p1n.end()) {
                            std::vector<std::string> reord;
                            for (const std::string &x_ : p1n)
                                if (std::find(nv_.begin(), nv_.end(), x_) != nv_.end()) reord.push_back(x_);
                            for (const std::string &x_ : nv_)
                                if (std::find(reord.begin(), reord.end(), x_) == reord.end()) reord.push_back(x_);
                            nv_ = std::move(reord);
                        }
                    }
                }
            }
            // the PS3 material's overlay layers (stageplan overlay_pairs; colour + mask, both sampled with the second UV
            // set, f[TEX0].zw, by the PS3 program): never a colour layer or a transparency slot of the template. PS4 counts
            // UV sets from 0: a template's UVn reads vertex set 0 (stream slot 1) unless UV_n_USE_SET_1 moves it to set 1
            // (slot 12, where the stage writes PS3 attribute 0x12; 304 of 305 retail submeshes of such materials carry
            // slot 12, 1846 of 1895 without it carry none). A template overlay slot pair <d> on the second set
            // (COLOR_d_OVERLAY_USE_UV2 + COLOR_d_OVERLAY_CONTROL_TEXTURE_USE_UV2 + UV_2_USE_SET_1, e.g. London's twin
            // ldn-metal-shutter:war-metal-bronz) takes the PS3 pair; one laid out on another UV set gets a black control
            // map: the overlay is off, as on the PS3 surfaces whose set-2 UVs are 0 (no graffiti)
            std::vector<std::pair<std::string, std::string>> ovp;
            if ((opt.sky || opt.fixes))
                if (auto mi = m3.find(n); mi != m3.end())
                    if (fp::uv_set2_reads(progs, n) >= 2) ovp = overlay_pairs(*mi->second, texs3);
            for (const auto &[c, mk] : ovp) {
                auto &vc = own["color"];
                vc.erase(std::remove(vc.begin(), vc.end(), c), vc.end());
                auto &vt = own["trans"];
                vt.erase(std::remove(vt.begin(), vt.end(), mk), vt.end());
            }
            // U3: overlays with their own alpha (painted markings, logos) are no colour layers either: each goes to the
            // template's overlay slot of its layer, or of layer 3 on a one-layer material (stageplan picks the template so)
            std::map<std::string, std::string> alpha_ov;   // overlay slot -> short path
            if (!g_u2 && opt.fixes && !pe->twin) {
                auto feat = [&](const std::string &f) { return std::find(rec0.feats.begin(), rec0.feats.end(), f) != rec0.feats.end(); };
                auto slot = [&](int d) {
                    const std::string c = "COLOR_" + std::to_string(d) + "_OVERLAY_";
                    return feat(c + "MASK_OVERLAY_TEXTURE_A") && feat(c + "USE_UV2") ? "g_tNdFetchOverlay" + std::to_string(d) + "Map" : std::string();
                };
                for (const fp::AlphaOverlay &o : fp::alpha_overlays(progs, n)) {
                    static const std::regex HT(R"(/[0-9A-F]{16}(\.ndb)?(\.error)?$)");
                    const std::string s3 = std::regex_replace(short_of(o.full), HT, "");
                    auto &vc = own["color"];
                    vc.erase(std::remove(vc.begin(), vc.end(), s3), vc.end());
                    std::string sl = slot(o.layer);
                    if (sl.empty() && vc.size() <= 1) sl = slot(3);
                    if (!sl.empty()) alpha_ov.emplace(sl, s3);
                }
                if (!alpha_ov.empty() && feat("UV_2_APPLY_SCALE")) ov_uvscale2.insert(n);
            }
            size_t ov_used = 0;
            std::map<std::string, size_t> used_role;
            static const std::regex MASKN(R"(^g_tNdFetchMask\dMap$)"), TINTN(R"(^g_tNdFetchColorTintMask\dMap$)"), HT2(R"(/[0-9A-F]{16}(\.ndb)?$)"),
                HEIGHTN(R"(^g_tNdFetchHeight\dMap$)"), OVN(R"(^g_tNdFetchOverlay(\d)Map$)"), OVCN(R"(^g_tNdFetchOverlayControl(\d)Map$)");
            // the overlay layer of each template overlay slot pair (one PS3 pair per layer, in binding order): its PS3
            // pair index, or -1 when the template lays it out on another UV set (overlay off)
            std::map<std::string, int> ov_layer;
            for (const MatBind &b : rec0.binds) {
                std::smatch om;
                if (ovp.empty() || !std::regex_match(b.param, om, OVN)) continue;
                const std::string d = om[1].str();
                bool ctl = false;
                for (const MatBind &x : rec0.binds) ctl = ctl || x.param == "g_tNdFetchOverlayControl" + d + "Map";
                if (!ctl) continue;
                auto feat = [&](const std::string &f) { return std::find(rec0.feats.begin(), rec0.feats.end(), f) != rec0.feats.end(); };
                const bool set2 = feat("COLOR_" + d + "_OVERLAY_USE_UV2") && feat("COLOR_" + d + "_OVERLAY_CONTROL_TEXTURE_USE_UV2") && feat("UV_2_USE_SET_1");
                ov_layer[d] = set2 && ov_used < ovp.size() ? int(ov_used++) : -1;
                if (set2 && feat("UV_2_APPLY_SCALE")) ov_uvscale2.insert(n);   // the set-2 scale: the PS3 value, else 1 (below)
            }
            // the transparency of a PS3 glass program (g_fresnel* constants) without a '-trans' texture: the PS3 program adds
            // a channel of its own colour-named texture to the fresnel alpha (Museum's tower / display-case glass: the green of
            // the linear default-color-darkgray, 64 / 255), so that channel as a linear grey BC1 (the colour slot's copy is
            // sRGB), not opaque white; none for other materials
            auto glass_alpha = [&]() -> TexP {
                if (!opt.fixes || own_get("trans") || !own_get("color") || !bg::param(pe->ps3params, "g_fresnelClampEnd")) return nullptr;
                const std::string s3 = std::regex_replace(own_get("color")->back(), HT2, "");
                const PakTexture *t3_ = ps3tex_get(s3);
                // (only a flat default colour (art/.../default/default-color-*): a constant the program uses as the glass alpha.
                // A real colour map stays opaque: the Shambhala / Facility ice grounds read through it as white floor patches)
                if (!t3_ || !has(s3, "/default/default-color")) return nullptr;
                std::string stem = s3.substr(s3.rfind('/') == std::string::npos ? 0 : s3.rfind('/') + 1);
                if (ends_with(stem, ".tga")) stem = stem.substr(0, stem.size() - 4);
                const std::string sg_ = "art/generated/u3mp/b104/" + stem + "-ytrans.tga";
                const std::string pg_ = cook_prefix() + sg_ + "/" + u3::fmt("%016llX", (unsigned long long)sidu(sg_)) + ".ndb";
                if (auto te = tex_entries.find(pg_.substr(0, pg_.size() - 4)); te != tex_entries.end()) return te->second;
                const auto dv = fp::derive_texels(p, *t3_, "y", false, false);
                if (!dv) return nullptr;
                const auto &[tl_, w_, h_, mp_] = *dv;
                const uint32_t hsh_ = sidu(after_prefix(pg_));
                return add_texture_desc(pg_, desc_bytes(hsh_, 1, 0x47, 0x01000000, mp_, w_, h_, 3), tl_, gtex_bytes(hsh_, 0x400, 4));
            };
            // U3: bind the exact PS3 texture + channel a main-pass fragment program samples for incandescence or alpha
            auto fp_mask_tex = [&](const fp::MaskTex &mt) -> TexP {
                const std::string s3 = std::regex_replace(short_of(mt.full), HT2, "");
                if (s3.empty() || has(s3, "missingtexture")) return nullptr;
                const bool is_col = tex_role_final(s3) == "color";
                if (mt.chan == 'y' && (!is_col || mt.gamma)) return texture_for_short(s3);
                const PakTexture *t3_ = ps3tex_get(s3);
                if (!t3_) return nullptr;
                std::string stem = s3.substr(s3.rfind('/') == std::string::npos ? 0 : s3.rfind('/') + 1);
                if (ends_with(stem, ".tga")) stem = stem.substr(0, stem.size() - 4);
                const std::string sg_ = "art/generated/u3mp/fpmask/" + stem + "-" + std::string(1, mt.chan ? mt.chan : 'y') + (mt.gamma ? "g.tga" : "l.tga");
                const std::string pg_ = cook_prefix() + sg_ + "/" + u3::fmt("%016llX", (unsigned long long)sidu(sg_)) + ".ndb";
                if (auto te = tex_entries.find(pg_.substr(0, pg_.size() - 4)); te != tex_entries.end()) return te->second;
                const auto dv = fp::derive_texels(p, *t3_, std::string(1, mt.chan ? mt.chan : 'y'), mt.gamma, false);
                if (!dv) return nullptr;
                const auto &[tl_, w_, h_, mp_] = *dv;
                const uint32_t hsh_ = sidu(after_prefix(pg_));
                return add_texture_desc(pg_, desc_bytes(hsh_, 1, 0x47, 0x01000000, mp_, w_, h_, 3), tl_, gtex_bytes(hsh_, 0x400, 4));
            };
            // U3: a template layer whose feature reads a texture its retail material binds none for (NORMAL_d_USE_NORMAL_MAP
            // without g_tNdFetchNormal<d>Map, COLOR_d_APPLY_COLOR_MAP / _APPLY_MASK_TEXTURE without Color<d> / Mask<d>: 15 of
            // Facility's 47 normal-2 templates, e.g. syria-waterlock-metal-01) gets that slot, filled by the role rules
            // below from the PS3 material's textures of that role (the second normal map for normal 2); only when the PS3
            // material has one, else it stays as retail draws it. Not for texture twins: retail's own authored material
            std::vector<MatBind> tbinds = rec0.binds;
            if (opt.fixes && !g_u2 && !pe->twin && rec0.shader == "prime-shader.fx")
                for (const std::string &f : rec0.feats) {
                    std::string slot, r;
                    if (f.size() == 23 && starts_with(f, "NORMAL_") && ends_with(f, "_USE_NORMAL_MAP")) slot = "Normal", r = "normal";
                    else if (f.size() == 23 && starts_with(f, "COLOR_") && ends_with(f, "_APPLY_COLOR_MAP")) slot = "Color", r = "color";
                    else if (f.size() == 26 && starts_with(f, "COLOR_") && ends_with(f, "_APPLY_MASK_TEXTURE")) slot = "Mask", r = "mask";
                    const char d = slot.empty() ? '\0' : f[slot == "Normal" ? 7 : 6];
                    if (d < '1' || d > '9' || !own_get(r)) continue;
                    const std::string prm = "g_tNdFetch" + slot + std::string(1, d) + "Map";
                    if (std::none_of(tbinds.begin(), tbinds.end(), [&](const MatBind &x) { return x.param == prm; })) tbinds.push_back({prm, "", ""});
                }
            // U3: a template whose specular has no mask layer of its own (Mask4..6, other than a '-detail' layer mask) but a
            // spec-colour map (Color4 / Color5) takes the PS3 '-spec' map there, as retail does (a '-spec' map in 1009 of
            // its 1546 Color4 slots and 255 of its 399 Color5 slots). The colour role put the PS3 colour map there: the
            // surface shone all over in its diffuse colour at the full PS3 brightness, unscaled (Fort's cream plaster,
            // Facility's windows). stageplan SMat::specslot counts these slots
            bool spec_mask_slot = false;
            for (const MatBind &b : tbinds)
                if (b.param == "g_tNdFetchMask4Map" || b.param == "g_tNdFetchMask5Map" || b.param == "g_tNdFetchMask6Map")
                    spec_mask_slot = spec_mask_slot || tex_role_final(std::regex_replace(short_of(!b.shrt.empty() ? b.shrt : b.full), HT2, "")) != "detail";
            const bool spec_colour = !g_u2 && opt.fixes && !pe->twin && !spec_mask_slot && own_get("spec3") &&
                                     std::find(pe->cls.begin(), pe->cls.end(), "shader") == pe->cls.end();
            // U3: a template that differs from the PS3 material in one picture only (Airport co-op's skyline and Yemen
            // buildings: the campaign's material with a co-op colour map): every shared texture stays in the slot retail
            // has it in, and the one PS3 texture left over takes the one slot left over
            std::map<std::string, std::string> near_binds;   // binding -> PS3 texture (short path)
            if (!g_u2 && opt.fixes && !pe->twin && !pe->exact && rec0.shader == "prime-shader.fx") {
                std::set<std::string> have, want;
                for (const auto &[r, v] : own)
                    if (r != "lightmap")
                        for (const std::string &x : v) have.insert(std::regex_replace(x, HT2, ""));
                std::string odd_slot;
                size_t odd = 0;
                for (const MatBind &b : tbinds) {
                    if (has(b.param, "LightMap")) continue;
                    const std::string s = std::regex_replace(b.shrt.empty() ? short_of(b.full) : b.shrt, HT2, "");
                    if (have.count(s)) want.insert(s), near_binds[b.param] = s;
                    else odd++, odd_slot = b.param;
                }
                std::vector<std::string> left;
                for (const std::string &x : have)
                    if (!want.count(x)) left.push_back(x);
                if (want.size() >= 3 && odd == 1 && left.size() == 1) near_binds[odd_slot] = left[0];
                else near_binds.clear();
            }
            for (const MatBind &b : tbinds) {
                auto role = param_role(b.param);
                if (role == "spec") role = "mask";
                if (spec_colour && (b.param == "g_tNdFetchColor4Map" || b.param == "g_tNdFetchColor5Map")) role = "spec3";
                if ((!g_u2 && opt.fixes && b.param == "g_tNdFetchIncandescenceMaskMap") ||
                    (g_u2 && b.param == "g_tIncandescenceMaskMap"))
                    role = "inc";
                bool detail_layer = false;
                if ((opt.sky || opt.fixes)) {
                    // a template colour layer multiplied by its Mask<n> texture: retail fills it with a '-detail' map
                    const std::string src = !b.shrt.empty() ? b.shrt : b.full;
                    if (std::regex_search(b.param, MASKN) && tex_role_final(std::regex_replace(short_of(src), HT2, "")) == "detail") {
                        role = "detail";
                        detail_layer = true;
                    }
                    detail_leak = detail_layer;
                }
                const bool diffuse_mask_slot = !g_u2 && opt.fixes && !detail_layer &&
                                               (b.param == "g_tNdFetchMask1Map" || b.param == "g_tNdFetchMask2Map" || b.param == "g_tNdFetchMask3Map");
                TexP e = lightmap_entry(b.param);
                if (auto nb = near_binds.find(b.param); !e && nb != near_binds.end()) e = texture_for_short(nb->second);
                if (auto ao = alpha_ov.find(b.param); !e && ao != alpha_ov.end()) e = texture_for_short(ao->second);
                if (!e && !ov_layer.empty()) {
                    std::smatch om;
                    const bool col = std::regex_match(b.param, om, OVN), ctl = !col && std::regex_match(b.param, om, OVCN);
                    if (col || ctl)
                        if (auto li = ov_layer.find(om[1].str()); li != ov_layer.end()) {
                            if (li->second >= 0) e = texture_for_short(col ? ovp[size_t(li->second)].first : ovp[size_t(li->second)].second);
                            else if (ctl) e = flat_texture(std::string("mask"), b.param);   // black: the overlay is off
                        }
                }
                // U3: a vertex-controlled overlay slot (COLOR_<d>_VERTEX_OVERLAY_CONTROL without OverlayControl<d>Map,
                // e.g. horse-cliff-rock-two-layer-sand-slope-*): takes the next PS3 colour texture (the 3rd rock layer)
                if (!e && !role && opt.fixes && !g_u2 && !pe->twin) {
                    std::smatch om;
                    if (std::regex_match(b.param, om, OVN)) {
                        const std::string d = om[1].str();
                        const bool vctl = std::find(rec0.feats.begin(), rec0.feats.end(), "COLOR_" + d + "_VERTEX_OVERLAY_CONTROL") != rec0.feats.end();
                        const bool has_oc = std::any_of(rec0.binds.begin(), rec0.binds.end(), [&](const MatBind &x) { return x.param == "g_tNdFetchOverlayControl" + d + "Map"; });
                        if (vctl && !has_oc) role = "color";
                    }
                }
                // U3: an overlay the PS3 material does not have is off: it would show the picture of the template's own
                // material (its paint or dirt) on this surface
                if (!e && !role && opt.fixes && !g_u2 && !pe->twin && ov_layer.empty()) {
                    std::smatch om;
                    if (std::regex_match(b.param, om, OVCN)) e = flat_texture(std::string("mask"), b.param);
                    else if (std::regex_match(b.param, om, OVN) &&
                             std::find(rec0.feats.begin(), rec0.feats.end(), "COLOR_" + om[1].str() + "_OVERLAY_MASK_OVERLAY_TEXTURE_A") != rec0.feats.end())
                        e = flat_texture(std::string("clear"), b.param);
                }
                // a texture twin (stageplan): its bindings already name the PS3 material's own textures (the retail copy
                // first, else the PS3 one by short path); only the env map follows the role rules (the level's own)
                if (!e && pe->twin && !has(b.param, "Environment") && !has(b.param, "EnvCube")) e = texture_for_full(b.full, b.shrt);
                // a template of the PS3 material's own shader family: a slot whose retail texture the PS3 material uses
                // too keeps it, else the PS3 texture of the slot's role, else the retail texture (never a flat one)
                if (std::find(pe->cls.begin(), pe->cls.end(), "shader") != pe->cls.end()) {
                    bool same = false;
                    for (const auto &[r, v] : own) same = same || std::find(v.begin(), v.end(), b.shrt) != v.end();
                    // the env cube: the PS3 material's own env map, as for water.fx below (not the donor level's cube)
                    if (!e && !same && has(b.param, "EnvCube"))
                        if (const auto *v = own_get("env")) e = texture_for_short((*v)[0]);
                    if (!e && !same && role && *role != "lightmap" && own_get(*role)) {
                        const size_t k = used_role[*role]++;
                        const auto &v = *own_get(*role);
                        e = texture_for_short(v[std::min(k, v.size() - 1)]);
                    }
                    if (!e) e = texture_for_full(b.full, b.shrt);
                    mw.binds.push_back({b.param, b.shrt, b.full, e});
                    continue;
                }
                // an explicit PS3 texture per template binding (the sky plans' bindmap; '' = a neutral flat texture)
                if (!e && pe->has_bindmap) {
                    auto bi = std::find_if(pe->bindmap.begin(), pe->bindmap.end(), [&](const auto &x) { return x.first == b.param; });
                    if (bi != pe->bindmap.end()) e = bi->second.empty() ? flat_texture(role, b.param) : texture_for_short(bi->second);
                }
                if ((opt.sky || opt.fixes) && !e) {   // slots the role rules would leave on a black flat although the PS3 material has the texture
                    std::optional<std::string> alt;
                    const auto *blend = own_get("blend");
                    if (b.param == "g_tNdFetchBlendMap" && used_role["blend"] >= (blend ? blend->size() : 0)) alt = "height";
                    else if (std::regex_search(b.param, TINTN) && !own_get("mask")) {
                        size_t nbl = 0;
                        for (const MatBind &x : rec0.binds) nbl += x.param == "g_tNdFetchBlendMap";
                        if ((blend ? blend->size() : 0) > nbl) e = texture_for_short((*blend)[nbl]);
                    } else if (b.param == "g_tNdFetchIncandescenceMaskMap") {
                        if (!g_u2 && opt.fixes && !pe->twin && rec0.shader == "prime-shader.fx")
                            if (const auto im = fp::incand_mask(progs, n)) e = fp_mask_tex(*im);
                        if (!e && own_get("inc")) alt = "inc";
                    }
                    if (!e && alt && own_get(*alt) && used_role[*alt] < own_get(*alt)->size()) {
                        const size_t k = used_role[*alt]++;
                        e = texture_for_short((*own_get(*alt))[k]);
                    }
                }
                // a detail-normal slot without a PS3 '-detail' map takes the PS3 material's second normal map (the scrolled
                // rain-drip / ripple normals of wet walls and floors), which the role rule would leave unbound
                // (U3: a PS3 '-detail' map is never a detail normal but a grime / streak mask, bound in the template's
                // '-detail' colour-layer mask above: a detail-normal slot takes the second normal, else what is below)
                static const std::regex DETAILN(R"(^g_tNdFetchDetail\dMap$)");
                const bool detail_normal = role == "detail" && std::regex_search(b.param, DETAILN);
                if (opt.fixes && !e && detail_normal && (!g_u2 || !own_get("detail")) && own_get("normal") && own_get("normal")->size() >= 2)
                    e = texture_for_short((*own_get("normal"))[1]);
                if (!e && role && own_get(*role) && *role != "lightmap" && !(opt.fixes && !g_u2 && detail_normal)) {
                    if (diffuse_mask_slot && *role == "mask") {
                        // U3: never bind a PS3 '-spec' mask into diffuse Mask1..3 (darkens diffuse near black)
                        const auto *s3v = own_get("spec3");
                        std::vector<std::string> non_spec;
                        for (const std::string &x : *own_get("mask"))
                            if (!s3v || std::find(s3v->begin(), s3v->end(), x) == s3v->end()) non_spec.push_back(x);
                        if (!non_spec.empty()) {
                            const size_t k = used_role["dmask"]++;
                            e = texture_for_short(non_spec[std::min(k, non_spec.size() - 1)]);
                        }
                    } else if (g_u2 && b.param == "g_tDetailNormalMap" && *role == "normal" && used_role[*role] >= own_get(*role)->size()) {
                        // U2: no second PS3 normal map for detail normal -> flat neutral normal, not the main normal repeated at 10x
                    } else {
                        const size_t k = used_role[*role]++;
                        const auto &v = *own_get(*role);
                        e = texture_for_short(v[std::min(k, v.size() - 1)]);
                    }
                }
                if (!e && (opt.sky || opt.fixes) && b.param == "g_tNdFetchSharedTexture1Map") {
                    // a template that reads its transparency from shared texture 1 (and nothing else from it): the PS3
                    // material's transparency map, else its mask (a colour channel) or its colour map (the alpha channel), else
                    // opaque white; never
                    // the donor's own texture (ship-netting / ship-water-stream normals cut nets into windows and decals)
                    std::string ch;
                    bool other_use = false;
                    for (const std::string &f : rec0.feats) {
                        if (f.rfind("TRANSPARENCY_MAP_USE_SHARED_TEXTURE_1_", 0) == 0) ch = f.substr(f.size() - 1);
                        else if (has(f, "SHARED_TEXTURE_1") || has(f, "USE_SHARED")) other_use = true;
                    }
                    if (!ch.empty() && !other_use) {
                        if (const auto *t = own_get("trans")) e = texture_for_short((*t)[0]);
                        else if (const auto *mk = own_get("mask"); mk && ch != "A") e = texture_for_short((*mk)[0]);
                        else if (const auto *c = own_get("color"); c && ch == "A") e = texture_for_short((*c)[0]);
                        if (!e && ch != "A" && !g_u2 && opt.fixes && !pe->twin && rec0.shader == "prime-shader.fx")
                            if (const auto tm = fp::trans_map(progs, n)) e = fp_mask_tex(*tm);
                        if (!e && ch != "A") e = glass_alpha();
                        if (!e) e = flat_texture(std::string("trans"), b.param);
                    }
                }
                if (!e && (opt.sky || opt.fixes) && std::regex_search(b.param, HEIGHTN)) {
                    // a height (offset-mapping / height-blend) slot: the PS3 '-height' map, else a flat mid grey (no
                    // parallax); never the donor's own height map
                    if (const auto *h = own_get("height"); h && used_role["height"] < h->size()) e = texture_for_short((*h)[used_role["height"]++]);
                    else e = flat_texture(std::string("detail"), b.param);
                }
                if (!e && (opt.sky || opt.fixes) && has(b.param, "EnvCube"))   // water.fx's env cube: the level's own PS3 env map
                    if (const auto *v = own_get("env")) e = texture_for_short((*v)[0]);
                // U3: no shade map on PS3: white, never the one of the template's own floor
                if (!e && !g_u2 && opt.fixes && !pe->twin && b.param == "g_tNdFetchAmbientOcclusionMap") e = flat_texture(std::string("white"), b.param);
                if ((!e && (!role || *role == "env")) || (!e && has(b.param, "LightMap"))) e = texture_for_full(b.full, b.shrt);
                if (!e && b.param == "g_tNdFetchTransparencyMap" && !g_u2 && opt.fixes && !pe->twin && rec0.shader == "prime-shader.fx")
                    if (const auto tm = fp::trans_map(progs, n)) e = fp_mask_tex(*tm);
                if (!e && (opt.sky || opt.fixes) && !detail_layer && !diffuse_mask_slot) {
                    // a slot left without a PS3 texture of its parameter's role: the role of the template's own texture in
                    // it (a detail slot holding a normal map, ...) takes the next PS3 texture of that role not used yet
                    const std::string own_src = std::regex_replace(!b.shrt.empty() ? b.shrt : short_of(b.full), HT2, "");
                    auto tr = tex_role_final(own_src);
                    if (tr == "spec") tr = "mask";
                    if (tr && tr != role && *tr != "lightmap" && *tr != "env" && own_get(*tr) && used_role[*tr] < own_get(*tr)->size())
                        e = texture_for_short((*own_get(*tr))[used_role[*tr]++]);
                }
                if (!e && b.param == "g_tNdFetchTransparencyMap") e = glass_alpha();
                // U3: a PS3 material without a colour map that sets g_colorTint1 (the Lab block-mesh materials
                // lab-multi-*, and Ruins' lava surface) multiplies 1.0 * g_colorTint1 on PS3; flat-color (128/255 sRGB
                // = 0.215 linear) darkened every block ~5x near black. Bind flat-white (1.0) so g_colorTint1 stays exact.
                const bool tinted_no_color = !g_u2 && opt.fixes && !pe->twin && b.param == "g_tNdFetchColor1Map" &&
                                             !own_get("color") && bg::param(pe->ps3params, "g_colorTint1") != nullptr;
                if (!e) e = flat_texture(((opt.sky || opt.fixes) && detail_layer) || diffuse_mask_slot || tinted_no_color ? std::optional<std::string>("white") : role, b.param);
                mw.binds.push_back({b.param, b.shrt, b.full, e});
            }
            if ((opt.sky || opt.fixes)) own_leak = own;
            const auto &feats = rec0.feats;
            auto has_feat = [&](const char *f) { return std::find(feats.begin(), feats.end(), f) != feats.end(); };
            // the sky converter: blend-map polarity (PS3 program (1 - map) vs a template without INVERT_BLEND_MAP: an
            // inverted copy of the blend texture), and a blend factor the PS3 program takes from one channel of another
            // texture (a grey BC1 of that channel) or from vertex colour only (softness 1000)
            // U3, the other way round: a template that inverts its blend map (BLEND_FACTOR_INVERT_BLEND_MAP) on a PS3 program
            // that blends by the map as it is gets the inverted copy as well, so the template's inversion gives the PS3
            // factor back. Retail sets the feature exactly where the PS3 program inverts (409 of 411 inverting twins, 2667
            // of 2796 straight ones, the rest misses of the polarity reader); Sanctuary's moss walls drew moss where ND
            // painted brick on 51 such templates. Not for a texture twin (retail's own material for these textures), and
            // only for a '-blend' map the program shows no other sign of inverting: the second technique pass's
            // reciprocal 'RCP H.x, H' (all 15 straight-read twins with it are inverted in retail). Of the 6345 retail
            // twins this leaves (a '-blend' map, read straight, no reciprocal), 6317 have no INVERT_BLEND_MAP
            const bool inv_tpl = !g_u2 && opt.fixes && !pe->twin && has_feat("BLEND_FACTOR_INVERT_BLEND_MAP") && fp::material_polarity(progs, n) == "non" &&
                                 !fp::program_tokens(progs, n).count("@2:RCP H.x, H");
            const bool inv_ps3 = (opt.sky || opt.fixes) && has_feat("BLEND_FACTOR_USE_BLEND_MAP_AND_VERTEX_COLOR") && !has_feat("BLEND_FACTOR_INVERT_BLEND_MAP") &&
                                 fp::material_polarity(progs, n) == "inv";
            if (inv_tpl || inv_ps3)
                for (auto &bd : mw.binds) {
                    if (bd.param != "g_tNdFetchBlendMap" || !bd.e) continue;
                    const std::string s_ = std::regex_replace(short_of(bd.e->full), HT2, "");
                    if (!inv_ps3) {
                        std::string sl_ = s_;
                        for (char &c : sl_) c = char(std::tolower((unsigned char)c));
                        if (!has(sl_, "-blend")) continue;
                    }
                    const PakTexture *t3_ = ps3tex_get(s_);
                    if (!t3_ || has(s_, "generated/u3mp/flat-")) continue;
                    const std::string sinv = ends_with(s_, ".tga") ? s_.substr(0, s_.size() - 4) + "-polinv.tga" : s_ + "-polinv";
                    const TexP einv = convert_ps3_texture(*t3_, cook_prefix() + sinv + "/" + u3::fmt("%016llX", (unsigned long long)sidu(sinv)) + ".ndb", sinv, 3,
                                                          std::nullopt, true);
                    if (einv) {
                        bd.e = einv;
                        made_from[einv->full] = s_;
                    }
                }
            // a hard-edge PS3 layer blend (f = sat(100 map + v), no softness divide: the 'hardedge' / rubble / rough-wood
            // programs, whose retail twins have no BLEND_FACTOR_SOFTNESS) on a template with a softness: softness 0, the
            // same hard edge. The template default (1) or the PS3 constant the program does not use (Gompa's rubble slab
            // 0.06) mixed both layers into a pale grey where PS3 shows the dark rubble layer
            if (opt.fixes && has_feat("BLEND_FACTOR_USE_BLEND_MAP_AND_VERTEX_COLOR") && has_feat("BLEND_FACTOR_SOFTNESS") && fp::hard_blend(progs, n))
                soft_override[n] = 0.0;
            // the PS3 layer-blend vertex program raises the vertex colour to the material's blend offset when that is not 1
            // (the retail twins of such materials carry BLEND_FACTOR_OFFSET); on a template without that feature the vertex
            // colour is written raised to it (Gompa's Garuda statue, offset 1.54: unraised, its moss layer hid the carving)
            if (opt.fixes && has_feat("BLEND_FACTOR_USE_BLEND_MAP_AND_VERTEX_COLOR") && !has_feat("BLEND_FACTOR_OFFSET") && fp::vc_blend_pow(progs, n))
                if (const std::vector<double> *bo = bg::param(pe->ps3params, "g_blendSoftness_blendOffset_linearBlendOffset");
                    bo && bo->size() >= 2 && (*bo)[1] > 0 && (*bo)[1] != 1.0)
                    vc_pow[n] = (*bo)[1];
            if ((opt.sky || opt.fixes) && has_feat("BLEND_FACTOR_USE_BLEND_MAP_AND_VERTEX_COLOR"))
                for (auto &bd : mw.binds) {
                    if (bd.param != "g_tNdFetchBlendMap" || !bd.e || !has(bd.e->full, "generated/u3mp/flat-")) continue;
                    const auto bs = fp::blend_source(progs, n);
                    if (!bs) continue;
                    if (bs->vc_only) {
                        if (has_feat("BLEND_FACTOR_SOFTNESS")) soft_override[n] = 1000.0;
                        continue;
                    }
                    std::vector<const PakTexture *> t3s;
                    for (const PakTexture &t : ps3_textures)
                        if (ends_with(t.path, "/" + bs->full)) t3s.push_back(&t);
                    if (t3s.size() != 1) continue;
                    const bool inv_ = (bs->pol == "inv") != has_feat("BLEND_FACTOR_INVERT_BLEND_MAP");
                    static const std::regex HT3(R"(/[0-9A-F]{16}\.ndb$)");
                    const std::string s0_ = std::regex_replace(bs->full, HT3, "");
                    std::string stem = s0_.substr(s0_.rfind('/') == std::string::npos ? 0 : s0_.rfind('/') + 1);
                    if (ends_with(stem, ".tga")) stem = stem.substr(0, stem.size() - 4);
                    const std::string sb_ = "art/generated/u3mp/b104/" + stem + "-" + bs->chan + "blend" + (bs->gamma ? "-lin" : "") + (inv_ ? "-inv" : "") + ".tga";
                    const std::string path_ = cook_prefix() + sb_ + "/" + u3::fmt("%016llX", (unsigned long long)sidu(sb_)) + ".ndb";
                    TexP eb_;
                    if (auto te = tex_entries.find(path_.substr(0, path_.size() - 4)); te != tex_entries.end()) eb_ = te->second;
                    else {
                        const auto dv = fp::derive_texels(p, *t3s[0], bs->chan, bs->gamma, inv_);
                        if (!dv) continue;
                        const auto &[tl_, w_, h_, mp_] = *dv;
                        const uint32_t hsh_ = sidu(after_prefix(path_));
                        eb_ = add_texture_desc(path_, desc_bytes(hsh_, 1, 0x47, 0x01000000, mp_, w_, h_, 3), tl_, gtex_bytes(hsh_, 0x400, 4));
                    }
                    bd.e = eb_;
                    made_from[eb_->full] = s0_;
                }
            // U3: a PS3 layer colour tint / brightness (and lost layer-1 vertex tint) on a fallback template without
            // COLOR_<d>_APPLY_COLOR_TINT (e.g. sand layer on horse-cliff-rock-two-layer-sand-slope-*): bake the linear
            // tint into a cached sRGB copy of Color<d>Map (BC1; BC3 when the template uses the map's alpha for its transparency
            // or a mask). A template that reads its specular mask from the same map gets the mask tinted as well: the
            // specular strength takes the factor back below (tint_mask, by the baked map and its factors)
            const bool transp = std::any_of(feats.begin(), feats.end(), [](const std::string &x) { return starts_with(x, "TRANSPARENCY_"); });
            if (!g_u2 && opt.fixes && rec0.shader == "prime-shader.fx") {
                for (int d = 1; d <= 2; d++) {
                    const std::string ds = std::to_string(d);
                    const PakTexture *crust = d == 1 && flow_crust.count(n) ? ps3tex_get(own["trans"][0]) : nullptr;
                    if (has_feat(("COLOR_" + ds + "_APPLY_COLOR_TINT").c_str()) && !crust) continue;
                    const bool alpha = transp || has_feat(("COLOR_4_APPLY_MASK_COLOR_MAP_" + ds + "_A").c_str()) || has_feat(("COLOR_5_APPLY_MASK_COLOR_MAP_" + ds + "_A").c_str());
                    const std::vector<double> *t3p = bg::param(pe->ps3params, "g_colorTint" + ds);
                    const std::vector<double> *b3p = bg::param(pe->ps3params, "g_colorBrightness" + ds);
                    const bool vt1 = d == 1 && !pe->twin && vcol_tint.count(n) && !has_feat("COLOR_1_APPLY_VERTEX_TINT") && !has_feat("COLOR_3_APPLY_VERTEX_TINT");
                    if (!t3p && !b3p && !vt1) continue;
                    const double br = b3p && !b3p->empty() ? (*b3p)[0] : 1.0;
                    double mR = (t3p && t3p->size() >= 1 ? (*t3p)[0] : 1.0) * br;
                    double mG = (t3p && t3p->size() >= 2 ? (*t3p)[1] : 1.0) * br;
                    double mB = (t3p && t3p->size() >= 3 ? (*t3p)[2] : 1.0) * br;
                    if (vt1) {
                        const auto &vt = vcol_tint.at(n);
                        mR *= vt[0];
                        mG *= vt[1];
                        mB *= vt[2];
                    }
                    if (crust && has_feat("COLOR_1_APPLY_COLOR_TINT")) mR = mG = mB = 1.0;
                    if (!crust && std::fabs(mR - 1.0) <= 0.02 && std::fabs(mG - 1.0) <= 0.02 && std::fabs(mB - 1.0) <= 0.02) continue;
                    const std::string cslot = "g_tNdFetchColor" + ds + "Map";
                    for (auto &bd : mw.binds) {
                        if (bd.param != cslot || !bd.e) continue;
                        const std::string s_ = std::regex_replace(short_of(bd.e->full), HT2, "");
                        if (has(s_, "generated/u3mp/")) continue;
                        const PakTexture *t3_ = ps3tex_get(s_);
                        if (!t3_) continue;
                        std::string stem = s_.substr(s_.rfind('/') == std::string::npos ? 0 : s_.rfind('/') + 1);
                        if (ends_with(stem, ".tga")) stem = stem.substr(0, stem.size() - 4);
                        const std::string st_ = u3::fmt("art/generated/u3mp/tint/%s-t%d-%d-%d%s.tga", stem.c_str(), int(std::nearbyint(mR * 1000.0)),
                                                        int(std::nearbyint(mG * 1000.0)), int(std::nearbyint(mB * 1000.0)), crust ? "x" : alpha ? "a" : "");
                        const std::string path_ = cook_prefix() + st_ + "/" + u3::fmt("%016llX", (unsigned long long)sidu(st_)) + ".ndb";
                        TexP et_;
                        if (auto te = tex_entries.find(path_.substr(0, path_.size() - 4)); te != tex_entries.end()) et_ = te->second;
                        else {
                            bool bc3 = false;
                            const auto tv = fp::tint_texels(p, *t3_, mR, mG, mB, alpha, bc3, crust);
                            if (!tv) continue;
                            const auto &[tl_, w_, h_, mp_] = *tv;
                            const uint32_t hsh_ = sidu(after_prefix(path_));
                            et_ = add_texture_desc(path_, desc_bytes(hsh_, 1, bc3 ? 0x4e : 0x48, 0x010f0000, mp_, w_, h_, 3), tl_, gtex_bytes(hsh_, 0x400, bc3 ? 5 : 4));
                        }
                        baked[et_->full] = {bd.e->full, {mR, mG, mB}};
                        made_from[et_->full] = s_;
                        bd.e = et_;
                    }
                }
            }
            const size_t sl = n.rfind('/');
            if (sl == std::string::npos && !g_u2) throw Stop("IndexError: material name without a directory");
            // U2: the unnamed facility-multi material gets a key of the usual 'dir:variant' form
            const std::string k3 = sl != std::string::npos ? n.substr(0, sl) + ":" + n.substr(sl + 1) : "levels/u2-unnamed:" + (n.empty() ? std::string("material") : n);
            const std::string u8k = bg::utf8_of(k3);
            const std::string hx = md5_hex(Bytes(u8k.begin(), u8k.end()));
            mw.name = k3 + "," + hx.substr(0, 8) + "-" + hx.substr(8, 4) + "-" + hx.substr(12, 4) + "-" + hx.substr(16, 4) + "-" + hx.substr(20, 12) + "," + rec0.shader;
            approx();   // a template material re-bound to the PS3 material's textures
        }
        if (!pe->ps3params.empty()) {
            // PS3 params the template has no slot for
            bool miss = false;
            for (const auto &[k, v] : pe->ps3params)
                miss = miss || std::none_of(mw.rec.params.begin(), mw.rec.params.end(), [&](const MatParam &mp) { return mp.name == k; });
            if (miss && !pe->exact) approx();
            // the PS3 material's own constants overwrite the template's; a packed name ('g_fUvScale_fUv2Scale': one float
            // per part) is matched part by part, so packed PS3 values reach split template slots and the other way round
            const std::map<std::string, double> parts3 = packed_parts(pe->ps3params);
            for (MatParam &mp : mw.rec.params) {
                const std::vector<double> *v3 = bg::param(pe->ps3params, mp.name);
                if (!v3) {
                    const std::vector<std::string> pn = name_parts(mp.name);
                    const size_t nold = mp.vals.size() / 4;
                    Bytes nv;
                    bool any = false;
                    for (size_t j = 0; j < nold; j++) {
                        auto pi = j < pn.size() ? parts3.find(pn[j]) : parts3.end();
                        if (pi != parts3.end()) {
                            put32(nv, f32b(pi->second));
                            any = true;
                        } else
                            put32(nv, quiet(rd32le(mp.vals, 4 * j)));
                    }
                    if (any) mp.vals = nv;
                    continue;
                }
                const size_t nold = mp.vals.size() / 4;
                Bytes nv;
                for (size_t j = 0; j < nold; j++) {
                    if (j < v3->size()) put32(nv, f32b((*v3)[j]));
                    else put32(nv, quiet(rd32le(mp.vals, 4 * j)));
                }
                mp.vals = nv;
            }
        }
        if (auto nb = noodler_blue.find(n); nb != noodler_blue.end())   // its blue moved into the brightness
            for (MatParam &mp : mw.rec.params)
                if (mp.name == "Water_Brightness") set_first_float(mp.vals, double(as_float(rd32le(mp.vals, 0))) * nb->second);
        if (opt.fixes && !pe->exact && rec0.shader == "prime-shader.fx") {
            // a template's motion the PS3 material does not have stays still: its UV scroll speeds, oscillating UV
            // distortion and tilt velocities are 0 unless the PS3 material sets that constant itself
            const std::map<std::string, double> parts3 = packed_parts(pe->ps3params);
            for (MatParam &mp : mw.rec.params)
                if (motion_param(mp.name) && !bg::param(pe->ps3params, mp.name) && !parts3.count(mp.name)) {
                    const size_t nold = mp.vals.size() / 4;
                    Bytes nv;
                    for (size_t j = 0; j < nold; j++) put32(nv, f32b(0.0));
                    mp.vals = nv;
                }
        }
        if (g_u2 && !pe->exact && !pe->twin) {
            const size_t sl_ = n.rfind('/');
            const bool samefile = pe->key.substr(0, pe->key.find(':')) == (sl_ == std::string::npos ? n : n.substr(0, sl_));
            std::string nl = n;
            for (char &c : nl) c = char(std::tolower((unsigned char)c));
            const bool surf_sh = starts_with(rec0.shader, "color-") || rec0.shader == "color.fx" || starts_with(rec0.shader, "blend-") ||
                                 rec0.shader == "blend.fx" || starts_with(rec0.shader, "leaf-") || rec0.shader == "leaf.fx";
            if (!samefile && !has(nl, "sky") && surf_sh) {
                static const std::regex U2_EMISSIVE("lamp|light|fire|glow|neon|lava|candle|torch|screen|incand|emissive|bulb|sign|flame|ember|sun");
                const bool emissive = std::regex_search(nl, U2_EMISSIVE);
                const bool bp_ao = std::find(rec0.feats.begin(), rec0.feats.end(), "BP_AMBIENT_ENVIRONMENT") != rec0.feats.end();
                const bool has_env3 = pe->has_roles && std::find(pe->roles.begin(), pe->roles.end(), "env") != pe->roles.end();
                bool non_prop_spec = false;
                if (bp_ao)
                    for (const auto &bd : mw.binds)
                        if (bd.param == "g_tSpecMaskMap" && bd.e) {
                            std::string fl = bd.e->full;
                            for (char &c : fl) c = char(std::tolower((unsigned char)c));
                            non_prop_spec = !has(fl, "-property.");
                        }
                auto u2_def = [&](const std::string &pn) -> std::optional<double> {
                    if (non_prop_spec) {
                        if (pn == "g_bpAOBias") return 1.0;
                        if (pn == "g_bpAOContrast" || pn == "g_bpMetallicBias" || pn == "g_bpMetallicContrast") return 0.0;
                    }
                    if (!has_env3 && pn == "g_fSpecularScaleEnvMap") return 0.0;
                    if (pn == "g_cDiffuse" || pn == "g_cDiffuse2" || pn == "g_cBlendColor" || pn == "g_fDiffuseScale" || pn == "g_fDiffuse2Scale" ||
                        pn == "g_fUvScale" || pn == "g_fUvScale2" || pn == "g_fUv2Scale" || pn == "g_fBlendUvScale" || pn == "g_fBlend2ndUvScale" ||
                        pn == "g_fDetailScale")
                        return 1.0;
                    if (starts_with(pn, "g_fTimeScroll")) return 0.0;
                    if (!emissive && (pn == "g_fIncandescenceStrength" || pn == "g_fIncandescenceMaskStength" || pn == "g_fIncandescenceMaskStrength"))
                        return 0.0;
                    return std::nullopt;
                };
                const std::map<std::string, double> parts3 = packed_parts(pe->ps3params);
                for (MatParam &mp : mw.rec.params) {
                    const size_t nold = mp.vals.size() / 4;
                    if (!nold) continue;
                    if (bg::param(pe->ps3params, mp.name)) continue;
                    const std::vector<std::string> pn = name_parts(mp.name);
                    if (pn.size() > 1) {
                        Bytes nv;
                        bool any = false;
                        for (size_t j = 0; j < nold; j++) {
                            if (j < pn.size() && !parts3.count(pn[j])) {
                                if (const auto dv = u2_def(pn[j])) {
                                    put32(nv, f32b(*dv));
                                    any = true;
                                    continue;
                                }
                            }
                            put32(nv, quiet(rd32le(mp.vals, 4 * j)));
                        }
                        if (any) mp.vals = nv;
                    } else if (!parts3.count(mp.name)) {
                        if (const auto dv = u2_def(mp.name)) {
                            Bytes nv;
                            for (size_t j = 0; j < nold; j++) put32(nv, j < 3 ? f32b(*dv) : quiet(rd32le(mp.vals, 4 * j)));
                            mp.vals = nv;
                        }
                    }
                }
            }
        }
        if ((opt.sky || opt.fixes)) {
            // a template that draws specular without a spec-map slot: the PS3 spec terms scaled by the PS3 mask mean
            const auto &feats = rec0.feats;
            bool slot = false;
            for (const auto &bd : mw.binds) slot = slot || bd.param == "g_tNdFetchColor4Map" || bd.param == "g_tNdFetchMask4Map";
            // U3: retail keeps every PS3 specular constant as it is (4212 of 4245 twins); the scale stands in for a missing
            // mask only. An exact twin keeps its own, and so does a template that masks its specular otherwise (a mask
            // slot of layer 5 / 6, a colour-map channel mask, a black spec layer): scaled on top of that mask the
            // specular came out at a tenth (san-alabasterblocks-streak 1 -> 0.09)
            bool masked = false;
            if (!g_u2) {
                for (const auto &bd : mw.binds) masked = masked || bd.param == "g_tNdFetchMask5Map" || bd.param == "g_tNdFetchMask6Map" || bd.param == "g_tNdFetchColor5Map";
                for (const std::string &x : feats)
                    masked = masked || ((starts_with(x, "COLOR_4_") || starts_with(x, "COLOR_5_") || starts_with(x, "COLOR_6_")) && (has(x, "_APPLY_MASK") || ends_with(x, "_BLACK")));
                masked = masked || pe->exact;
            }
            const bool spec4 = std::find(feats.begin(), feats.end(), "FINAL_COLOR_ADD_SPECULAR_LIGHT") != feats.end();
            const bool nospec0 = !g_u2 && opt.fixes && !pe->exact && !pe->twin && rec0.shader == "prime-shader.fx" && fp::no_specular(progs, n);
            if (nospec0 && spec4) {
                for (MatParam &mp : mw.rec.params)
                    if (mp.name == "g_specularBrightness" || mp.name == "g_specularEnvironmentStrength" || mp.name == "g_specularSecondLobeBrightness")
                        set_first_float(mp.vals, 0.0);
            }
            auto has_f = [&](const std::string &x) { return std::find(feats.begin(), feats.end(), x) != feats.end(); };
            double tint6_luma = 1.0;
            if (!g_u2 && opt.fixes && !pe->exact && !pe->twin && rec0.shader == "prime-shader.fx" && spec4 && !nospec0 && !has_f("COLOR_6_APPLY_COLOR_TINT")) {
                const std::vector<double> *t6 = bg::param(pe->ps3params, "g_colorTint6");
                const std::vector<double> *b6 = bg::param(pe->ps3params, "g_colorBrightness6");
                if (t6 || b6) {
                    const double r6 = t6 && t6->size() >= 1 ? (*t6)[0] : 1.0;
                    const double g6 = t6 && t6->size() >= 2 ? (*t6)[1] : 1.0;
                    const double bl6 = t6 && t6->size() >= 3 ? (*t6)[2] : 1.0;
                    const double br6 = b6 && !b6->empty() ? (*b6)[0] : 1.0;
                    tint6_luma = (0.2126 * r6 + 0.7152 * g6 + 0.0722 * bl6) * br6;
                }
            }
            bool applied_t6 = false, calibrated = false;
            // the factor that takes a baked layer tint out of the specular masks the template reads from the baked maps
            auto tint_mask = [&]() {
                double sum = 0;
                int cnt = 0;
                for (const std::string &x : feats) {
                    static const std::regex MC(R"(^COLOR_[45]_APPLY_MASK_COLOR_MAP_([12])_([RGB])$)");
                    std::smatch mm;
                    if (!std::regex_match(x, mm, MC)) continue;
                    double f = 1.0;
                    for (const auto &bd : mw.binds)
                        if (bd.param == "g_tNdFetchColor" + mm[1].str() + "Map" && bd.e)
                            if (auto bk = baked.find(bd.e->full); bk != baked.end()) f = bk->second.rgb[mm[2].str() == "R" ? 0 : mm[2].str() == "G" ? 1 : 2];
                    sum += 1.0 / std::max(f, 0.05);
                    cnt++;
                }
                return cnt ? sum / cnt : 1.0;
            };
            if (!g_u2 && opt.fixes && !pe->exact && !pe->twin && rec0.shader == "prime-shader.fx" && spec4 && !slot && !nospec0) {
                // U3: calibrate g_specularBrightness when PS3 masks specular by colour-map channels (e.g. R*G) and/or
                // g_colorTint6, and the PS4 template has a different colour-map mask channel set (0, 1, 2, or 3 channels)
                // or lacks COLOR_6_APPLY_COLOR_TINT: scale by (M_ps3 * tint6_luma) / M_ps4 to match PS3 1:1
                auto has_bind = [&](const std::string &bp) {
                    return std::any_of(mw.binds.begin(), mw.binds.end(), [&](const auto &bd) { return bd.param == bp; });
                };
                const auto cmasks = fp::colour_spec_mask(progs, n);
                if (!cmasks.empty() && !fp::mask_scale(progs, n)) {
                    double rsum = 0;
                    int rcnt = 0;
                    static const std::regex MCM(R"(^COLOR_([45])_APPLY_MASK_COLOR_MAP_([12])_([RGB])$)");
                    for (const fp::ColourSpecMask &cm : cmasks) {
                        if (cm.full.empty()) continue;
                        std::string c3s;
                        c3s += cm.c1;
                        if (cm.c2) c3s += cm.c2;
                        if (cm.c3) c3s += cm.c3;
                        const double m3 = fp::colour_mask_mean_channels(p, cm.full, c3s, cm.gamma);
                        if (!std::isfinite(m3)) continue;
                        const std::string sp = cm.layer == 1 ? "COLOR_4_" : "COLOR_5_";
                        if (has_f(sp + "BLACK") || has_bind("g_tNdFetchMask6Map") ||
                            (cm.layer == 1 ? (has_bind("g_tNdFetchMask4Map") || has_bind("g_tNdFetchColor4Map"))
                                           : (has_bind("g_tNdFetchMask5Map") || has_bind("g_tNdFetchColor5Map"))))
                            continue;
                        std::map<int, std::string> ch4;
                        for (const std::string &x : feats) {
                            std::smatch mm;
                            if (!std::regex_match(x, mm, MCM)) continue;
                            if ((mm[1].str() == "4" ? 1 : 2) != cm.layer) continue;
                            const int src_l = std::stoi(mm[2].str());
                            const char c = mm[3].str()[0];
                            ch4[src_l] += (c == 'R' ? 'x' : c == 'G' ? 'y' : 'z');
                        }
                        double m4 = 1.0;
                        bool ok4 = true;
                        for (const auto &[src_l, chs] : ch4) {
                            const std::string cslot = "g_tNdFetchColor" + std::to_string(src_l) + "Map";
                            std::string f4;
                            for (const auto &bd : mw.binds)
                                if (bd.param == cslot && bd.e) { f4 = bd.e->full; break; }
                            if (f4.empty()) { ok4 = false; break; }
                            const auto bk = baked.find(f4);   // a baked layer tint: the mean of the map it was made from, times its factors
                            double v4 = fp::colour_mask_mean_channels(p, bk == baked.end() ? f4 : bk->second.full, chs, cm.gamma);
                            for (char c : chs)
                                if (bk != baked.end()) v4 *= bk->second.rgb[c == 'x' ? 0 : c == 'y' ? 1 : 2];
                            if (!std::isfinite(v4) || v4 <= 1e-6) { ok4 = false; break; }
                            m4 *= v4;
                        }
                        if (ok4 && m4 > 1e-6) {
                            rsum += (m3 * tint6_luma) / m4;
                            rcnt++;
                        }
                    }
                    if (rcnt > 0) {
                        applied_t6 = calibrated = true;
                        const double sc = rsum / double(rcnt);
                        if (std::isfinite(sc) && sc > 0 && std::fabs(sc - 1.0) > 0.02)
                            for (MatParam &mp : mw.rec.params)
                                if (mp.name == "g_specularBrightness" || mp.name == "g_specularEnvironmentStrength" || mp.name == "g_specularSecondLobeBrightness")
                                    set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) * sc));
                    }
                }
            }
            if (spec4 && !slot && !masked) {
                const auto sc = fp::mask_scale(progs, n);
                if (sc && std::fabs(*sc - 1.0) > 1e-4)
                    for (MatParam &mp : mw.rec.params)
                        if (mp.name == "g_specularBrightness" || mp.name == "g_specularEnvironmentStrength" || mp.name == "g_specularSecondLobeBrightness")
                            set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) * *sc));
            }
            if (const double sc = !baked.empty() && spec4 && !calibrated ? tint_mask() : 1.0; std::fabs(sc - 1.0) > 0.02)
                for (MatParam &mp : mw.rec.params)
                    if (mp.name == "g_specularBrightness" || mp.name == "g_specularEnvironmentStrength" || mp.name == "g_specularSecondLobeBrightness")
                        set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) * sc));
            // U3: lost COLOR_6_APPLY_COLOR_TINT and/or SPECULAR_LIGHT_APPLY_METALNESS on a fallback template:
            // on PS3, metalness scales specular & env reflection by lerp(1, diffuse_linear, metalness) and colorTint6
            // multiplies layer 6 on top of any spec mask; without them dark bronze/metal ceilings turn into bright mirrors
            if (!g_u2 && opt.fixes && !pe->exact && !pe->twin && rec0.shader == "prime-shader.fx" && spec4 && !nospec0) {
                double extra_sc = 1.0;
                if (!applied_t6 && std::fabs(tint6_luma - 1.0) > 0.02 && tint6_luma > 0) extra_sc *= tint6_luma;
                if (!has_f("SPECULAR_LIGHT_APPLY_METALNESS")) {
                    const std::vector<double> *mp3 = bg::param(pe->ps3params, "g_specularMetalness");
                    const double met = mp3 && !mp3->empty() ? std::min(std::max((*mp3)[0], 0.0), 1.0) : 0.0;
                    if (met > 0.05) {
                        std::string f1;
                        for (const auto &bd : mw.binds)
                            if (bd.param == "g_tNdFetchColor1Map" && bd.e) { f1 = bd.e->full; break; }
                        if (!f1.empty()) {
                            const double r1 = fp::channel_mean(p, f1, 'x', true);
                            const double g1 = fp::channel_mean(p, f1, 'y', true);
                            const double b1 = fp::channel_mean(p, f1, 'z', true);
                            if (std::isfinite(r1) && std::isfinite(g1) && std::isfinite(b1)) {
                                const double luma1 = std::min(std::max(0.2126 * r1 + 0.7152 * g1 + 0.0722 * b1, 0.0), 1.0);
                                extra_sc *= (1.0 - met) + met * luma1;
                            }
                        }
                    }
                }
                if (std::isfinite(extra_sc) && extra_sc > 0 && std::fabs(extra_sc - 1.0) > 0.02)
                    for (MatParam &mp : mw.rec.params)
                        if (mp.name == "g_specularBrightness" || mp.name == "g_specularEnvironmentStrength" || mp.name == "g_specularSecondLobeBrightness")
                            set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) * extra_sc));
            }
            if (!g_u2 && opt.fixes && !pe->exact && rec0.shader == "prime-shader.fx") {
                // U3: a PS3 '-detail' map the program multiplies straight into a colour layer (colour * tint * brightness *
                // detail) on a template that binds the colour map but has no slot for the detail: the layer's brightness
                // is set for the darkening detail (Fort's stone ground: 5 on a dark erosion map), so without the detail
                // it is scaled by the detail's mean as the PS3 sampler reads it (the same average brightness)
                auto leaf = [](const std::string &full) {
                    const size_t e = full.size() >= 4 && full.compare(full.size() - 4, 4, ".ndb") == 0 ? full.rfind('/') : full.size();
                    const size_t a = e == std::string::npos || e == 0 ? std::string::npos : full.rfind('/', e - 1);
                    return full.substr(a == std::string::npos ? 0 : a + 1, (e == std::string::npos ? full.size() : e) - (a == std::string::npos ? 0 : a + 1));
                };
                auto bound = [&](const std::string &lf) -> std::string {   // the parameter that binds texture 'lf'
                    for (const auto &bd : mw.binds)
                        if (bd.e && bd.e->path.find("/" + lf + "/") != std::string::npos) return bd.param;
                    return std::string();
                };
                static const std::regex COLN(R"(^g_tNdFetchColor(\d)Map$)");
                std::set<std::string> scaled;
                for (const fp::DetailOnColour &dc : fp::detail_on_colour(progs, n)) {
                    std::smatch cm;
                    if (dc.colour.empty()) continue;
                    const std::string cp = bound(leaf(dc.colour));
                    if (!bound(leaf(dc.detail)).empty() || !std::regex_match(cp, cm, COLN)) continue;
                    const std::string bp = "g_colorBrightness" + cm[1].str();
                    if (scaled.count(bp)) continue;
                    const double v = fp::channel_mean(p, dc.detail, dc.chan, dc.gamma);
                    if (!std::isfinite(v) || v <= 0) continue;
                    for (MatParam &mp : mw.rec.params)
                        if (mp.name == bp) {
                            set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) * v));
                            scaled.insert(bp);
                        }
                }
                // U3: the same lost detail on a template whose tint-only layer d (COLOR_d_APPLY_COLOR_TINT without a colour
                // map or mask: it multiplies the whole colour) carries the PS3 g_colorBrightness<d> that the program
                // multiplies with the detail: that brightness alone drew Fort co-op's moss-covered seawall at twice its
                // colour instead of the PS3 colour * 2 * erosion detail (3.7 times as bright). Scaled by the detail's mean
                auto feat = [&](const std::string &x) { return std::find(feats.begin(), feats.end(), x) != feats.end(); };
                int tl = 0;
                for (int d = 1; d <= 3 && tl >= 0; d++) {
                    const std::string c = "COLOR_" + std::to_string(d) + "_APPLY_";
                    if (feat(c + "COLOR_TINT") && !feat(c + "COLOR_MAP") && !feat(c + "MASK_TEXTURE") && bg::param(pe->ps3params, "g_colorBrightness" + std::to_string(d)))
                        tl = tl ? -1 : d;   // (two such layers: unclear which one)
                }
                if (scaled.empty() && tl > 0)
                    for (const fp::DetailOnColour &dc : fp::detail_on_colour(progs, n)) {
                        if (!bound(leaf(dc.detail)).empty()) continue;
                        const double v = fp::channel_mean(p, dc.detail, dc.chan, dc.gamma);
                        if (!std::isfinite(v) || v <= 0) continue;
                        const std::string bp = "g_colorBrightness" + std::to_string(tl);
                        for (MatParam &mp : mw.rec.params)
                            if (mp.name == bp) set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) * v));
                        break;
                    }
                // U3: lost post-blend '-detail' grime map (dc.colour empty, e.g. Ruins' streaks-002-detail with high
                // g_colorBrightness1/2) on a template without a tint-only layer: scale each diffuse colour layer's
                // g_colorBrightness<c> by the detail's linear mean so the surface does not overexpose
                if (!g_u2 && scaled.empty() && tl <= 0)
                    for (const fp::DetailOnColour &dc : fp::detail_on_colour(progs, n)) {
                        if (!dc.colour.empty() || !bound(leaf(dc.detail)).empty()) continue;
                        const double v = fp::channel_mean(p, dc.detail, dc.chan, dc.gamma);
                        if (!std::isfinite(v) || v <= 0) continue;
                        for (int c : {1, 2}) {
                            const std::string bp = "g_colorBrightness" + std::to_string(c);
                            for (MatParam &mp : mw.rec.params)
                                if (mp.name == bp) set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) * v));
                        }
                        break;
                    }
                // U3: the detail kept in a mask slot but the tint of its layer lost: see grime_tint
                std::vector<std::string> pnames;
                for (const MatParam &mp : mw.rec.params) pnames.push_back(mp.name);
                const GrimeTint gt = grime_tint(*pe, pnames);
                for (int c : gt.layers)
                    for (MatParam &mp : mw.rec.params) {
                        if (mp.name == "g_colorBrightness" + std::to_string(c))
                            set_first_float(mp.vals, py_round5(double(bg::param(pe->ps3params, mp.name) ? as_float(rd32le(mp.vals, 0)) : 1.0f) * gt.b));
                        if (mp.name == "g_colorTint" + std::to_string(c)) {
                            const bool own = bg::param(pe->ps3params, mp.name) != nullptr;
                            Bytes nv;
                            for (size_t j = 0; j + 4 <= mp.vals.size(); j += 4)
                                put32(nv, j / 4 < 3 ? f32b(py_round5(double(own ? as_float(rd32le(mp.vals, j)) : 1.0f) * gt.t[j / 4])) : quiet(rd32le(mp.vals, j)));
                            mp.vals = nv;
                        }
                    }
                // U3: lost COLOR_1_APPLY_VERTEX_TINT on a template with COLOR_1_APPLY_COLOR_TINT (Oasis boulders:
                // brightness 5 on dark pow(vcol, 2.2) ~0.13): scale g_colorBrightness1 / g_colorTint1 by the mean tint
                if (!pe->twin && vcol_tint.count(n) && !feat("COLOR_1_APPLY_VERTEX_TINT") && !feat("COLOR_3_APPLY_VERTEX_TINT") && feat("COLOR_1_APPLY_COLOR_TINT")) {
                    const auto &vt = vcol_tint.at(n);
                    const double avg = (vt[0] + vt[1] + vt[2]) / 3.0;
                    if (avg > 1e-4 && std::fabs(avg - 1.0) > 0.02) {
                        for (MatParam &mp : mw.rec.params) {
                            if (mp.name == "g_colorBrightness1")
                                set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) * avg));
                            if (mp.name == "g_colorTint1") {
                                Bytes nv;
                                for (size_t j = 0; j + 4 <= mp.vals.size(); j += 4)
                                    put32(nv, j / 4 < 3 ? f32b(py_round5(double(as_float(rd32le(mp.vals, j))) * (vt[j / 4] / avg))) : quiet(rd32le(mp.vals, j)));
                                mp.vals = nv;
                            }
                        }
                    }
                }
            }
            // U3: a template whose maps fade out with the distance, on a PS3 material whose maps do not: never
            if (!g_u2 && opt.fixes && !pe->exact && !pe->twin && !bg::param(pe->ps3params, "g_fadeDistanceEnd"))
                for (MatParam &mp : mw.rec.params)
                    if (mp.name == "g_fadeDistanceStart" || mp.name == "g_fadeDistanceEnd") set_first_float(mp.vals, mp.name == "g_fadeDistanceEnd" ? 2e6 : 1e6);
            if (flow_crust.count(n)) {
                const double k = (*bg::param(pe->ps3params, "g_flowMaskStrength"))[0];
                for (MatParam &mp : mw.rec.params) {
                    if (mp.name == "g_colorBrightness1") set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) * k));
                    if (mp.name == "g_blendSoftness_blendOffset_linearBlendOffset") set_first_float(mp.vals, 1.0);
                    if (uv_kept && (mp.name == "g_colorBrightness1" || starts_with(mp.name, "g_blendSoftness"))) (*uv_kept)[n].insert(mp.name);
                }
            }
            if (auto so = soft_override.find(n); so != soft_override.end())
                for (MatParam &mp : mw.rec.params)
                    if (mp.name == "g_blendSoftness_blendOffset_linearBlendOffset") set_first_float(mp.vals, so->second);
            // a PS3 overlay pair on a template overlay that scales UV 2: the PS3 program reads f[TEX0].zw unscaled unless
            // the material sets g_uvScale2 itself (copied above), so the template's own scale becomes 1
            if (ov_uvscale2.count(n) && !bg::param(pe->ps3params, "g_uvScale2"))
                for (MatParam &mp : mw.rec.params)
                    if (mp.name == "g_uvScale2") set_first_float(mp.vals, 1.0);
        }
        if (opt.fixes && !pe->exact && rec0.shader == "prime-shader.fx") {
            // the UV scales of a template follow its UV sets, the PS3 ones the UV slot the PS3 program samples a texture
            // with (f[TEX0].xy: g_uvScale1, f[TEX0].zw: g_uvScale2; 1 when the material does not set it). A template UV
            // set that scales its layers takes the PS3 scale of the PS3 textures bound to its layers, not the PS3 constant
            // of the same number: Village's dirt colour, on the template's UV 2, took the PS3 g_uvScale2 of 0.03 meant for
            // the large-scale dirt-noise map (f[TEX0].zw) and was drawn 33 times too large (a blurry floor)
            static const std::regex HTU(R"(/[0-9A-F]{16}(\.ndb)?(\.error)?$)");
            const auto tcoords = fp::texture_coords(progs, n);
            bool has_t0xy = false, has_t0zw = false;
            for (const auto &[full, cs] : tcoords) {
                has_t0xy = has_t0xy || cs.count("TEX0.xy") != 0;
                has_t0zw = has_t0zw || cs.count("TEX0.zw") != 0;
            }
            std::map<std::string, int> slot3;   // PS3 short -> 1 / 2 / 3 (one slot only), 0 unknown
            for (const auto &[full, cs] : tcoords) {
                const std::string s = std::regex_replace(short_of(full), HTU, "");
                int k = 0;
                if (cs.size() == 1 && *cs.begin() == "TEX0.xy") k = 1;
                else if (cs.size() == 1 && *cs.begin() == "TEX0.zw") k = 2;
                else if (!g_u2 && has_t0xy && has_t0zw && cs.size() == 1 && *cs.begin() == "TEX6.xy") k = 3;
                else if (!g_u2 && cs.count("TEX6.xy") && cs.count("TEX6.zw") && bg::param(pe->ps3params, "g_flowTimeIntervalInSecs")) k = 9;   // (flowing)
                auto [it, fresh] = slot3.emplace(s, k);
                if (!fresh && it->second != k) it->second = 0;
            }
            auto scale3 = [&](int k) {
                if (k == 9)   // the vertex program scales the flowing coordinates by the first UV scale of the main pass
                    for (const auto &[pn, pv] : pe->ps3params)
                        if (starts_with(pn, "g_uvScale") && !pv.empty()) return pv[0];
                const std::vector<double> *v = bg::param(pe->ps3params, "g_uvScale" + std::to_string(k));
                if (!v && k == 1) v = bg::param(pe->ps3params, "g_uvScale");
                return v && !v->empty() ? (*v)[0] : 1.0;
            };
            const auto &feats = rec0.feats;
            auto has_feat = [&](const std::string &f) { return std::find(feats.begin(), feats.end(), f) != feats.end(); };
            static const std::regex PSLOT(R"(^g_tNdFetch(Color|Normal|Mask|Detail|Overlay|OverlayControl)(\d)Map$)");
            std::map<int, std::set<double>> vote_col, vote_any;   // template UV set -> PS3 scales of its bound textures
            for (const auto &bd : mw.binds) {
                if (!bd.e) continue;
                const auto mf = g_u2 ? made_from.end() : made_from.find(bd.e->full);   // (a derived copy is read as its source)
                const auto si = slot3.find(mf != made_from.end() ? mf->second : std::regex_replace(short_of(bd.e->full), HTU, ""));
                if (si == slot3.end() || !si->second) continue;
                std::string pre;
                std::smatch pm;
                if (bd.param == "g_tNdFetchBlendMap") pre = "BLEND_FACTOR_USE_UV";
                else if (std::regex_match(bd.param, pm, PSLOT)) {
                    const std::string k = pm[1].str(), d = pm[2].str();
                    pre = k == "Color" ? "COLOR_" + d + "_COLOR_MAP_USE_UV" : k == "Normal" ? "NORMAL_" + d + "_NORMAL_MAP_USE_UV"
                        : k == "Mask" ? "COLOR_" + d + "_MASK_USE_UV" : k == "Detail" ? "NORMAL_" + d + "_DETAIL_MAP_USE_UV"
                        : k == "Overlay" ? "COLOR_" + d + "_OVERLAY_USE_UV" : "COLOR_" + d + "_OVERLAY_CONTROL_TEXTURE_USE_UV";
                } else
                    continue;
                int uv = 1;
                for (int d = 2; d <= 4; d++)
                    if (has_feat(pre + std::to_string(d)) || (has_feat(pre + "FLOW") && has_feat("UV_FLOW_USE_UV" + std::to_string(d)))) uv = d;
                const double s = scale3(si->second);
                vote_any[uv].insert(s);
                if (starts_with(bd.param, "g_tNdFetchColor")) vote_col[uv].insert(s);
            }
            // U3: the template's channels without a scale constant read the mesh's coordinates as they are. When the PS3
            // scales the colour maps on them (or, without one, all other maps on them) alike, the material's meshes get their
            // coordinates multiplied by that scale, and the channels with a constant divide by it
            double pre = 1.0;
            if (!g_u2 && opt.fixes) {
                std::set<double> cols, any;
                for (const auto &[uv, all] : vote_any) {
                    if (has_feat("UV_" + std::to_string(uv) + "_APPLY_SCALE") || has_feat("UV_" + std::to_string(uv) + "_USE_SET_1")) continue;
                    any.insert(all.begin(), all.end());
                    if (vote_col.count(uv)) cols.insert(vote_col.at(uv).begin(), vote_col.at(uv).end());
                }
                const std::set<double> &v = cols.empty() ? any : cols;
                if (v.size() == 1 && *v.begin() > 0 && std::fabs(*v.begin() - 1.0) > 0.01) uv_pre[n] = pre = *v.begin();
            }
            for (const auto &[uv, all] : vote_any) {
                const std::set<double> &v = vote_col.count(uv) ? vote_col.at(uv) : all;
                if (v.size() != 1 || !has_feat("UV_" + std::to_string(uv) + "_APPLY_SCALE")) continue;
                const std::string pn = "g_uvScale" + std::to_string(uv);
                for (MatParam &mp : mw.rec.params)
                    if (mp.name == pn) {
                        set_first_float(mp.vals, *v.begin());
                        if (!g_u2 && uv_kept) (*uv_kept)[n].insert(pn);
                    }
            }
            for (int d = 1; d <= 4 && pre != 1.0; d++) {
                const std::string uv = "UV_" + std::to_string(d), pn = "g_uvScale" + std::to_string(d);
                if (!has_feat(uv + "_APPLY_SCALE") || has_feat(uv + "_USE_SET_1")) continue;
                for (MatParam &mp : mw.rec.params)
                    if (mp.name == pn) {
                        set_first_float(mp.vals, py_round5(double(as_float(rd32le(mp.vals, 0))) / pre));
                        if (uv_kept) (*uv_kept)[n].insert(pn);
                    }
            }
        }
        matrec[n] = std::move(mw);
    }

    // ---------------- effects
    // U3: the face culling of a pass is byte +0x1d of its 0xd0 pass record (1: back faces culled, 0: both faces drawn; the
    // retail GLOBAL_2SIDED permutations differ from their one-sided twins in that byte only, e.g. general/shadowblocker vs
    // shadowblocker-double). A non-exact PS3 material that draws both faces (pass state bit 0x01000000 clear) on a template
    // whose effect culls gets that effect with the byte cleared, under its own hash (the template hash xor a constant), so the
    // template's look stays and only the culling follows PS3 (Desert Village's thatch on its 0.10.111 twin
    // des-vil-reeds2-2trans was invisible from below)
    std::set<std::string> cull_off_hash;
    auto culls = [](const MatRec &r) {
        if (r.fx.empty() || r.fx[0].data.size() < 16) return false;
        const FxItem &e = r.fx[0];
        std::optional<int64_t> pp;
        for (const auto &q : e.ptrs)
            if (q.pos == 0 && q.target == 0) pp = q.off;
        const uint32_t np = rd32le(e.data, 8);
        if (!pp || np == 0 || np > 64) return false;
        bool any = false;
        for (uint32_t i = 0; i < np; i++) {
            const uint64_t a = uint64_t(*pp) + 0xd0ull * i + 0x1d;
            if (a >= e.data.size()) return false;
            any = any || e.data[a] == 1;
        }
        return any;
    };
    if (!g_u2)
        for (const std::string &n : names3) {
            const PlanMat *pe = plan.get(n);
            auto mi = m3.find(n);
            if (!pe || pe->exact || mi == m3.end() || mi->second->two_sided != 1) continue;
            MatRec &rec = matrec[n].rec;
            if (rec.shader != "prime-shader.fx" || !culls(rec)) continue;
            char hx[17];
            std::snprintf(hx, sizeof hx, "%016llX", (unsigned long long)(std::stoull(rec.hash, nullptr, 16) ^ 0x5D0B1E5D0B1E5D0Bull));
            rec.hash = hx;
            cull_off_hash.insert(rec.hash);
        }
    std::vector<std::string> order_hash;
    std::map<std::string, std::pair<std::string, const MatRec *>> eff_by_hash;
    for (const std::string &n : names3) {
        const MatRec &rec = matrec[n].rec;
        if (!eff_by_hash.count(rec.hash)) {
            eff_by_hash[rec.hash] = {matrec[n].pak, &rec};
            order_hash.push_back(rec.hash);
        }
    }
    if (order_hash.empty()) throw Stop("IndexError: no effects");
    std::string base_pak;
    {
        std::vector<std::pair<std::string, int>> cnt;   // Counter in first-seen order; most_common keeps the first of a tie
        for (const std::string &h : order_hash) {
            const std::string &pk = eff_by_hash[h].first;
            auto it = std::find_if(cnt.begin(), cnt.end(), [&](const auto &c) { return c.first == pk; });
            if (it == cnt.end()) cnt.push_back({pk, 1});
            else it->second++;
        }
        auto best = cnt.begin();
        for (auto it = cnt.begin(); it != cnt.end(); ++it)
            if (it->second > best->second) best = it;
        base_pak = best->first;
    }
    auto techs_of = [&](const std::string &pk) -> const std::vector<std::string> & {
        auto it = bundle.techs.find(pk);
        if (it == bundle.techs.end()) throw Stop("KeyError: techs of " + pk);
        return it->second;
    };
    std::vector<std::string> table = techs_of(base_pak);
    std::map<std::string, uint32_t> tpos;
    for (size_t i = 0; i < table.size(); i++) tpos[table[i]] = uint32_t(i);   // a repeated name: its last index
    std::vector<std::string> shaderfiles;
    struct FxW {
        std::shared_ptr<Blob> blob;
        int64_t eoff;
        uint32_t fx, x;
    };
    std::map<std::string, FxW> fx_items;
    for (const std::string &h : order_hash) {
        const auto &[pak, rec] = eff_by_hash[h];
        const std::vector<std::string> &src = techs_of(pak);
        std::map<uint32_t, uint32_t> mp;
        for (size_t i = 0; i < src.size(); i++) {
            if (!tpos.count(src[i])) {
                tpos[src[i]] = uint32_t(table.size());
                table.push_back(src[i]);
            }
            mp[uint32_t(i)] = tpos[src[i]];
        }
        const std::vector<FxItem> &clos = rec->fx;
        std::vector<std::shared_ptr<Blob>> blobs;
        for (size_t k = 0; k < clos.size(); k++) {
            Bytes data = clos[k].data;
            if (k == 0) {
                std::map<uint64_t, std::optional<int64_t>> ptrs;
                for (const auto &pp : clos[k].ptrs) ptrs[pp.pos] = pp.target == 0 ? std::optional<int64_t>(pp.off) : std::nullopt;
                data = remap(data, ptrs, mp);
                if (cull_off_hash.count(h))   // both faces drawn (see cull_off_hash)
                    if (auto pp = ptrs.find(0); pp != ptrs.end() && pp->second)
                        for (uint32_t i = 0, np = rd32le(data, 8); i < np; i++) data.at(size_t(*pp->second) + 0xd0ull * i + 0x1d) = 0;
            }
            auto b = blob("fx");
            b->raw(data);
            blobs.push_back(b);
        }
        for (size_t k = 0; k < clos.size(); k++) {
            auto &b = blobs[k];
            for (const auto &pp : clos[k].ptrs) {
                b->relocs.push_back({size_t(pp.pos), blobs.at(pp.target), pp.off});
                set64(b->b, size_t(pp.pos), 0);
            }
        }
        // U3: each copied item keeps its retail offset modulo 0x100 (Uncharted 2: see item())
        for (size_t k = 0; k < clos.size(); k++) P.item(clos[k].type, blobs[k], bg::utf8_of(clos[k].name), std::make_pair(size_t(0x100), size_t(clos[k].off % 0x100)));
        if (std::find(shaderfiles.begin(), shaderfiles.end(), rec->shader) == shaderfiles.end()) shaderfiles.push_back(rec->shader);
        fx_items[h] = {blobs.at(0), rec->fx_eoff, uint32_t(std::find(shaderfiles.begin(), shaderfiles.end(), rec->shader) - shaderfiles.begin()), rec->fx_x};
    }
    // EFFECT_TABLE: header, shader-file table and names at 0x20, then the string table
    auto eb = blob("effecttable");
    eb->u32(order_hash.size()).u32(7);
    auto ent = blob("fxentries");
    for (const std::string &h : order_hash) {
        const FxW &f = fx_items[h];
        ent->ptr(f.blob, f.eoff).u32(f.fx).u32(f.x).u64(std::stoull(h, nullptr, 16));
    }
    eb->ptr(ent);
    eb->ptr(eb, 0x20);
    const size_t sf_tab_size = 8 + 8 * shaderfiles.size();
    Bytes names_blob;
    std::vector<size_t> sf_offs;
    for (const std::string &s : shaderfiles) {
        sf_offs.push_back(names_blob.size());
        const std::string u = bg::utf8_of(s);
        names_blob.insert(names_blob.end(), u.begin(), u.end());
        names_blob.push_back(0);
    }
    while (names_blob.size() % 16) names_blob.push_back(0);
    const size_t tab_off = (0x20 + sf_tab_size + names_blob.size() + 15) & ~size_t(15);
    eb->ptr(eb, int64_t(tab_off));
    eb->u32(shaderfiles.size()).u32(0);
    for (size_t o : sf_offs) eb->ptr(eb, int64_t(0x20 + sf_tab_size + o));
    eb->raw(names_blob);
    while (eb->size() < tab_off) eb->u8(0);
    eb->u32(table.size()).u32(0);
    const size_t str_base = tab_off + 8 + 8 * table.size();
    Bytes sb;
    std::vector<size_t> so;
    for (const std::string &s : table) {
        so.push_back(sb.size());
        const std::string u = bg::utf8_of(s);
        sb.insert(sb.end(), u.begin(), u.end());
        sb.push_back(0);
    }
    for (size_t o : so) eb->ptr(eb, int64_t(str_base + o));
    eb->raw(sb);
    auto et_item = P.item("EFFECT_TABLE", eb);
    P.item("RAW_DATA", ent);

    // ---------------- geometry
    auto fmt_blob = blob("vtxfmt");
    std::map<std::pair<int, int>, size_t> fmt_off;
    auto fmt_entry = [&](int slot, int ty) {
        auto it = fmt_off.find({slot, ty});
        if (it == fmt_off.end()) {
            it = fmt_off.emplace(std::make_pair(slot, ty), fmt_blob->size()).first;
            fmt_blob->raw(Bytes{uint8_t(slot), 0, uint8_t(tsize(ty)), uint8_t(ty)});
        }
        return it->second;
    };
    for (const auto &[aid, m] : ATTR)
        if (aid != 0x78) fmt_entry(m.slot, m.ty);   // (the second vertex colour: only when a mesh has one)
    P.item("RAW_DATA", fmt_blob);
    std::unordered_map<Bytes, std::shared_ptr<Blob>, BytesHash> stream_cache;
    struct StreamIn {
        int slot, ty;
        Bytes data;
    };
    // stream records (0x18 each); identical vertex data blocks are shared, uniform streams share one buffer per value
    auto streams_blob = [&](const std::vector<StreamIn> &lst) {
        auto sb_ = blob("streams");
        for (const StreamIn &s : lst) {
            const size_t es = tsize(s.ty), nvv = s.data.size() / es;
            std::optional<std::pair<int, Bytes>> ukey;
            if (nvv > 1) {
                bool uni = s.data.size() == es * nvv;
                for (size_t i = es; uni && i < s.data.size(); i++) uni = s.data[i] == s.data[i % es];
                if (uni) ukey = std::make_pair(s.ty, Bytes(s.data.begin(), s.data.begin() + std::ptrdiff_t(es)));
            }
            std::shared_ptr<Blob> db;
            auto pi = ukey && !U.collecting ? U.plan.find(*ukey) : U.plan.end();
            if (ukey && !U.collecting && pi != U.plan.end() && pi->second >= nvv) {
                auto bi = U.bufs.find(*ukey);
                if (bi == U.bufs.end()) {
                    Bytes buf;
                    for (size_t i = 0; i < pi->second; i++) buf.insert(buf.end(), ukey->second.begin(), ukey->second.end());
                    bi = U.bufs.emplace(*ukey, raw(buf)).first;
                }
                db = bi->second;
                U.seen.insert(*ukey);
            } else {
                if (ukey && U.collecting) U.collect[*ukey] = std::max(U.collect[*ukey], nvv);
                auto ci = stream_cache.find(s.data);
                if (ci == stream_cache.end()) ci = stream_cache.emplace(s.data, raw(s.data)).first;
                db = ci->second;
            }
            sb_->u32(uint32_t(tsize(s.ty) << 16) | 1).u32(s.data.size()).ptr(fmt_blob, int64_t(fmt_entry(s.slot, s.ty))).ptr(db);
        }
        P.item("RAW_DATA", sb_);
        return sb_;
    };

    std::vector<Submesh> subs;
    std::vector<ProtoW> protos;
    std::vector<InstW> insts;
    std::map<Ref, uint32_t> inst_index;   // PS3 instance -> its place in the list
    for (size_t pi = 0; pi < C.size(); pi++) {
        const bg::Proto &pr = C[pi];
        const std::string pname = "Prototype" + std::to_string(pi) + "." + stage;
        const auto hdr = pr.hdr;
        const uint32_t hw0 = p.pu32(hdr.first, hdr.second);
        const uint32_t njoints = ((hw0 >> 16) & 2) ? (hw0 & 0xffff) : 0;
        const uint32_t hw14 = p.u32(p.pbase(hdr.first) + hdr.second + 0x38);
        const uint32_t hw8 = p.u32(p.pbase(hdr.first) + hdr.second + 8);
        std::optional<std::pair<uint32_t, uint32_t>> fade;
        if ((hw0 >> 16) & 4) fade = std::make_pair((hw8 >> 16) & 0xffff, hw8 & 0xffff);
        std::vector<std::pair<Ref, bg::Instance>> inst_list;
        for (const ORef &x : pr.insts) inst_list.push_back({bg::need(x), bg::instance(p, bg::need(x))});
        std::vector<Block> blocks;
        for (size_t bi = 0; bi < pr.blocks.size(); bi++) {
            std::vector<std::pair<ORef, ORef>> tabs;
            for (const auto &[x, I] : inst_list) {
                if (!I.blockdata) {
                    tabs.push_back({std::nullopt, std::nullopt});
                    continue;
                }
                const Ref bd = *I.blockdata;
                tabs.push_back({bg::res(p, bd.first, bd.second + 8 * bi), bg::res(p, bd.first, bd.second + 8 * bi + 4)});
            }
            blocks.push_back(decode_block3(p, pr.blocks[bi], tabs, opt.sky || opt.fixes));
            if (pr.mats[bi])   // a dim noodler waterfall sheet: blue normalised (see noodler_blue)
                if (auto nb = noodler_blue.find(*pr.mats[bi]); nb != noodler_blue.end())
                    for (auto &[aid, m] : blocks.back().attrs)
                        if (aid == 0x15 && m.cols >= 3)
                            for (size_t i = 0; i < m.rows; i++) m.at(i, 2) = std::min(1.0, m.at(i, 2) / nb->second);
            if (pr.mats[bi])   // a blend vertex colour the PS3 program raises to the blend offset (see vc_pow)
                if (auto vp = vc_pow.find(*pr.mats[bi]); vp != vc_pow.end())
                    for (auto &[aid, m] : blocks.back().attrs)
                        if (aid == 0x15)
                            for (size_t i = 0; i < m.rows; i++)
                                for (size_t c = 0; c < std::min<size_t>(3, m.cols); c++) m.at(i, c) = std::pow(std::max(0.0, m.at(i, c)), vp->second);
        }
        bool skinned = njoints > 0;
        for (const Block &b : blocks) skinned = skinned && b.has_skin;
        if (njoints && !skinned) approx();   // a skinned prototype written static
        const Ref t = bg::need(p, hdr.first, hdr.second + 0x10);
        std::vector<uint32_t> gflags;
        for (size_t s = 0; s < pr.groups.size(); s++) gflags.push_back(p.u32(p.pbase(t.first) + t.second + 0x10 * s + 0xc));
        // PS3 prototypes with n LODs > 1 list the groups of every LOD in turn; PS4 keeps LOD0 (up to the first repeat)
        std::vector<bg::Group> groups = pr.groups;
        if ((hw0 >> 24) > 1) {
            std::set<std::string> seen;
            for (size_t i = 0; i < groups.size(); i++) {
                if (seen.count(groups[i].mat)) {
                    groups.resize(i);
                    break;
                }
                seen.insert(groups[i].mat);
            }
        }
        if (groups.size() < pr.groups.size()) approx();   // LOD1+ groups dropped like retail
        // collision proxies: the art library's collision materials (library/utilities/lib-collision/collision,
        // general/collision/collision: a flat purple tint, or the magenta default-collision-color) mark geometry made
        // for the collision mesh only; on PS3 it is never seen. Museum's wide pak has a 1133-vertex one as the sea bed
        // 0..10 m under the ocean (water at y -44.2): the PS4 water program refracts the scene behind it and showed it as
        // a pink sea. A prototype that draws other groups too leaves its collision groups out of the render geometry
        // (the collision data is converted separately); a prototype of collision groups only stays as it is.
        static const std::regex COLLISION_MAT(R"(^(library/utilities/lib-collision|general/collision)/collision$)");
        const bool drop_collision = opt.fixes && std::any_of(groups.begin(), groups.end(), [](const bg::Group &x) {
            return !std::regex_match(x.mat, COLLISION_MAT);
        });
        ProtoW P_;
        P_.name = pname;
        for (size_t gi = 0; gi < groups.size(); gi++) {
            const bg::Group &g = groups[gi];
            if (drop_collision && std::regex_match(g.mat, COLLISION_MAT)) {
                approx();
                continue;
            }
            // U3 waterfall ribbons PS3 never shows (Gompa's Garuda falla, Museum's waterfall and drain, Shambhala's
            // waterfall shoots): the first technique pass neither writes depth nor blends (state word bits 0x08000000 /
            // 0x02000000 clear: 0xf0800000) and the blocks carry no normals (position and uv only). Every other PS3 surface
            // has one of the two bits or normals. Such a group keeps its submesh, every triangle degenerate (its first
            // corner three times): same layout, nothing drawn
            bool ribbon = false;
            if (!g_u2 && opt.fixes)
                if (auto mi = m3.find(g.mat); mi != m3.end() && mi->second->state0 >= 0 && !(mi->second->state0 & 0x0A000000)) {
                    ribbon = true;
                    for (uint32_t b = g.first; b < g.first + g.count && ribbon; b++)
                        for (const auto &[aid, m_] : blocks.at(b).attrs) ribbon = ribbon && aid != 2;
                }
            if (ribbon) approx();
            for (uint32_t c0 = g.first; c0 < g.first + g.count; c0 += MAX_BLOCKS) {
                Submesh rec;
                for (uint32_t b = c0; b < std::min(g.first + g.count, c0 + MAX_BLOCKS); b++) rec.chunk.push_back(b);
                std::vector<const Block *> bl;
                for (uint32_t b : rec.chunk) bl.push_back(&blocks.at(b));
                size_t nv = 0;
                for (const Block *b : bl) nv += b->nv;
                Bytes idx;
                size_t base = 0, ni = 0;
                for (size_t bk = 0; bk < bl.size(); bk++) {
                    const Block *b = bl[bk];
                    for (size_t ti = 0; ti < b->tris.size(); ti++) {
                        const auto &tr = b->tris[ti];
                        const std::array<uint32_t, 3> t3 = ribbon ? std::array<uint32_t, 3>{tr[0], tr[0], tr[0]} : tr;
                        for (uint32_t v : t3) {
                            const uint64_t x = uint64_t(v) + base;
                            if (x > 0xffff) throw Stop("OverflowError: index out of bounds for uint16");
                            put16(idx, uint32_t(x));
                            ni++;
                        }
                    }
                    base += b->nv;
                }
                // main streams in PS3 attribute order (union over blocks; missing = default)
                std::vector<int> order;
                for (const Block *b : bl)
                    for (const auto &[aid, a] : b->attrs)
                        if (std::find(order.begin(), order.end(), aid) == order.end()) order.push_back(aid);
                if (std::find(order.begin(), order.end(), 2) != order.end() && std::find(order.begin(), order.end(), 0x11) != order.end() &&
                    std::find(order.begin(), order.end(), 3) == order.end())
                    order.insert(std::find(order.begin(), order.end(), 2) + 1, 3);
                std::vector<StreamIn> st;
                std::optional<Mat> posarr;
                for (int aid : order) {
                    const AttrMap &am = *attr_map(aid);
                    std::vector<Mat> parts;
                    for (const Block *b : bl) {
                        if (const Mat *a = last_attr(*b, aid)) parts.push_back(*a);
                        else if (aid == 3) {
                            const Mat *ps = last_attr(*b, 1), *nr = last_attr(*b, 2);
                            if (!ps || !nr) throw Stop("KeyError: tangents need positions and normals");
                            Mat n3(nr->rows, 3);
                            for (size_t i = 0; i < nr->rows; i++)
                                for (size_t c = 0; c < 3; c++) n3.at(i, c) = nr->at(i, c);
                            parts.push_back(bg::gen_tangents(*ps, n3, last_attr(*b, 0x11), b->tris));
                            approx();   // generated tangents
                        } else {
                            Mat d(b->nv, size_t(am.nc));
                            if (aid == 2 || aid == 0x15)
                                for (size_t i = 0; i < b->nv; i++) d.at(i, 3) = 1;
                            if (aid == 0x78) std::fill(d.v.begin(), d.v.end(), 1.0);
                            parts.push_back(d);
                        }
                    }
                    Mat arr = concat(parts, size_t(am.nc));
                    if (const auto up = uv_pre.find(g.mat); aid == 0x11 && up != uv_pre.end())
                        for (double &x : arr.v) x *= up->second;
                    if (aid == 0x78 && flow_crust.count(g.mat))
                        for (size_t i = 0; i < arr.rows; i++) arr.at(i, 0) = 1.0 - arr.at(i, 0);
                    st.push_back({am.slot, am.ty, stream_bytes(am.ty, arr)});
                    if (aid == 1) posarr = arr;
                }
                // instance attribute defaults (prototype level), in the first block's format order
                std::vector<int> iorder;
                for (int a : bl[0]->order) {
                    bool any = false;
                    for (const Block *b : bl) any = any || b->base_inst.count(a);
                    if (inst_attr(a) && any) iorder.push_back(a);
                }
                // no lightmaps: the per-instance writer drops the lightmap-uv stream, so the defaults must too
                if (lm_entries.empty()) iorder.erase(std::remove(iorder.begin(), iorder.end(), 0x13), iorder.end());
                // U3: every retail prime-shader submesh but the shadow blockers carries the per-instance light (0x4c, slot 8)
                // and instance constant (0x4e, slot 255) streams, zero by default (1186 of 1267 in six retail paks; the 81
                // without are lib-shadowblocker / general/shadowblocker). A PS3 block without those attributes (the
                // waterfall sheets of Sanctuary, Museum, Shambhala, Gompa) got none, and its prime-shader draw had no
                // instance streams to read: the sheets drew as a thin line. Such a submesh gets the two streams with zeros
                if (!g_u2 && matrec.at(g.mat).rec.shader == "prime-shader.fx") {
                    std::string ml = g.mat;
                    for (char &ch : ml) ch = char(std::tolower((unsigned char)ch));
                    const bool blocker = has(ml, "shadowblocker") || has(ml, "shadow-blocker") || has(ml, "ik-only") || has(ml, "canopy-shadow");
                    for (int a : {0x4c, 0x4e})
                        if (!blocker && std::find(iorder.begin(), iorder.end(), a) == iorder.end()) iorder.push_back(a);
                }
                std::vector<StreamIn> st2;
                for (int aid : iorder) {
                    const AttrMap &am = *attr_map(aid);
                    Mat arr;
                    if (aid == 0x13) {
                        std::vector<Mat> parts;
                        for (const Block *b : bl) {
                            auto it = b->base_inst.find(aid);
                            parts.push_back(it != b->base_inst.end() ? it->second : Mat(b->nv, size_t(am.nc)));
                        }
                        arr = concat(parts, size_t(am.nc));
                    } else
                        arr = Mat(nv, size_t(am.nc));
                    st2.push_back({am.slot, am.ty, stream_bytes(am.ty, arr)});
                }
                if (skinned) {
                    std::vector<const bg::Influence *> infl;
                    for (const Block *b : bl)
                        for (const auto &x : b->skin) infl.push_back(&x);
                    Bytes cb, ob, jb, wb;
                    uint64_t sum = 0;
                    for (const auto *x : infl) {
                        if (x->size() > 0xffff) throw Stop("OverflowError: influence count");
                        rec.counts.push_back(uint16_t(x->size()));
                        put16(cb, uint32_t(x->size()));
                    }
                    for (size_t i = 0; i < infl.size(); i++) {
                        put16(ob, uint32_t(sum & 0xffff));   // the running offset, as numpy's astype('<u2') wraps it
                        sum += infl[i]->size();
                    }
                    for (const auto *x : infl)
                        for (const auto &[j, wv] : *x) {
                            if (j > 0xffff) throw Stop("OverflowError: joint index out of bounds for uint16");
                            rec.joints.push_back(uint16_t(j));
                            put16(jb, j);
                        }
                    for (const auto *x : infl)
                        for (const auto &[j, wv] : *x) {
                            const float f = float(double(wv) / 255.0);
                            rec.wts.push_back(f);
                            put32(wb, f32b(f));
                        }
                    rec.skin = true;
                    rec.skin_tot = sum;
                    rec.sk_c = raw(cb);
                    rec.sk_o = raw(ob);
                    rec.sk_j = raw(jb);
                    rec.sk_w = raw(wb);
                    rec.has_infl = true;
                }
                if (posarr) collapse_far_shell(stage, pi, c0, *posarr, idx);
                for (size_t k = 0; k + 1 < idx.size(); k += 2) rec.tri.push_back(uint32_t(idx[k] | idx[k + 1] << 8));
                rec.name = stage + ".Prototype" + std::to_string(pi) + ".Submesh" + std::to_string(c0);
                rec.nv = nv;
                rec.ni = ni;
                rec.st = streams_blob(st);
                rec.st2 = st2.empty() ? nullptr : streams_blob(st2);
                rec.ns = st.size();
                rec.ns2 = st2.size();
                rec.ib = raw(idx);
                rec.mat = matrec.at(g.mat).name;
                rec.ps3mat = g.mat;
                rec.flags = 1 | ((gflags.at(gi) & 0x80) ? 0x100 : 0);
                rec.njoints = skinned ? njoints : 0;
                rec.iorder = iorder;
                if (!posarr) throw Stop("KeyError: 1");
                rec.pos = Mat(posarr->rows, 3);
                for (size_t i = 0; i < posarr->rows; i++)
                    for (size_t c = 0; c < 3; c++) rec.pos.at(i, c) = posarr->at(i, c);
                P_.subs.push_back(subs.size());
                subs.push_back(std::move(rec));
            }
        }
        // cbuffer capacity: 3 when a material of the prototype is alpha blended, else 2; one slot per distinct
        // feature set + 2, at least 8
        uint32_t cb3 = 2;
        std::set<std::set<std::string>> fsets;
        for (size_t si : P_.subs) {
            const auto &feats = matrec.at(subs[si].ps3mat).rec.feats;
            if (std::find(feats.begin(), feats.end(), "TRANSPARENCY_ALPHA_BLEND") != feats.end()) cb3 = 3;
            fsets.insert(std::set<std::string>(feats.begin(), feats.end()));
        }
        cb3 = std::max<uint32_t>({cb3, uint32_t(fsets.size() + 2), 8});
        P_.hw0 = hw0;
        P_.hw14 = hw14;
        P_.fade = fade;
        P_.skinned = skinned;
        P_.cb3 = cb3;
        const std::vector<size_t> proto_subs = P_.subs;
        protos.push_back(P_);
        // instances
        for (size_t ii = 0; ii < inst_list.size(); ii++) {
            const auto &[x, I] = inst_list[ii];
            InstW ins;
            std::copy(I.mat, I.mat + 16, ins.M);
            std::vector<double> J;   // njoints x 3 x 4
            bool hasJ = false;
            if (skinned)
                if (const ORef jr = bg::res(p, x.first, x.second + 0x10)) {
                    const uint64_t a = p.pbase(jr->first) + jr->second;
                    if (a + 0x30ull * njoints > p.d.size()) throw Stop("ValueError: joint matrices past the end");
                    for (uint64_t k = 0; k < 12ull * njoints; k++) J.push_back(double(bg::bef32(p, a + 4 * k)));
                    hasJ = true;
                }
            for (size_t si : proto_subs) {
                const Submesh &rr = subs[si];
                InstSub is;
                is.sub = si;
                const Mat &pos = rr.pos;
                if (pos.rows == 0) throw Stop("ValueError: zero-size array to reduction operation minimum");
                if (hasJ && rr.has_infl) {
                    // retail: skinned prototypes get the AABB of the posed (skinned) vertices
                    Mat posed(pos.rows, 3);
                    size_t t_ = 0;
                    for (size_t v = 0; v < pos.rows; v++)
                        for (uint32_t c = 0; c < rr.counts[v]; c++, t_++) {
                            const size_t jn = rr.joints.at(t_);
                            if (jn >= njoints) throw Stop("IndexError: joint index out of range");
                            const double ph[4] = {pos.at(v, 0), pos.at(v, 1), pos.at(v, 2), 1.0};
                            for (int i = 0; i < 3; i++) {
                                const double *Jr = &J[jn * 12 + size_t(i) * 4];
                                const double s = (Jr[0] * ph[0] + Jr[2] * ph[2]) + (Jr[1] * ph[1] + Jr[3] * ph[3]);
                                posed.at(v, size_t(i)) += s * double(rr.wts.at(t_));
                            }
                        }
                    for (int c = 0; c < 3; c++) {
                        is.mn[c] = is.mx[c] = posed.at(0, size_t(c));
                        for (size_t v = 1; v < posed.rows; v++) {
                            is.mn[c] = std::min(is.mn[c], posed.at(v, size_t(c)));
                            is.mx[c] = std::max(is.mx[c], posed.at(v, size_t(c)));
                        }
                    }
                } else
                    for (int c = 0; c < 3; c++) {   // retail: prototype-local AABB
                        is.mn[c] = is.mx[c] = pos.at(0, size_t(c));
                        for (size_t v = 1; v < pos.rows; v++) {
                            is.mn[c] = std::min(is.mn[c], pos.at(v, size_t(c)));
                            is.mx[c] = std::max(is.mx[c], pos.at(v, size_t(c)));
                        }
                    }
                std::vector<StreamIn> ist;
                for (int aid : rr.iorder) {
                    const AttrMap &am = *attr_map(aid);
                    std::vector<Mat> parts;
                    for (uint32_t b : rr.chunk) {
                        const Block &B = blocks[b];
                        const std::map<int, Mat> *d = ii < B.inst.size() ? &B.inst[ii] : nullptr;
                        if (d && d->count(aid)) parts.push_back(d->at(aid));
                        else if (B.base_inst.count(aid)) parts.push_back(B.base_inst.at(aid));
                        else parts.push_back(Mat(B.nv, size_t(am.nc)));
                    }
                    Mat arr = concat(parts, size_t(am.nc));
                    if (aid == 0x13 && lm_entries.empty()) continue;
                    ist.push_back({am.slot, am.ty, stream_bytes(am.ty, arr)});
                }
                bool lmf = false;
                for (uint32_t b : rr.chunk)
                    if (ii < blocks[b].inst.size() && blocks[b].inst_lm[ii]) lmf = true;
                // retail shadow-only flags on shadow-blocker submeshes (0x10000; 0x1010000 for ik-only); hidden blockers
                // also carry +0x24 = 0x101. A blocker drawn in the colour pass is invisible and never reaches the sun's
                // shadow pass, so the sun floods interiors (London Underground's library): every blocker is shadow-only,
                // also one whose PS3 instance word +8 has 0x10000 (a lower-case match of the material name; an upper-case
                // spelling still needs the PS3 word clear). The PS3 black mask (general/mask-black: its main pass writes
                // only a constant black) is a sun blocker too: PS3 shows only its shadow (Borneo co-op's dropdown, the one
                // level that uses it), retail PS4 has no such material, and drawn in the colour pass on a template it
                // covered the rock behind it as a flat, fogged black slab
                uint32_t sbf = 0;
                const std::string &pm = rr.ps3mat;
                std::string pml = pm;
                for (char &ch : pml) ch = char(std::tolower((unsigned char)ch));
                if (has(pm, "ik-only")) sbf = 0x1010000;
                else if ((has(pml, "shadowblocker") || has(pml, "canopy-shadow")) &&
                         (!(I.x8 & 0x10000) || has(pm, "shadowblocker") || has(pm, "canopy-shadow")))
                    sbf = 0x10000;
                else if (!g_u2 && pml.compare(0, 18, "general/mask-black") == 0)
                    sbf = 0x10000;
                is.st = ist.empty() ? nullptr : streams_blob(ist);
                is.n = ist.size();
                const auto lm = std::find_if(ist.begin(), ist.end(), [](const StreamIn &s) { return s.slot == 5; });
                if (lmf && lm != ist.end() && zero_lightmap_triangle(rr.tri, rr.nv, lm->data)) lmf = false;   // see zero_lightmap_triangle
                is.flags = ((lmf && !lm_entries.empty()) ? 0x100 : 0) | sbf;
                is.flags2 = blocker_pass_flags(sbf, pml);   // see blocker_pass_flags
                ins.subs.push_back(is);
            }
            if (skinned)
                if (const ORef jr = bg::res(p, x.first, x.second + 0x10)) {
                    ins.nj = njoints;
                    const uint64_t a = p.pbase(jr->first) + jr->second;
                    const uint64_t e = std::min<uint64_t>(a + 0x30ull * njoints, p.d.size());
                    const Bytes be(p.d.begin() + std::ptrdiff_t(std::min<uint64_t>(a, p.d.size())), p.d.begin() + std::ptrdiff_t(std::max(e, std::min<uint64_t>(a, p.d.size()))));
                    raw(be);   // the converter adds the big-endian copy as an item too (unused)
                    Bytes le;
                    for (size_t k = 0; k + 4 <= be.size(); k += 4) put32(le, quiet(uint32_t(be[k]) << 24 | uint32_t(be[k + 1]) << 16 | uint32_t(be[k + 2]) << 8 | be[k + 3]));
                    ins.jm = raw(le);
                }
            for (int c = 0; c < 3; c++) {
                if (ins.subs.empty()) break;
                ins.mn[c] = ins.subs[0].mn[c];
                ins.mx[c] = ins.subs[0].mx[c];
                for (const InstSub &s : ins.subs) {
                    ins.mn[c] = std::min(ins.mn[c], s.mn[c]);
                    ins.mx[c] = std::max(ins.mx[c], s.mx[c]);
                }
            }
            ins.proto = pname;
            ins.id = I.x8 & 0xffff;
            ins.x8 = I.x8;
            inst_index.emplace(x, uint32_t(insts.size()));
            insts.push_back(std::move(ins));
        }
    }
    // water dummy prototypes (after the PS3 prototypes, like retail)
    for (size_t wk = 0; wk < water_mats.size(); wk++) {
        const std::string &wm = water_mats[wk];
        const size_t pi = C.size() + wk;
        const std::string pname = "Prototype" + std::to_string(pi) + "." + stage;
        Submesh rec;
        rec.name = stage + ".Prototype" + std::to_string(pi) + ".Submesh0";
        rec.nv = 1;
        rec.ni = 3;
        rec.st = streams_blob({{0, 6, stream_bytes(6, Mat(1, 3))}});
        rec.ns = 1;
        rec.ib = raw(Bytes(6, 0));
        rec.mat = matrec.at(wm).name;
        rec.ps3mat = wm;
        rec.flags = 1;
        rec.pos = Mat(1, 3);
        ProtoW P_;
        P_.name = pname;
        P_.subs = {subs.size()};
        P_.cb3 = 1;
        subs.push_back(std::move(rec));
        protos.push_back(P_);
        int64_t nid = -1;
        for (const InstW &i : insts) nid = std::max<int64_t>(nid, i.id);
        nid++;
        InstW ins;
        ins.proto = pname;
        ins.id = uint32_t(nid);
        ins.x8 = uint32_t(nid);
        InstSub is;
        is.sub = P_.subs[0];
        ins.subs.push_back(is);
        for (int k = 0; k < 4; k++) ins.M[k * 5] = 1.0;
        insts.push_back(std::move(ins));
    }

    // ---------------- material / texture tables
    // U3: a PS3 layer blend from a normal map's blue channel on a flat BlendMap gets that channel as its blend map
    // (normal_blend.hpp); decided on the materials as they are written (the first of each name)
    if (!g_u2) {
        std::vector<MatW *> mats;
        for (const std::string &n : names3)
            if (std::none_of(mats.begin(), mats.end(), [&](const MatW *x) { return x->name == matrec[n].name; })) mats.push_back(&matrec[n]);
        std::vector<nblend::Material> view;
        for (const MatW *m : mats) {
            nblend::Material v{m->name, m->rec.shader, m->rec.feats, {}};
            for (const auto &b : m->binds) v.binds.push_back({b.param, b.e ? (has(b.param, "LightMap") ? b.shrt : short_of(b.e->path)) : b.shrt});
            view.push_back(std::move(v));
        }
        for (const nblend::Blend &z : nblend::normal_blue_blends(p, view)) {
            const std::string path_ = cook_prefix() + z.shrt + "/" + u3::fmt("%016llX", (unsigned long long)sidu(z.shrt)) + ".ndb";
            const uint32_t hsh_ = sidu(after_prefix(path_));
            const TexP e = add_texture_desc(path_, desc_bytes(hsh_, 1, 0x47, 0x01000000, z.mips, z.w, z.h, 3), z.texels, gtex_bytes(hsh_, 0x400, 4));
            for (auto &b : mats[z.mat]->binds)
                if (b.param == "g_tNdFetchBlendMap") b.e = e;
        }
    }
    std::vector<TexP> gtex;
    for (const std::string &n : names3)
        for (const auto &b : matrec[n].binds)
            if (b.e && std::find(gtex.begin(), gtex.end(), b.e) == gtex.end()) gtex.push_back(b.e);
    auto texb = blob("geotextures");
    for (const TexP &e : gtex) {
        texb->ptr(strs, S(e->full));
        if (e->gtex) {
            Bytes g = *e->gtex;
            g.resize(0x20, 0);
            texb->raw(g);
        } else
            texb->u32(e->hash).u32(0x400).u32(0x101).i32(-1).u32(0).u32(4).u64(0);
    }
    auto featb = blob("features"), parb = blob("params"), valb = blob("paramvalues"), bindb = blob("bindings"), matb = blob("materials");
    std::vector<const MatW *> mat_order;
    for (const std::string &n : names3) {
        const MatW &m = matrec[n];
        bool dup = false;
        for (const MatW *x : mat_order) dup = dup || x->name == m.name;
        if (!dup) mat_order.push_back(&m);
    }
    for (const MatW *m : mat_order) {
        const MatRec &rec = m->rec;
        const size_t foff = featb->size();
        for (const std::string &f : rec.feats) featb->ptr(strs, S(f));
        const size_t poff = parb->size();
        for (const MatParam &mp : rec.params) {
            const size_t voff = valb->size();
            valb->raw(mp.vals);
            valb->pad(16);
            parb->ptr(strs, S(mp.name)).ptr(valb, int64_t(voff)).u32(mp.cnt).u32(mp.x);
        }
        const size_t boff = bindb->size();
        std::vector<BindW> bw;
        for (const auto &b : m->binds) {
            std::string full2 = b.full, sh = b.shrt;
            if (b.e) {
                full2 = b.e->full;
                sh = has(b.param, "LightMap") ? b.shrt : short_of(b.e->path);
            }
            const int64_t n_ = S(b.param), s_ = S(sh), f_ = S(full2);
            bw.push_back({b.param, n_, s_, f_, full2});
        }
        swap_stone_step_layers(stage, m->name, std::count_if(mat_order.begin(), mat_order.end(), [](const MatW *x) {
                                   return ends_with(x->name.substr(0, x->name.find(',')), "ground/stone-steps:default");
                               }) == 1, bw);
        for (const BindW &b : bw) {
            bindb->ptr(strs, b.name);
            bindb->ptr(strs, b.shrt);
            bindb->ptr(strs, b.full).i32(-1).u32(0).u64(0);
        }
        matb->ptr(strs, S(m->name));
        matb->ptr(strs, S(rec.shader));
        matb->ptr(rec.feats.empty() ? nullptr : featb, int64_t(foff));
        matb->ptr(strs, S(rec.hash));
        matb->ptr(rec.params.empty() ? nullptr : parb, int64_t(poff)).ptr(m->binds.empty() ? nullptr : bindb, int64_t(boff));
        matb->u32(rec.feats.size()).u32(rec.params.size()).u32(m->binds.size()).u32(rec.x3);
        matb->u32(rec.tail[0]).u32(rec.tail[1]);
    }
    for (const auto &b : {featb, parb, valb, bindb, matb, texb})
        if (b->size()) P.item("RAW_DATA", b);

    // submesh array
    auto sbk = blob("submeshes");
    for (const Submesh &r : subs) {
        sbk->u64(0);
        sbk->ptr(strs, S(r.name)).u32(r.flags).u32(0).u32(0).u32(0);
        sbk->u32(r.nv).u32(r.ni).u32(r.ns).u32(r.ns2).ptr(r.st).ptr(r.st2);
        sbk->ptr(r.ib);
        sbk->ptr(strs, S(r.mat)).i32(-1).u32(0).u32(r.njoints).u32(0);
        if (r.skin) {
            auto skb = blob("skin");
            skb->u32(0).u32(r.skin_tot).ptr(r.sk_c).ptr(r.sk_o).ptr(r.sk_j).ptr(r.sk_w);
            P.item("RAW_DATA", skb);
            sbk->ptr(skb);
        } else
            sbk->u64(0);
        sbk->raw(Bytes(0x20, 0));
    }
    P.item("RAW_DATA", sbk);
    // prototypes
    auto protob = blob("prototypes"), plist = blob("protolist"), flagsb = blob("protoflags"), snl = blob("subnames");
    for (ProtoW &pr : protos) {
        const size_t foff = flagsb->size();
        {   // 16 flag bytes: [0] skinned, [1] PS3 hdr byte1 0x04, [2] 0x08, [6] / [7] hdr+0x38 bits 0x01 / 0x02, [10] 0x20
            const uint32_t b1 = (pr.hw0 >> 16) & 0xff, b38 = pr.hw14 >> 24;
            Bytes fl(16, 0);
            fl[0] = pr.skinned ? 1 : 0;
            fl[1] = (b1 & 4) ? 1 : 0;
            fl[2] = (b1 & 8) ? 1 : 0;
            fl[6] = (b38 & 1) ? 1 : 0;
            fl[7] = (b38 & 2) ? 1 : 0;
            fl[10] = (b38 & 0x20) ? 1 : 0;
            if ((b1 & ~0x0eu) | ((b38 & ~0x63u) << 8)) approx();   // unmapped PS3 prototype flag bits
            flagsb->raw(fl);
        }
        const size_t soff = snl->size();
        for (size_t si : pr.subs) snl->ptr(strs, S(subs[si].name)).i32(-1).u32(0);
        pr.off = protob->size();
        protob->u32(3).u32(pr.subs.size()).u32(0).u32(sidu(stage + "." + pr.name));
        protob->ptr(strs, S(pr.name)).ptr(snl, int64_t(soff)).ptr(flagsb, int64_t(foff)).u64(0);
        protob->u32(pr.cb3).u32(1);
        std::shared_ptr<Blob> fb;
        if (pr.fade) {
            fb = blob("fade");
            fb->u32(f32b(double(pr.fade->first))).u32(f32b(double(pr.fade->second))).u32(0).u32(0);
            P.item("RAW_DATA", fb);
        }
        protob->raw(Bytes(0x48 - 0x38, 0));
        protob->ptr(fb);   // +0x48 fade distances (flag[1]); null when unflagged
        protob->raw(Bytes(0x78 - 0x50, 0));
    }
    for (const ProtoW &pr : protos) plist->ptr(protob, int64_t(pr.off));
    for (const auto &b : {protob, flagsb, snl, plist}) P.item("RAW_DATA", b);
    // instances
    auto instb = blob("instances"), ilist = blob("instlist"), isb = blob("instsubs");
    for (InstW &ins : insts) {
        const size_t ioff = isb->size();
        for (const InstSub &s : ins.subs) {
            isb->ptr(strs, S(subs[s.sub].name)).i32(-1).u32(0).u32(s.n).u32(0).ptr(s.st);
            isb->u32(s.flags).u32(s.flags2).u32(0x00ff0000).i32(-1);
            isb->u32(f32b(s.mn[0])).u32(f32b(s.mn[1])).u32(f32b(s.mn[2])).u32(f32b(1.0));
            isb->u32(f32b(s.mx[0])).u32(f32b(s.mx[1])).u32(f32b(s.mx[2])).u32(f32b(1.0));
        }
        ins.off = instb->size();
        // +0x18: four per-instance render bytes; PS3 instance word +8 bits 16..19 each clear one of them (byte k = 0
        // when bit 16 + k is set), the rule of every retail PS4 stage against its PS3 source (44101 instances, no
        // exception; bit 17 is the common bit of small props, bit 18 of interior pieces)
        uint32_t ib = 0;
        for (int k = 0; k < 4; k++)
            if (!((ins.x8 >> (16 + k)) & 1)) ib |= 1u << (8 * k);
        instb->u32(3).u32(ins.id).ptr(strs, S(ins.proto)).i32(-1).u32(0).u32(ib).u32(1);
        instb->u32(ins.subs.size()).u32(ins.nj).u64(0).ptr(isb, int64_t(ioff)).ptr(ins.jm);
        instb->raw(Bytes(0x20, 0));
        instb->u32(f32b(ins.mn[0])).u32(f32b(ins.mn[1])).u32(f32b(ins.mn[2])).u32(f32b(1.0));
        instb->u32(f32b(ins.mx[0])).u32(f32b(ins.mx[1])).u32(f32b(ins.mx[2])).u32(f32b(1.0));
        for (double m : ins.M) instb->u32(f32b(m));
    }
    for (const InstW &ins : insts) ilist->ptr(instb, int64_t(ins.off));
    for (const auto &b : {instb, isb, ilist}) P.item("RAW_DATA", b);
    P.item("RAW_DATA", strs);
    auto gb = blob("geometry");
    gb->u32(0x10).u32(0);
    gb->u64(subs.size()).ptr(sbk);
    gb->u64(protos.size()).ptr(plist);
    gb->u64(insts.size()).ptr(ilist);
    gb->u64(gtex.size()).ptr(gtex.empty() ? nullptr : texb);
    gb->u64(mat_order.size()).ptr(matb);
    gb->u64(0).u64(0);
    auto geo = P.item("GEOMETRY_1", gb);

    // ---------------- small items
    auto li = blob("levelinfo");
    uint32_t liv = 0;   // the sky converter: LEVEL_INFO_1 is the PS3 u32 flags verbatim (retail = PS3)
    if ((opt.sky || opt.fixes))
        if (const auto lif = p.items_of("LEVEL_INFO_1"); !lif.empty()) liv = p.pu32(lif[0].page, lif[0].data_off());
    li->u32(liv);
    auto level_info = P.item("LEVEL_INFO_1", li);
    auto lp = blob("levelpats");
    // the PS3 value with its two words swapped, as every retail U3 level has it (445 of 445)
    const auto lpi = p.items_of("LEVEL_PATS_1");
    if (!g_u2 && !lpi.empty()) lp->u32(p.pu32(lpi[0].page, lpi[0].data_off() + 4)).u32(p.pu32(lpi[0].page, lpi[0].data_off()));
    else lp->u64(0);
    auto level_pats = P.item("LEVEL_PATS_1", lp);
    auto di = blob("debuginfo");
    di->ptr(di, 0x10).u32(PAD32).u32(PAD32);
    di->cstr(bg::utf8_of(stage));
    auto debug_info = P.item("DEBUG_INFO_1", di);
    std::shared_ptr<PakWItem> afm, tagf, cams;   // retail U2 stages have none of them
    if (!g_u2) {
        if (auto cb = camera_blob(p)) cams = P.item("CAMERA_TABLE_1", cb);
        afm = P.item("ATTACHED_FG_MAPPING", attached_blob(p, inst_index));
        auto tf = blob("tagfloat");
        tf->u32(0);
        tagf = P.item("TAG_FLOAT", tf);
    }
    // each PS3 projector entry names its gobo texture by the PS3 texture hash; the texture is converted into the pak
    auto gobo = [&](const std::vector<uint32_t> &hashes) -> std::optional<std::vector<std::string>> {
        std::map<uint32_t, std::string> byh;
        for (const auto &[sh, t3] : ps3tex) byh.emplace(t3.hash, sh);
        for (const auto &[hx, sh] : bundle.gobo_tex) byh.emplace(uint32_t(std::stoull(hx, nullptr, 16)), sh);
        std::vector<std::string> names;
        for (uint32_t h : hashes) {
            auto it = byh.find(h);
            if (it == byh.end()) return std::nullopt;
            names.push_back(it->second);
        }
        for (const std::string &sh : std::set<std::string>(names.begin(), names.end()))
            if (!texture_for_short(sh)) return std::nullopt;
        return names;
    };
    std::shared_ptr<PakWItem> light;
    if (opt.light_table) {
        if (auto lb = opt.light_table(p)) light = P.item("LIGHT_TABLE_1", lb);
    } else
        convert_light_table(p, P, gobo, light, (opt.sky || opt.fixes) && stage == "ldn-train-multi-tunnel", build ? opt.approx : nullptr, stage);
    // texture table
    std::vector<TexP> order = tex_order;
    std::stable_sort(order.begin(), order.end(), [](const TexP &a, const TexP &b) { return a->hash < b->hash; });
    auto namesb = blob("ttnames");
    for (const TexP &e : order) namesb->ptr(e->name->data);
    auto hashb = blob("tthash");
    for (const TexP &e : order) hashb->u32(e->hash);
    P.item("RAW_DATA", namesb);
    P.item("RAW_DATA", hashb);
    auto ttb = blob("texturetable");
    ttb->u64(order.size()).ptr(hashb).ptr(namesb).ptr(ttb, 0x20);
    for (const TexP &e : order) ttb->ptr(e->desc->data);
    auto ttab = P.item("TEXTURE_TABLE", ttb);
    // background collision (PS3 ND mesh -> Havok 2011.3 hkpBvCompressedMeshShape)
    std::vector<std::shared_ptr<PakWItem>> colls;
    if (opt.collision)
        for (const auto &cb : opt.collision(p)) {
            colls.push_back(P.item("COLLISION_DATA_HAVOK_BG", cb));
            colls.back()->phase = std::make_pair(size_t(0x80), size_t(0));
        }
    else
        for (const auto &cb : havok_bg_blobs(p, opt.sky || opt.fixes)) colls.push_back(P.item("COLLISION_DATA_HAVOK_BG", cb));
    // occlusion (VIS_INFO_1)
    std::shared_ptr<PakWItem> vis;
    if (!p.items_of("VIS_INFO_1").empty()) {
        const auto vbs = vis_blobs(p);
        if (!vbs.empty()) {
            vis = P.item("VIS_INFO_1", vbs[0]);
            for (size_t k = 1; k < vbs.size(); k++) P.item("RAW_DATA", vbs[k]);   // a big VIS: the rest in RAW_DATA items
        }
    }
    // water surfaces (WATER_DATA)
    std::shared_ptr<PakWItem> water;
    if (!wobjs.empty() && !water_mats.empty()) {
        auto key = [&](const std::string &n) {
            const std::string k = matrec.count(n) ? matrec[n].name : ps4key(n);
            return k.substr(0, k.find(','));
        };
        auto wb = opt.water ? opt.water(p, key) : water_blob(p, key);
        if (wb) water = P.item("WATER_DATA", wb);
    }
    // LEVEL_OFFSET_1 (3 floats) kept 1:1, after LEVEL_INFO_1
    std::shared_ptr<PakWItem> loff;
    if (const auto lo3 = p.items_of("LEVEL_OFFSET_1"); !lo3.empty()) {
        if (lo3[0].size != 12) throw Stop(u3::fmt("AssertionError: LEVEL_OFFSET_1 size %#x", lo3[0].size));
        auto lb_ = blob("leveloffset");
        const uint64_t b0 = p.pbase(lo3[0].page) + lo3[0].data_off();
        for (int k = 0; k < 3; k++) lb_->u32(be32(p.d, b0 + 4 * k));
        loff = P.item("LEVEL_OFFSET_1", lb_);
    }
    if (!build) return {};
    // login page; retail order: LEVEL_INFO_1 (LEVEL_OFFSET_1) DEBUG_INFO_1 LEVEL_PATS_1 EFFECT_TABLE TEXTURE_TABLE GEOMETRY_1
    // VIS_INFO_1 LIGHT_TABLE_1 ATTACHED_FG_MAPPING COLLISION_DATA_HAVOK_BG (WATER_DATA) TAG_FLOAT
    std::vector<std::shared_ptr<PakWItem>> targets = {level_info};
    if (g_u2) {   // retail U2 (village-multi-wide, sky-village-multi): VIS_INFO_1 before GEOMETRY_1, no AFM / TAG_FLOAT
        for (const auto &x : {level_pats, debug_info, et_item, ttab}) targets.push_back(x);
        if (loff) targets.push_back(loff);
        if (vis) targets.push_back(vis);
        targets.push_back(geo);
        if (light) targets.push_back(light);
        for (const auto &c : colls) targets.push_back(c);
        if (water) targets.push_back(water);
    } else {
        if (loff) targets.push_back(loff);
        for (const auto &x : {debug_info, level_pats, et_item, ttab, geo}) targets.push_back(x);
        if (vis) targets.push_back(vis);
        if (light) targets.push_back(light);
        if (cams) targets.push_back(cams);
        targets.push_back(afm);
        for (const auto &c : colls) targets.push_back(c);
        if (water) targets.push_back(water);
        targets.push_back(tagf);
    }
    std::vector<std::shared_ptr<PakWItem>> descs;
    for (const TexP &e : order) descs.push_back(e->desc);
    Page &p1 = w.page();
    make_login_and_vram_page(w, p1, targets, descs);
    w.vram = vram;
    Bytes data = w.build();
    for (const auto &pg : w.pages)   // break the self-reference cycles (blobs pointing into themselves)
        for (auto &part : pg->parts)
            if (auto *it = std::get_if<std::shared_ptr<PakWItem>>(&part)) (*it)->data->relocs.clear();
    return data;
}

// ------------------------------------------------------------------------------------------------ LIGHT_TABLE_1
// PS3 0x60 header -> PS4 0xa0 header: the u32 fields +0x08..+0x24 -> +0x10..+0x2c; records (+0x28, 0x3c each) -> +0x30,
// local lights (+0x30, 0x48) -> +0x40, sun (+0x34, 0x3c) -> +0x48, projector list (+0x38, 0xa0 -> 0xb0) -> +0x50, block
// (+0x3c) -> +0x58, vec4s (+0x48) -> +0x70, probe positions (+0x4c) -> +0x78, probe SH (+0x50) -> +0x80, flags (+0x04)
// after the header. Big-endian words; the word at +0x30 of records / lights / sun is 4 raw bytes. Blocks 16-aligned in
// header order, 0xaa fill.
std::shared_ptr<Blob> convert_light_table(const Pak &p, AutoPages &P, const std::function<std::optional<std::vector<std::string>>(const std::vector<uint32_t> &)> &gobo,
                                          std::shared_ptr<PakWItem> &item, bool tunnel_probes, size_t *approx, const std::string &stage) {
    const auto its = p.items_of("LIGHT_TABLE_1");
    if (its.empty()) return nullptr;   // sky levels: retail PS4 sky paks carry no LIGHT_TABLE_1 either
    const PakItem &it = its[0];
    const uint32_t pg = it.page;
    const uint64_t b = it.data_off(), base = p.pbase(pg);
    auto u = [&](uint64_t o) { return p.pu32(pg, b + o); };
    std::map<uint64_t, uint64_t> fields;
    for (uint64_t o = 0; o < 0x60; o += 4)
        if (const ORef r = bg::res(p, pg, b + o); r && r->first == pg) fields[o] = r->second - b;
    std::set<uint64_t> ends;
    for (const auto &[o, t] : fields) ends.insert(t);
    ends.insert(it.size);
    auto block = [&](uint64_t o) -> std::optional<Bytes> {
        auto f = fields.find(o);
        if (f == fields.end()) return std::nullopt;
        const uint64_t t = f->second;
        auto e = ends.upper_bound(t);
        if (e == ends.end()) throw Stop("IndexError: list index out of range");
        const uint64_t s = std::min<uint64_t>(base + b + t, p.d.size()), en = std::min<uint64_t>(base + b + *e, p.d.size());
        return Bytes(p.d.begin() + std::ptrdiff_t(s), p.d.begin() + std::ptrdiff_t(std::max(s, en)));
    };
    auto head = [](const Bytes &d, size_t n) { return Bytes(d.begin(), d.begin() + std::ptrdiff_t(std::min(n, d.size()))); };
    auto words = [](Bytes d, std::optional<size_t> raw_at = std::nullopt, size_t stride = 0) {
        d.resize(d.size() / 4 * 4);
        Bytes out(d.size());
        for (size_t k = 0; k < d.size(); k += 4)
            for (int j = 0; j < 4; j++) out[k + j] = d[k + 3 - j];
        if (raw_at && int64_t(d.size()) - int64_t(*raw_at) - 3 > 0)
            for (size_t k = 0; int64_t(k) < int64_t(d.size()) - int64_t(*raw_at) - 3; k += stride)
                for (int j = 0; j < 4; j++) out[k + *raw_at + j] = d[k + *raw_at + j];
        return out;
    };
    auto sh = [](const Bytes &d) {
        Bytes out;
        for (size_t k = 0; k + 0x20 <= d.size() / 0x20 * 0x20; k += 0x20) {
            put32(out, quiet(uint32_t(d[k]) << 24 | uint32_t(d[k + 1]) << 16 | uint32_t(d[k + 2]) << 8 | d[k + 3]));
            out.insert(out.end(), d.begin() + std::ptrdiff_t(k + 4), d.begin() + std::ptrdiff_t(k + 0x20));
        }
        return out;
    };
    auto cat = [](Bytes a, const Bytes &c) { a.insert(a.end(), c.begin(), c.end()); return a; };
    const uint32_t nflags = u(0), cnt8 = u(8), nlocal = u(0x10);
    uint32_t n18 = u(0x18);
    std::map<uint64_t, Bytes> parts;
    if (auto d = block(0x28); d && cnt8) parts[0x30] = words(head(*d, 0x3cull * cnt8), 0x30, 0x3c);
    if (auto d = block(0x30); d && nlocal) parts[0x40] = words(head(*d, 0x48ull * nlocal), 0x30, 0x48);
    if (auto d = block(0x34)) parts[0x48] = cat(words(head(*d, 0x3c), 0x30, 0x3c), Bytes(4, 0xaa));
    // London train (ldn-train-multi, -lit): the sun intensity (+0x38) is the retail London levels' 886.71; the PS3 pak
    // stores 886.7106
    if ((stage == "ldn-train-multi" || stage == "ldn-train-multi-lit") && parts.count(0x48) && parts[0x48].size() >= 0x3c) {
        const float sun = 886.71f;
        std::memcpy(&parts[0x48][0x38], &sun, 4);
    }
    std::vector<std::string> gobo_names;
    std::vector<size_t> gobo_str;
    if (auto d = block(0x38); n18 && d && d->size() >= 0xa0ull * n18) {
        // projector (gobo) lights: PS3 0xa0 -> PS4 0xb0 {0x3c words (raw +0x30), pad, char* gobo texture, u64 0, 0x60
        // words}; one name string per entry after the entries (retail)
        std::vector<uint32_t> hashes;
        for (uint32_t k = 0; k < n18; k++) hashes.push_back(be32(*d, 0xa0ull * k + 0x3c));
        if (auto names = gobo(hashes); names && !names->empty()) {
            Bytes ent;
            for (uint32_t k = 0; k < n18; k++) {
                const Bytes e3(d->begin() + std::ptrdiff_t(0xa0ull * k), d->begin() + std::ptrdiff_t(0xa0ull * k + 0xa0));
                ent = cat(ent, words(head(e3, 0x3c), 0x30, 0x3c));
                ent = cat(ent, Bytes(4, 0xaa));
                ent = cat(ent, Bytes(16, 0));
                ent = cat(ent, words(Bytes(e3.begin() + 0x40, e3.end())));
            }
            for (const std::string &nm : *names) {
                gobo_str.push_back(ent.size());
                const std::string u8 = bg::utf8_of(nm);
                ent.insert(ent.end(), u8.begin(), u8.end());
                ent.push_back(0);
                while (ent.size() % 16) ent.push_back(0xaa);
            }
            parts[0x50] = ent;
            gobo_names = *names;
        }
    }
    if (n18 && gobo_names.empty()) {   // gobo (projector) lights dropped: no gobo texture match
        if (approx) ++*approx;
        n18 = 0;
    }
    if (auto d = block(0x3c)) parts[0x58] = words(*d);
    if (auto d = block(0x48)) parts[0x70] = words(head(*d, 16ull * u(0x24)));
    if (auto d = block(0x4c)) parts[0x78] = words(head(*d, 12ull * u(0x1c)));
    if (auto d = block(0x50)) parts[0x80] = sh(head(*d, 0x20ull * u(0x1c)));
    // fixes, London tunnel (n014): the PS3 bake of probes 3 and 4 (the lower two of the column at (924, -794)) is 15..30x
    // brighter than every other probe and lights the player white; they take probe 5's data (the same column, 14.5 m)
    if (tunnel_probes && parts.count(0x80) && parts[0x80].size() >= 6 * 0x20)
        for (int k : {3, 4}) std::copy(parts[0x80].begin() + 5 * 0x20, parts[0x80].begin() + 6 * 0x20, parts[0x80].begin() + k * 0x20);
    auto lb = blob("lighttable");
    lb->u32(nflags).u32(PAD32);
    if (nflags) lb->ptr(lb, 0xa0);
    else lb->u64(0);
    lb->u32(cnt8).u32(u(0xc)).u32(nlocal).u32(u(0x14)).u32(n18).u32(u(0x1c)).u32(u(0x20)).u32(u(0x24));
    size_t off = 0xa0 + (nflags ? ((nflags + 15) & ~15u) : 0);
    std::map<uint64_t, size_t> pos;
    for (const auto &[o4, d] : parts) {
        pos[o4] = off;
        off = (off + d.size() + 15) & ~size_t(15);
    }
    for (uint64_t o4 = 0x30; o4 < 0xa0; o4 += 8) {
        if (pos.count(o4)) lb->ptr(lb, int64_t(pos[o4]));
        else lb->u64(0);
    }
    if (lb->size() != 0xa0) throw Stop("AssertionError: light table header");
    if (nflags) {
        const Ref fl = bg::need(p, pg, b + 4);
        const uint64_t a = p.pbase(fl.first) + fl.second;
        const uint64_t s = std::min<uint64_t>(a, p.d.size()), e = std::min<uint64_t>(a + nflags, p.d.size());
        lb->raw(Bytes(p.d.begin() + std::ptrdiff_t(s), p.d.begin() + std::ptrdiff_t(std::max(s, e))));
        while (lb->size() % 16) lb->u8(0xaa);
    }
    for (const auto &[o4, d] : parts) {
        while (lb->size() < pos[o4]) lb->u8(0xaa);
        lb->raw(d);
    }
    while (lb->size() % 16) lb->u8(0xaa);
    for (size_t k = 0; k < gobo_names.size(); k++) lb->relocs.push_back({pos[0x50] + 0xb0 * k + 0x40, lb, int64_t(pos[0x50] + gobo_str[k])});
    item = P.item("LIGHT_TABLE_1", lb);
    return lb;
}

// ------------------------------------------------------------------------------------------------ WATER_DATA
// PS3 item {u32 5, u32 n, ptr objects} -> PS4 {u32 5, u32 n, ptr}; object 0xf0 -> 0x108: words 0..19 swapped (w1 =
// sid of the PS4 material key), +0x50 verts*, +0x58 null, +0x60 idx*, words 23..49, pad, 0, 0, words 51..59, 0; data
// blocks after the objects (16-aligned, verts then idx): grid water (4-byte texels) raw + 8 swapped u32; mesh water
// (40-byte vertices, per-word byte orders) + swapped u16 triangle indices. The vertex byte orders are those of every
// retail PS4 water mesh against its PS3 source (60 paks, 9178 vertices, one order per word): words 0..2 floats, words
// 3..5, 8, 9 two u16 each, word 6 one u16 then two bytes kept in order, word 7 two bytes kept then one u16.
std::shared_ptr<Blob> water_blob(const Pak &p, const std::function<std::string(const std::string &)> &matkey) {
    const auto obs = bg::water_objects(p);
    if (obs.empty()) return nullptr;
    static const char *VPERM[] = {"3210", "3210", "3210", "1032", "1032", "1032", "1023", "0132", "1032", "1032"};
    auto B = blob("water");
    B->u32(5).u32(obs.size()).ptr(B, 0x10);
    struct Body {
        Bytes out, verts, idx;
    };
    std::vector<Body> body;
    for (const auto &[o, mname] : obs) {
        const auto [pg, off] = o;
        const uint64_t base = p.pbase(pg) + off;
        auto w = [&](int i) {
            const uint64_t a = base + 4ull * i;
            if (a + 4 > p.d.size()) throw Stop("struct.error: water object past the end");
            return Bytes(p.d.begin() + std::ptrdiff_t(a), p.d.begin() + std::ptrdiff_t(a + 4));
        };
        auto u = [&](int i) { return be32(p.d, base + 4ull * i); };
        Body bd;
        auto rev = [&](int i) { const Bytes x = w(i); bd.out.insert(bd.out.end(), x.rbegin(), x.rend()); };
        for (int i = 0; i < 20; i++) rev(i);
        if (mname && !mname->empty()) set32(bd.out, 4, sidu(matkey(*mname)));
        const Ref rv = bg::need(p, pg, off + 0x50), ri = bg::need(p, pg, off + 0x58);
        bd.out.resize(bd.out.size() + 24, 0);   // +0x50 verts, +0x58 null, +0x60 idx
        for (int i = 23; i < 50; i++) rev(i);
        put32(bd.out, PAD32);   // PS4 w53: pad (techniques pointer dropped); w54..w55 0
        bd.out.resize(bd.out.size() + 8, 0);
        for (int i = 51; i < 60; i++) rev(i);
        put32(bd.out, 0);
        if (bd.out.size() != 0x108) throw Stop("AssertionError: water object size");
        const uint32_t nv = u(18), nt = u(19);
        const ORef vend = bg::res(p, pg, off + 0x54);
        std::optional<uint64_t> vsize;
        if (vend && vend->first == rv.first) vsize = vend->second - rv.second;
        const uint64_t stride = (nv && vsize && *vsize && *vsize / nv >= 40) ? 40 : 4;
        const uint64_t va = p.pbase(rv.first) + rv.second;
        const uint64_t vs = std::min<uint64_t>(va, p.d.size()), ve = std::min<uint64_t>(va + uint64_t(nv) * stride, p.d.size());
        const Bytes vb(p.d.begin() + std::ptrdiff_t(vs), p.d.begin() + std::ptrdiff_t(std::max(vs, ve)));
        if (stride == 4)
            bd.verts = vb;
        else
            for (uint32_t k = 0; k < nv; k++)
                for (int j = 0; j < 10; j++)
                    for (int c = 0; c < 4; c++) bd.verts.push_back(vb.at(40ull * k + 4 * j + uint64_t(VPERM[j][c] - '0')));
        const uint64_t ib = p.pbase(ri.first) + ri.second;
        if (stride == 4)
            for (int k = 0; k < 8; k++)
                for (int c = 3; c >= 0; c--) bd.idx.push_back(p.d.at(ib + 4ull * k + c));
        else
            for (uint64_t k = 0; k < 3ull * nt; k++) {
                bd.idx.push_back(p.d.at(ib + 2 * k + 1));
                bd.idx.push_back(p.d.at(ib + 2 * k));
            }
        body.push_back(std::move(bd));
    }
    const size_t objstart = B->size();
    for (const Body &bd : body) B->raw(bd.out);
    while (B->size() % 16) B->u32(PAD32);
    for (size_t k = 0; k < body.size(); k++) {
        B->pad(16);
        const size_t vo = B->size();
        B->raw(body[k].verts);
        const size_t io = B->size();
        B->raw(body[k].idx);
        const size_t o = objstart + 0x108 * k;
        set64(B->b, o + 0x50, 0);
        set64(B->b, o + 0x60, 0);
        B->relocs.push_back({o + 0x50, B, int64_t(vo)});
        B->relocs.push_back({o + 0x60, B, int64_t(io)});
    }
    return B;
}

// ------------------------------------------------------------------------------------------------ paramfix ('mb')
// neutralise the foreign constants a fallback template brings: for params the PS3 material does not set itself, on
// non-exact prime-shader materials (not sky, not a same-file template): colour tints / brightness 1, uv scale 1, uv
// offset / scroll 0, distortion 0, facing / border tint 1, rim 0, incandescence 0 (unless emissive by name). A value
// array shared with a material that must keep it is not touched.
Bytes paramfix(Bytes d, const Plan &plan, const std::map<std::string, std::set<std::string>> *uv_kept = nullptr) {
    const Pak q(d, "stage");
    const auto gs = q.items_of("GEOMETRY_1");
    if (gs.empty()) return d;
    const uint32_t pg = gs[0].page;
    const uint64_t b = gs[0].data_off();
    auto S = [&](uint32_t a, uint64_t o) {
        const ORef r = bg::res(q, a, o);
        return r ? q.pstr(r->first, r->second) : std::string();
    };
    const uint64_t nmat = q.u64(q.pbase(pg) + b + 0x48);
    const ORef mr = bg::res(q, pg, b + 0x50);
    auto digit_end = [](const std::string &s, const std::string &pre) { return s.size() == pre.size() + 1 && starts_with(s, pre) && std::isdigit((unsigned char)s.back()); };
    auto rule = [&](const std::string &pn) -> std::optional<float> {
        if (digit_end(pn, "g_colorTint") || digit_end(pn, "g_colorBrightness") || digit_end(pn, "g_uvScale") || (!g_u2 && digit_end(pn, "g_normalStrength"))) return 1.0f;
        if (digit_end(pn, "g_uvOffsetU") || digit_end(pn, "g_uvOffsetV") || digit_end(pn, "g_timeScrollU") || digit_end(pn, "g_timeScrollV")) return 0.0f;
        if (digit_end(pn, "g_distortionIntensity") || pn == "g_distortionStrength") return 0.0f;
        if (digit_end(pn, "g_facingTintIn") || digit_end(pn, "g_facingTintOut") || pn == "g_diffuseColorBorderTint") return 1.0f;
        if (digit_end(pn, "g_rim") || pn == "g_incandescenceStrength" || (!g_u2 && has(pn, "g_caustics") && ends_with(pn, "Intensity"))) return 0.0f;
        return std::nullopt;
    };
    static const std::regex EMISSIVE("lamp|light|fire|glow|neon|lava|candle|torch|screen|incand|emissive|bulb|sign|flame|ember|sun");
    std::set<uint64_t> keep_off;
    struct Todo {
        uint64_t off;
        uint32_t cnt;
        float val;
    };
    std::vector<Todo> todo;
    for (uint64_t i = 0; i < (mr ? nmat : 0); i++) {
        const uint32_t mp = mr->first;
        const uint64_t mo = mr->second + 0x48 * i;
        const std::string name = S(mp, mo), shader = S(mp, mo + 8);
        const uint32_t npar = rd32le(q.d, q.pbase(mp) + mo + 0x34);
        const ORef pr = bg::res(q, mp, mo + 0x20);
        std::string k = name.substr(0, name.find(','));
        std::string n3 = k;
        if (k.find(':') != std::string::npos) std::replace(n3.begin(), n3.end(), ':', '/');
        const PlanMat *e = plan.get(n3);
        const size_t sl = n3.rfind('/');
        const bool samefile = e && e->key.substr(0, e->key.find(':')) == (sl == std::string::npos ? n3 : n3.substr(0, sl));
        std::string kl = k;
        for (char &c : kl) c = char(std::tolower((unsigned char)c));
        const bool frozen = shader != "prime-shader.fx" || kl.find("sky") != std::string::npos || (e && e->exact) || samefile;
        std::set<std::string> own;
        if (e) {
            for (const auto &[pk, pv] : e->ps3params) own.insert(pk);
            // the parts of packed PS3 names and the old shaders' one scroll speed count as set by the PS3 material (the
            // material writer took their values; g_fTimeScrollX / Y = g_timeScrollU1 / V1)
            for (const auto &[pk, pv] : packed_parts(e->ps3params)) own.insert(pk);
            // the colour layers' tints that took a lost grime-layer tint (grime_tint) keep their written values
            std::vector<std::string> pnames;
            for (uint32_t kk = 0; kk < (pr ? npar : 0); kk++) pnames.push_back(S(pr->first, pr->second + 0x18 * kk));
            for (int c : grime_tint(*e, pnames).layers) {
                own.insert("g_colorBrightness" + std::to_string(c));
                own.insert("g_colorTint" + std::to_string(c));
            }
            if (!g_u2 && uv_kept)
                if (auto uk = uv_kept->find(n3); uk != uv_kept->end())
                    for (const std::string &pk : uk->second) own.insert(pk);
        }
        std::string em = n3;
        if (n3.find('/') != std::string::npos) {   // n3.rsplit('/', 2)[-2]
            const size_t a = n3.rfind('/');
            const size_t a2 = a == 0 ? std::string::npos : n3.rfind('/', a - 1);
            em = a2 == std::string::npos ? n3.substr(0, a) : n3.substr(a2 + 1, a - a2 - 1);
        }
        const bool emissive = std::regex_search(em, EMISSIVE);
        for (uint32_t kk = 0; kk < (pr ? npar : 0); kk++) {
            const uint64_t po = pr->second + 0x18 * kk;
            const std::string pn = S(pr->first, po);
            const ORef vr = bg::res(q, pr->first, po + 8);
            const uint32_t cnt = rd32le(q.d, q.pbase(pr->first) + po + 0x10);
            if (!(vr && cnt > 0 && cnt < 64)) continue;
            const uint64_t off = q.pbase(vr->first) + vr->second;
            std::optional<float> val;
            if (!frozen && !own.count(pn)) val = rule(pn);
            if (pn == "g_incandescenceStrength" && emissive) val.reset();
            if (!val) keep_off.insert(off);
            else todo.push_back({off, cnt, *val});
        }
    }
    bool changed = false;
    Bytes out = d;
    for (const Todo &t : todo) {
        if (keep_off.count(t.off)) continue;
        std::vector<uint32_t> old(t.cnt), nw(t.cnt);
        bool diff = false;
        for (uint32_t j = 0; j < t.cnt; j++) {
            old[j] = rd32le(out, t.off + 4 * j);
            float ov;
            std::memcpy(&ov, &old[j], 4);
            const float v = j < 3 ? t.val : ov;
            nw[j] = j < 3 ? f32b(double(t.val)) : quiet(old[j]);
            if (j < 3 && std::fabs(double(ov) - double(v)) > 1e-6) diff = true;
        }
        if (diff) {
            for (uint32_t j = 0; j < t.cnt; j++) set32(out, t.off + 4 * j, nw[j]);
            changed = true;
        }
    }
    return changed ? out : d;
}

}  // namespace

// ------------------------------------------------------------------------------------------------ cube maps
std::optional<Bytes> cube_texels(const PakTexture &t3, const Bytes &data, int bpb) {
    const uint32_t w = t3.width, h = t3.height, mips = t3.mips;
    const uint64_t face = tc::ps3_linear_size(w, h, mips, bpb), stride = (face + 127) / 128 * 128;
    if (data.size() < stride * 5 + face) return std::nullopt;
    Bytes out;
    uint64_t o = 0;
    for (auto [mw, mh] : tc::mip_dims(w, h, mips)) {
        auto [bw, bh] = tc::blocks(mw, mh, true);
        std::vector<Bytes> tiles;
        for (int k = 0; k < 6; k++) {
            const uint64_t a = k * stride + o, n = uint64_t(bw) * bh * bpb;
            const uint64_t s = std::min<uint64_t>(a, data.size()), e = std::min<uint64_t>(a + n, data.size());
            tiles.push_back(tc::tile_mip(data.data() + s, e > s ? e - s : 0, bw, bh, bpb));
        }
        for (int k = 0; k < 8; k++) out.insert(out.end(), tiles[std::min(k, 5)].begin(), tiles[std::min(k, 5)].end());
        o += uint64_t(bw) * bh * bpb;
    }
    return out;
}

std::optional<Bytes> cube_texels_argb(const PakTexture &t3, const Bytes &data, uint32_t remap, bool sky) {
    const uint32_t w = t3.width, h = t3.height, mips = t3.mips;
    std::vector<uint64_t> sizes;
    for (uint32_t m = 0; m < mips; m++) sizes.push_back(uint64_t(std::max(1u, m < 32 ? w >> m : 0)) * std::max(1u, m < 32 ? h >> m : 0) * 4);
    uint64_t face = 0;
    for (uint64_t s : sizes) face += s;
    const uint64_t stride = (face + 127) / 128 * 128;
    if (data.size() < stride * 5 + face) return std::nullopt;
    Bytes out;
    uint64_t mo = 0;
    for (uint32_t m = 0; m < mips; m++) {
        const uint32_t mw = std::max(1u, m < 32 ? w >> m : 0), mh = std::max(1u, m < 32 ? h >> m : 0);
        const uint32_t bw = (mw + 3) / 4, bh = (mh + 3) / 4;
        std::vector<Bytes> tiles;
        for (int k = 0; k < 6; k++) {
            const uint64_t a = k * stride + mo;
            const Bytes face_d(data.begin() + std::ptrdiff_t(std::min<uint64_t>(a, data.size())), data.begin() + std::ptrdiff_t(std::min<uint64_t>(a + sizes[m], data.size())));
            const Bytes bc = sky ? tc::sky::encode_bc3(tc::sky::ps3_deswizzle_argb8(face_d, mw, mh, remap)) : tc::encode_bc3(tc::ps3_deswizzle_argb8(face_d, mw, mh, remap));
            tiles.push_back(tc::tile_mip(bc.data(), bc.size(), bw, bh, 16));
        }
        for (int k = 0; k < 8; k++) out.insert(out.end(), tiles[std::min(k, 5)].begin(), tiles[std::min(k, 5)].end());
        mo += sizes[m];
    }
    return out;
}

namespace {

// cubefix ('mb'): descs copied from a retail template keep the retail cube texels and +0x20 0x060f0000 but type 1:
// set type 2; then every resident type-1 desc whose short path is a PS3 cube map gets retail-layout cube texels
Bytes cubefix(Bytes d, const fs::path &ps3) {
    {
        const Pak q(d, "stage");
        bool fixed = false;
        for (const PakTexture &t : q.textures())
            if (t.type == 1 && (t.unk20 >> 24) == 6) {
                set32(d, q.pbase(t.page) + t.off + 0x20 + 0x18, 2);
                fixed = true;
            }
        (void)fixed;
    }
    const Pak q4(d, "stage"), q3(ps3);
    std::map<std::string, PakTexture> cubes3;
    for (const PakTexture &t : q3.textures())
        if (t.type == 2) cubes3[short_of(t.path)] = t;
    Bytes extra;
    const uint64_t vbase_len = q4.h[8];
    bool any = false;
    for (const PakTexture &t : q4.textures()) {
        if (t.type != 1 || (t.unk34 != 2 && t.unk34 != 3)) continue;
        auto ci = cubes3.find(short_of(t.path));
        if (ci == cubes3.end()) continue;
        const PakTexture &t3 = ci->second;
        const auto f = tc::ps3_format(t3);
        if (!f) continue;
        std::string kind = f->kind;
        std::optional<Bytes> tex;
        if (f->compressed) tex = cube_texels(t3, q3.vram_bytes(t3.vramOffset, t3.vramSize), f->bpb);
        else if (kind == "A8R8G8B8") {
            tex = cube_texels_argb(t3, q3.vram_bytes(t3.vramOffset, t3.vramSize), t3.gcmRemapCtl & 0xffff);
            kind = "DXT5";
        } else
            continue;
        if (!tex) continue;
        while ((vbase_len + extra.size()) % 0x100) extra.push_back(0);
        const uint64_t voff = vbase_len + extra.size();
        extra.insert(extra.end(), tex->begin(), tex->end());
        const uint64_t db = q4.pbase(t.page) + t.off + 0x20;
        const uint32_t fmt4 = kind == "DXT1" ? 0x48 : kind == "DXT5" ? 0x4e : 0x4b;
        set64(d, db + 8, voff);
        set32(d, db + 0x10, uint32_t(tex->size()));
        const uint32_t vals[6] = {2, fmt4, 0x060f0000, t3.mips, t3.width, t3.height};
        for (int k = 0; k < 6; k++) set32(d, db + 0x18 + 4 * k, vals[k]);
        // the GEOMETRY_1 texture entry {hash, size class, 0x101, -1, 0, cls, 0}
        const uint8_t hb[4] = {uint8_t(t.hash), uint8_t(t.hash >> 8), uint8_t(t.hash >> 16), uint8_t(t.hash >> 24)};
        for (auto it = std::search(d.begin(), d.end(), hb, hb + 4); it != d.end(); it = std::search(it + 1, d.end(), hb, hb + 4)) {
            const size_t i = size_t(it - d.begin());
            if (i + 16 > d.size()) throw Stop("struct.error: texture entry past the end");
            if (rd32le(d, i + 8) == 0x101 && rd32le(d, i + 12) == 0xffffffffu && int64_t(i) < q4.vram_base) {
                set32(d, i + 4, 0x100);
                set32(d, i + 0x14, fmt4 == 0x48 ? 4 : 5);
            }
        }
        any = true;
    }
    if (!any) return d;
    d.insert(d.end(), extra.begin(), extra.end());
    set32(d, 0x20, uint32_t(vbase_len + extra.size()));
    return d;
}

}  // namespace

namespace {

// ps4stage.convert: pass 1 measures the longest length of every uniform per-vertex value, pass 2 writes the pak
Bytes convert_two_pass(const fs::path &ps3, const std::string &lv, const Plan &plan, const Bundle &bundle, const Options &o,
                       std::map<std::string, std::set<std::string>> *uv_kept = nullptr) {
    const Pak p(ps3);
    Uni U;
    U.collecting = true;
    convert_once(p, lv, plan, bundle, o, U, false);
    U.plan = U.collect;
    U.collecting = false;
    U.bufs.clear();
    U.seen.clear();
    Bytes data = convert_once(p, lv, plan, bundle, o, U, true, uv_kept);
    for (auto &[k, b] : U.bufs) b->relocs.clear();
    return data;
}

}  // namespace

namespace {

// U3: a PS3 material of the older shaders names its constants differently ('g_cDiffuse', 'g_fSpecularScale_...') from the
// prime-shader template that draws it, so the template kept its own values: the ice plain around Facility was white
// instead of almost black. Each older constant that means the same in both programs gets its prime-shader name here,
// before anything reads the PS3 values. A strength the PS3 program is given but never reads is 0: it draws no such light.
// Without a prime-shader constant of the same meaning: metalness, the water's refraction, depth colour, wave strength,
// foam and edge blend, and the Fresnel amounts of a water (they mix reflection and refraction; the template's set the opacity).
void add_prime_names(const Pak &p, Plan &plan, const Bundle &bundle) {
    auto older = [](const std::string &k) { return k.size() > 3 && (starts_with(k, "g_f") || starts_with(k, "g_c")) && std::isupper((unsigned char)k[3]); };
    for (auto &[name, e] : plan.mats) {
        if (e.exact || std::none_of(e.ps3params.begin(), e.ps3params.end(), [&](const auto &c) { return older(c.first); })) continue;
        const auto rec = std::find_if(bundle.mats.begin(), bundle.mats.end(), [&, pk = std::make_pair(e.pak, e.key)](const auto &m) { return m.first == pk; });
        if (rec == bundle.mats.end() || rec->second.shader != "prime-shader.fx") continue;
        // per program, the main one first (the lights' own programs follow)
        const auto reads = fp::constant_reads(p, name);
        auto read = [&](const std::string &c) {   // the components any program reads; nothing when none is given the constant
            std::optional<std::string> r;
            for (const auto &pass : reads)
                if (auto i = pass.find(c); i != pass.end()) r = r.value_or("") + i->second;
            return r;
        };
        const bg::Params ps3 = e.ps3params;
        auto get = [&](const char *k) { return bg::param(ps3, k); };
        auto put = [&](const std::string &k, const std::vector<double> &v) {
            if (!bg::param(e.ps3params, k)) e.ps3params.push_back({k, v});
        };
        auto same = [&](const char *from, const std::string &to) {
            if (const auto *v = get(from)) put(to, *v);
        };
        auto strength = [&](const char *from, const char *to) {
            const auto r = read(from);
            if (const auto *v = get(from); v && r) put(to, r->empty() ? std::vector<double>{0.0} : *v);
        };
        same("g_cDiffuse", "g_colorTint1");
        same("g_cDiffuse2", "g_colorTint2");
        same("g_fDiffuseScale", "g_colorBrightness1");
        same("g_fUvScale", "g_uvScale1");
        same("g_fUvScale2", "g_uvScale2");
        strength("g_fSpecularScaleEnvMap", "g_specularEnvironmentStrength");
        strength("g_fReflectionBrightness", "g_specularEnvironmentStrength");
        // {scale, exponent, metalness}: a main program that works out the highlight itself multiplies it by the scale twice;
        // the others multiply the lights' finished highlight by it once
        const char *shine = "g_fSpecularScale_fSpecularExponentMax_fMetalness";
        const auto shown = read(shine);
        if (const auto *v = get(shine); v && v->size() >= 2 && shown) {
            const auto m = reads[0].find(shine);
            const bool twice = m != reads[0].end() && has(m->second, "y") && std::count(m->second.begin(), m->second.end(), 'x') == 2;
            put("g_specularBrightness", {!has(*shown, "x") ? 0.0 : twice ? (*v)[0] * (*v)[0] : (*v)[0]});
            if (has(*shown, "y")) put("g_specularExponentMax", {(*v)[1]});
        }
        strength("g_fIncandescenceStrength", "g_incandescenceStrength");   // (of the tinted colour: a template without a tint gets it baked in)
        same("g_fIncandescenceMaskStength", "g_incandescenceMaskStength");
        if (get("g_fRefractionBrightness")) {   // a water: both move their wave maps on two flow phases (the template's on UV 4)
            if (const auto *v = get("g_fUvScale_fUv2Scale"); v && !v->empty()) put("g_uvScale4", {(*v)[0]});
            if (const auto *v = get("g_fFlowTimeIntervalInSecs_fFlowUvScrollDistance"); v && v->size() >= 2) {
                put("g_flowTimeIntervalInSecs", {(*v)[0]});
                put("g_flowUvScrollDistance", {(*v)[1]});
            }
        } else {   // Fresnel sets the opacity in both
            same("g_fBumpScale", "g_normalStrength1");
            for (const char *f : {"Exponent", "ClampStart", "ClampEnd", "IncidenceAng0Amt", "IncidenceAng90Amt"}) same((std::string("g_fFresnel") + f).c_str(), std::string("g_fresnel") + f);
        }
    }
}

}  // namespace

uint32_t gobo_hash(const std::string &ps3_path) {
    const size_t a = ps3_path.find("art/");
    return a == std::string::npos ? 0 : sid(ps3_path.substr(a));
}
// the projector lights' texture hashes the level's own textures do not have (the hash is the string id of 'art/...ndb')
std::set<uint32_t> missing_gobos(const Pak &p) {
    std::set<uint32_t> out;
    for (const PakItem &it : p.items_of("LIGHT_TABLE_1")) {
        const uint64_t b = it.data_off();
        const uint32_t n = p.pu32(it.page, b + 0x18);
        const ORef e = bg::res(p, it.page, b + 0x38);
        for (uint32_t k = 0; e && k < n; k++) out.insert(p.pu32(e->first, e->second + 0xa0ull * k + 0x3c));
    }
    if (!out.empty())
        for (const PakTexture &t : p.textures()) out.erase(gobo_hash(t.path));
    return out;
}

Bytes lights_convert(const fs::path &ps3, const std::string &level) {
    const Pak p(ps3);
    PakWriter w;
    AutoPages P(w);
    auto words = [&](const char *type, size_t n, bool swap = false) {   // a small item's words; 0 without the PS3 item
        auto b = blob(type);
        const auto its = p.items_of(type);
        for (size_t k = 0; k < n; k++) b->u32(its.empty() ? 0 : p.pu32(its[0].page, its[0].data_off() + 4 * (swap ? n - 1 - k : k)));
        return P.item(type, b);
    };
    std::vector<std::shared_ptr<PakWItem>> targets = {words("LEVEL_INFO_1", 1)};
    if (!p.items_of("LEVEL_OFFSET_1").empty()) targets.push_back(words("LEVEL_OFFSET_1", 3));
    auto di = blob("debuginfo");
    di->ptr(di, 0x10).u32(PAD32).u32(PAD32);
    di->cstr(bg::utf8_of(level));
    targets.push_back(P.item("DEBUG_INFO_1", di));
    targets.push_back(words("LEVEL_PATS_1", 2, true));
    std::shared_ptr<PakWItem> light;
    convert_light_table(p, P, [](const std::vector<uint32_t> &) { return std::nullopt; }, light, false, nullptr, level);
    if (!light) throw Stop("lights: " + level + " has no light table");
    targets.push_back(light);
    targets.push_back(P.item("ATTACHED_FG_MAPPING", attached_blob(p, {})));
    for (const auto &cb : havok_bg_blobs(p, true)) targets.push_back(P.item("COLLISION_DATA_HAVOK_BG", cb));
    auto tf = blob("tagfloat");
    tf->u32(0);
    targets.push_back(P.item("TAG_FLOAT", tf));
    make_login_and_vram_page(w, w.page(), targets, {});
    Bytes data = w.build();
    for (const auto &pg : w.pages)   // break the self-reference cycles (blobs pointing into themselves)
        for (auto &part : pg->parts)
            if (auto *it = std::get_if<std::shared_ptr<PakWItem>>(&part)) (*it)->data->relocs.clear();
    return data;
}

Bytes stage_convert(const fs::path &ps3, const Options &o) {
    // a projector light can name a texture only another level of its area carries (co-op Syria): its name from there
    std::map<uint32_t, std::string> gobos;
    if (o.gobo_names)
        if (const std::set<uint32_t> miss = missing_gobos(Pak(ps3)); !miss.empty()) gobos = o.gobo_names(miss);
    std::vector<std::string> gobo_shorts;
    for (const auto &[h, s] : gobos) gobo_shorts.push_back(s);
    Plan plan = make_plan(ps3, o.res, o.fixes ? o.water_templates : fs::path(), o.exclude, o.fixes ? o.pak_dir : fs::path(), o.pins, o.ptwins, o.u2_any_twin, gobo_shorts);   // fixes: water templates scored (batch98)
    const std::string lv = plan.stage;
    if (o.plan_summary) {
        size_t ne = 0;
        std::set<std::string> paks;
        for (const auto &[n, e] : plan.mats) ne += e.exact, paks.insert(e.pak);
        *o.plan_summary = fmt("%s: %zu materials, %zu exact, %zu fallback; %zu source paks; %zu textures requested", lv.c_str(), plan.mats.size(), ne,
                              plan.mats.size() - ne, paks.size(), plan.req_tex.size());
    }
    fs::create_directories(o.plan_dir);
    {
        const std::string pj = plan_json(plan);
        write_text(o.plan_dir / upath(lv + ".plan.json"), pj);   // as json.dump wrote it (text mode)
    }
    Bundle bundle = extract(o.pak_dir, plan);
    if (!g_u2 && o.fixes) add_prime_names(Pak(ps3), plan, bundle);
    for (const auto &[h, s] : gobos) bundle.gobo_tex.push_back({fmt("%08x", h), s});
    std::map<std::string, std::set<std::string>> uv_kept;
    Bytes data = convert_two_pass(ps3, lv, plan, bundle, o, &uv_kept);
    if (o.mapbuild) {
        data = paramfix(std::move(data), plan, &uv_kept);
        data = cubefix(std::move(data), ps3);
    }
    return data;
}

}  // namespace u3::stage

namespace u3::stage {
namespace {

// build_skies.py: the retail sky-clouds.fx templates and, per PS3 sky material, the template and the PS3 texture
// (by the material's texture order) for each template binding
const std::map<std::string, std::pair<std::string, std::string>> &sky_templates() {
    static const std::map<std::string, std::pair<std::string, std::string>> T = {
        {"SUN", {"sky-chateau-multi.pak", "levels/sky/-big3/sky-chateau-multi:default"}},
        {"PLAIN", {"sky-highrise-multi.pak", "levels/sky/-big3/mp-coop/sky-highrise-multi:default"}},
        {"UNDER", {"sky-grave-03-docks.pak", "levels/sky/-big3/sky-grave-03-docks-undersky:default"}},
        {"DIG", {"sky-dig-coop.pak", "levels/sky/-big3/mp-coop/sky-dig-coop:default"}},
        {"LW", {"sky-london-wide.pak", "levels/sky/-big3/sky-london-wide:default"}},
        {"LWM", {"sky-london-wide.pak", "levels/sky/-big3/sky-london-wide-moon:default"}},
        {"GR", {"sky-grave-03-docks.pak", "levels/sky/-big3/sky-grave-03-docks:default"}},
        {"HC", {"sky-horse-chase.pak", "levels/sky/-big3/sky-horse-chase:default"}},
        {"SYN", {"sky-syria.pak", "levels/sky/-big3/sky-syria-night:default"}}};
    return T;
}
struct SkyMapEntry {
    std::string lv, tail, t;
    std::vector<std::pair<std::string, int>> bm;
};
const std::vector<SkyMapEntry> &sky_map() {
    const std::string S = "g_tSkyColorMap", R = "g_tNdFetchSkyColorReflectionMap", CM = "g_tNdFetchCloudMaskMap", CM2 = "g_tNdFetchCloudMask2Map",
                      CC = "g_tNdFetchCloudColorMap", CC2 = "g_tNdFetchCloudColor2Map", F = "g_tFadeMaskMap", FL = "g_tNdFetchFlowTextureMap",
                      DM = "g_tNdDistortionMaskMap", MC = "g_tNdFetchMoonColorMap", MM = "g_tNdFetchMoonMaskMap", CYL = "g_tNdFetchCylinderCloudMaskMap",
                      NOI = "g_tNdFetchUvNoiseColorMap";
    const std::vector<std::pair<std::string, int>> LWB = {{S, 0}, {CM, 1}, {CM2, 2}, {F, 3}, {R, 4}}, SR = {{S, 0}, {R, 1}};
    static const std::vector<SkyMapEntry> M = {
        {"sky-air-multi", "sky-airport-multi", "SUN", SR},
        {"sky-cave-multi-2", "sky-cave-multi", "LW", LWB},
        {"sky-fort-coop-b", "sky-fort-coop-b", "SUN", SR},
        {"sky-fort-multi", "sky-fort-multi", "DIG", {{S, 0}, {CC, 1}, {CM, 2}, {CC2, 1}, {CM2, 3}, {F, 4}, {R, 5}}},
        {"sky-gompa-mp", "sky-gompa-multi-3", "LWM", {{S, 0}, {CM, 1}, {CM2, 2}, {F, 3}, {R, 4}, {MC, 5}, {MM, 6}}},
        {"sky-gompa-mp", "sky-gompa-multi-moon", "LWM", {{S, 0}, {CM, 1}, {CM2, 2}, {F, 3}, {MC, 4}, {MM, 5}, {R, 6}}},
        {"sky-grave-multi", "sky-grave-multi", "GR", {{S, 0}, {CM, 1}, {CM2, 2}, {F, 3}, {FL, 4}, {R, 5}}},
        {"sky-grave-multi", "sky-grave-multi-undersky", "UNDER", SR},
        {"sky-ldn-streets-multi", "sky-ldn-streets-multi", "LW", LWB},
        {"sky-mon-coop-b", "sky-mon-coop-b", "SUN", SR},
        {"sky-oasis-multi", "sky-oasis-multi", "HC", {{S, 0}, {CM, 1}, {CM2, 1}, {F, 2}, {FL, 3}, {DM, 4}, {R, 5}}},
        {"sky-ruins-multi", "sky-ruins-multi", "PLAIN", SR},
        {"sky-sham-multi", "sky-sham-multi", "LW", LWB},
        {"sky-temple-multi", "sky-temple-multi", "SUN", SR},
        {"sky-train-wreck-multi", "sky-train-wreck-multi", "LW", LWB},
        {"sky-village-multi", "sky-village-multi-2", "LW", LWB},
        {"sky-warzone-multi", "sky-warzone-multi", "LW", LWB},
        {"sky-yemen-mp", "sky-yemen-multi", "DIG", {{S, 0}, {CC, 1}, {CM, 2}, {CC2, 1}, {CM2, 3}, {F, 4}, {R, 6}}},
        {"sky-drydock", "sky-drydock-special", "GR", {{S, 0}, {CM, 1}, {CM2, 2}, {F, 3}, {FL, 4}, {R, 5}}},
        {"sky-old-quarter", "sky-old-quarter", "SYN", {{CM, 0}, {CM2, 1}, {F, 2}, {CYL, 3}, {NOI, 4}, {R, 5}}}};
    return M;
}

std::mutex g_sky_lock;
std::map<std::string, std::shared_ptr<const Bundle>> g_sky_bundles;   // the one shared template bundle, per PS4 pak dir

std::shared_ptr<const Bundle> sky_bundle(const fs::path &pak_dir) {
    std::lock_guard<std::mutex> lock(g_sky_lock);
    auto &b = g_sky_bundles[utf8(pak_dir)];
    if (!b) {
        std::vector<std::pair<std::string, std::string>> mats;
        std::vector<std::string> techs;
        for (const SkyMapEntry &e : sky_map()) {
            const auto &t = sky_templates().at(e.t);
            if (std::find(mats.begin(), mats.end(), t) == mats.end()) mats.push_back(t);
            if (std::find(techs.begin(), techs.end(), t.first) == techs.end()) techs.push_back(t.first);
        }
        b = std::make_shared<const Bundle>(extract_req(pak_dir, mats, {}, techs));
    }
    return b;
}

std::vector<std::string> slash_parts(const std::string &s) {
    std::vector<std::string> v;
    size_t a = 0;
    for (size_t k = 0;; k++)
        if (k == s.size() || s[k] == '/') {
            v.push_back(s.substr(a, k - a));
            if (k == s.size()) break;
            a = k + 1;
        }
    return v;
}

// every retail sky-clouds.fx material (the retail sky paks 'sky-*.pak'): pak, key ('dir/file:variant'), its parameter
// names and its binding names. A sky-clouds.fx material's feature set (its EFFECT permutation) shows in exactly the
// parameters it carries, so a retail material with the PS3 material's parameter set has the PS3 sky's features.
struct SkyTemplate {
    std::string pak, key;
    std::set<std::string> params, binds;
    uint32_t nfeat = 0;   // its feature count: features without parameters (e.g. ND_CLOUD_SKY_COLOR_LAYER_1) leave the set unchanged
};
std::mutex g_sky_tmpl_lock;
std::map<std::string, std::vector<SkyTemplate>> g_sky_tmpl;
const std::vector<SkyTemplate> &retail_sky_templates(const fs::path &pak_dir) {
    std::lock_guard<std::mutex> lock(g_sky_tmpl_lock);
    auto [it, fresh] = g_sky_tmpl.try_emplace(utf8(pak_dir));
    if (!fresh) return it->second;
    std::vector<std::string> names;
    for (const auto &e : u3::ps4_dir(utf8(pak_dir))) {
        const std::string fn = utf8(e.path().filename());
        if (starts_with(fn, "sky-") && ends_with(fn, ".pak") && !ends_with(fn, "-ingame12.pak")) names.push_back(fn);
    }
    std::sort(names.begin(), names.end());
    for (const std::string &fn : names) {
        const Pak q(pak_dir / upath(fn));
        for (const PakItem &g : q.items_of("GEOMETRY_1")) {
            const uint64_t n = q.u64(q.pbase(g.page) + g.data_off() + 0x48);
            const ORef r = bg::res(q, g.page, g.data_off() + 0x50);
            if (!r) continue;
            auto str = [&](uint32_t pg, uint64_t off) {
                const ORef s = bg::res(q, pg, off);
                return s ? q.pstr(s->first, s->second) : std::string();
            };
            for (uint64_t i = 0; i < n; i++) {
                const uint64_t o = r->second + i * 0x48, mb = q.pbase(r->first) + o;
                if (str(r->first, o + 8) != "sky-clouds.fx") continue;
                SkyTemplate t;
                t.pak = fn;
                const std::string name = str(r->first, o);
                t.key = name.substr(0, name.find(','));
                const uint32_t np = rd32le(q.d, mb + 0x34), nb = rd32le(q.d, mb + 0x38);
                t.nfeat = rd32le(q.d, mb + 0x30);
                if (const ORef pr = bg::res(q, r->first, o + 0x20))
                    for (uint32_t k = 0; k < np; k++) t.params.insert(str(pr->first, pr->second + 0x18 * k));
                if (const ORef br = bg::res(q, r->first, o + 0x28))
                    for (uint32_t k = 0; k < nb; k++) t.binds.insert(str(br->first, br->second + 0x28 * k));
                it->second.push_back(std::move(t));
            }
        }
    }
    return it->second;
}

}  // namespace

bool sky_level(const std::string &lv) {
    for (const SkyMapEntry &e : sky_map())
        if (e.lv == lv) return true;
    return false;
}

Bytes sky_convert(const fs::path &ps3, const std::string &lv, const Options &o, const fs::path &water_templates) {
    Plan P = make_plan(ps3, o.res, water_templates);
    {   // skyplan: the level's sky materials re-pointed to their template, a PS3 texture per binding
        const Pak p(ps3);
        std::vector<bg::Material3> m3;
        std::vector<bg::Texture3> t3;
        bg::read_materials(p, m3, t3);
        static const std::regex HT(R"(/[0-9A-F]{16}\.ndb(\.error)?$)");
        for (const SkyMapEntry &e : sky_map()) {
            if (e.lv != lv) continue;
            const bg::Material3 *m = nullptr;
            for (const auto &x : m3) {
                const std::vector<std::string> parts = slash_parts(x.name);
                if (parts.size() < 2) throw Stop("IndexError: list index out of range");
                if (parts[parts.size() - 2] == e.tail) {
                    m = &x;
                    break;
                }
            }
            if (!m) throw Stop("IndexError: no sky material " + e.tail);
            std::vector<std::string> sh;
            for (uint32_t i : m->textures) sh.push_back(std::regex_replace(short_of(t3.at(i).name), HT, ""));
            auto pi = std::find_if(P.mats.begin(), P.mats.end(), [&](const auto &x) { return x.first == m->name; });
            if (pi == P.mats.end()) throw Stop("KeyError: " + m->name);
            PlanMat &pe = pi->second;
            std::pair<std::string, std::string> t = sky_templates().at(e.t);
            {   // the template: a retail sky-clouds.fx material with the PS3 material's features (the same parameter set,
                // PS3-only terms such as g_fError aside) and the same binding slots; the mapped template when it is one
                // of them or when retail has none (e.g. warzone: sky-colombia-night, which has its sun; ldn-streets:
                // sky-grave-01-firstyard, without the cloud-brightness term the PS3 sky lacks)
                const std::vector<SkyTemplate> &R = retail_sky_templates(o.pak_dir);
                std::set<std::string> known, want, slots;
                for (const SkyTemplate &x : R) known.insert(x.params.begin(), x.params.end());
                const auto pp = bg::all_material_params(p);
                if (auto q = pp.find(m->name); q != pp.end())
                    for (const auto &[k, v] : q->second)
                        if (known.count(k)) want.insert(k);
                for (const auto &[b, i] : e.bm)
                    if (size_t(i) < sh.size()) slots.insert(b);
                const SkyTemplate *exact = nullptr, *mapped = nullptr;
                for (const SkyTemplate &x : R) {
                    if (x.params != want || x.binds != slots) continue;
                    if (x.pak == t.first && x.key == t.second) mapped = &x;
                    if (!exact || x.nfeat < exact->nfeat) exact = &x;   // the fewest features: none the PS3 sky shows no sign of
                }
                if (!mapped && exact) t = {exact->pak, exact->key};
                // no such retail sky, and the mapped template has no sun disc although the PS3 sky draws one (Train Wreck,
                // Shambhala, Cave): the retail sky that has everything but the cloud brightness. The PS3 program multiplies
                // the summed cloud colours by that value, so it goes into both colours instead
                static const std::string SUN = "g_fSunIntensity", BRIGHT = "g_fCloudsBrightness";
                const bool sunless = std::any_of(R.begin(), R.end(), [&](const SkyTemplate &x) { return x.pak == t.first && x.key == t.second && !x.params.count(SUN); });
                if (!mapped && !exact && sunless && want.count(SUN) && want.erase(BRIGHT))
                    for (const SkyTemplate &x : R) {
                        if (x.params != want || x.binds != slots) continue;
                        t = {x.pak, x.key};
                        const std::vector<double> *br = bg::param(pe.ps3params, BRIGHT);
                        for (auto &[k, v] : pe.ps3params)
                            if (br && !br->empty() && (k == "g_fCloudColor1" || k == "g_fCloudColor2"))
                                for (double &c : v) c *= br->front();
                        break;
                    }
            }
            pe.key = t.second;
            pe.pak = t.first;
            pe.exact = false;
            pe.has_bindmap = true;
            pe.bindmap.clear();
            for (const auto &[b, i] : e.bm)
                if (size_t(i) < sh.size()) {
                    auto bi = std::find_if(pe.bindmap.begin(), pe.bindmap.end(), [&](const auto &x) { return x.first == b; });
                    if (bi == pe.bindmap.end()) pe.bindmap.push_back({b, sh[size_t(i)]});
                    else bi->second = sh[size_t(i)];
                }
        }
    }
    fs::create_directories(o.plan_dir);
    write_text(o.plan_dir / upath(lv + ".plan.json"), plan_json(P));
    // the ONE shared sky bundle (all templates), plus the level's other materials from their retail paks
    Bundle B = *sky_bundle(o.pak_dir);
    std::vector<std::pair<std::string, std::string>> need;
    std::set<std::string> paks;
    for (const auto &[n, e] : P.mats)
        if (!e.has_bindmap) {
            need.push_back({e.pak, e.key});
            paks.insert(e.pak);
        } else if (std::none_of(B.mats.begin(), B.mats.end(), [&](const auto &x) { return x.first == std::make_pair(e.pak, e.key); })) {
            need.push_back({e.pak, e.key});   // a sky template outside the shared bundle (the exact-feature rule)
            paks.insert(e.pak);
        }
    if (!need.empty()) {
        Bundle X = extract_req(o.pak_dir, need, {}, std::vector<std::string>(paks.begin(), paks.end()));
        if (lv == "sky-drydock") {
            // its exact materials were taken from the release pak itself, so their technique table is that pak's:
            // techs(the sky template donor) + the material pak's own; the EFFECT string indices re-indexed to it
            const std::vector<std::string> D = pak_techs(o.pak_dir / "ldn-atwood-station.pak");
            for (auto &[k, rec] : X.mats) {
                const std::vector<std::string> src = X.techs.at(k.first);
                std::vector<std::string> T = D;
                for (const std::string &s : src)
                    if (std::find(D.begin(), D.end(), s) == D.end()) T.push_back(s);
                std::map<uint32_t, uint32_t> mp;
                for (size_t i = 0; i < src.size(); i++) mp[uint32_t(i)] = uint32_t(std::find(T.begin(), T.end(), src[i]) - T.begin());
                if (rec.fx.empty()) throw Stop("IndexError: no effect closure");
                std::map<uint64_t, std::optional<int64_t>> ptrs;
                for (const auto &pp : rec.fx[0].ptrs) ptrs[pp.pos] = pp.target == 0 ? std::optional<int64_t>(pp.off) : std::nullopt;
                rec.fx[0].data = remap(rec.fx[0].data, ptrs, mp);
                X.techs[k.first] = T;
            }
        }
        for (const auto &[k, v] : X.techs) B.techs[k] = v;
        for (auto &m : X.mats) B.mats.push_back(std::move(m));
        for (auto &t : X.tex) B.tex.push_back(std::move(t));
    }
    Options so = o;
    so.sky = true;
    so.mapbuild = false;
    Bytes data = convert_two_pass(ps3, lv, P, B, so);
    return paramfix(std::move(data), P);
}

}  // namespace u3::stage

namespace u3::stage {

Bytes cubefix_pak(const Bytes &d, const fs::path &ps3) { return cubefix(d, ps3); }

}  // namespace u3::stage
