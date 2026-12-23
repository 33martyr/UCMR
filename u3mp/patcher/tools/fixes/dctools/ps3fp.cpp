// dctools/ps3fp.cpp: see ps3fp.hpp.
#include "ps3fp.hpp"

#include "stageplan.hpp"
#include "texcodec.hpp"
#include "u3fix.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <regex>
#include <set>

#if defined(__clang__)
#pragma clang fp contract(off)   // float results must match numpy's
#endif

namespace u3::fp {
namespace {

const std::map<int, std::string> &ops() {
    static const std::map<int, std::string> m = {
        {0, "NOP"}, {1, "MOV"}, {2, "MUL"}, {3, "ADD"}, {4, "MAD"}, {5, "DP3"}, {6, "DP4"}, {7, "DST"}, {8, "MIN"}, {9, "MAX"},
        {0xA, "SLT"}, {0xB, "SGE"}, {0xC, "SLE"}, {0xD, "SGT"}, {0xE, "SNE"}, {0xF, "SEQ"}, {0x10, "FRC"}, {0x11, "FLR"},
        {0x12, "KIL"}, {0x13, "PK4"}, {0x14, "UP4"}, {0x15, "DDX"}, {0x16, "DDY"}, {0x17, "TEX"}, {0x18, "TXP"}, {0x19, "TXD"},
        {0x1A, "RCP"}, {0x1B, "RSQ"}, {0x1C, "EX2"}, {0x1D, "LG2"}, {0x1E, "LIT"}, {0x1F, "LRP"}, {0x20, "STR"}, {0x21, "SFL"},
        {0x22, "COS"}, {0x23, "SIN"}, {0x24, "PK2"}, {0x25, "UP2"}, {0x26, "POW"}, {0x27, "PKB"}, {0x28, "UPB"}, {0x29, "PK16"},
        {0x2A, "UP16"}, {0x2B, "BEM"}, {0x2C, "PKG"}, {0x2D, "UPG"}, {0x2E, "DP2A"}, {0x2F, "TXL"}, {0x31, "TXB"}, {0x33, "TEXBEM"},
        {0x34, "TXPBEM"}, {0x35, "BEMLUM"}, {0x36, "REFL"}, {0x37, "TIMESWTEX"}, {0x38, "DP2"}, {0x39, "NRM"}, {0x3A, "DIV"},
        {0x3B, "DIVSQ"}, {0x3C, "LIF"}, {0x3D, "FENCT"}, {0x3E, "FENCB"}, {0x40, "BRK"}, {0x41, "CAL"}, {0x42, "IFE"},
        {0x43, "LOOP"}, {0x44, "REP"}, {0x45, "RET"}};
    return m;
}
int nsrc(const std::string &n) {
    static const std::map<std::string, int> m = {
        {"MOV", 1}, {"MUL", 2}, {"ADD", 2}, {"MAD", 3}, {"DP3", 2}, {"DP4", 2}, {"MIN", 2}, {"MAX", 2}, {"SLT", 2}, {"SGE", 2},
        {"SLE", 2}, {"SGT", 2}, {"SNE", 2}, {"SEQ", 2}, {"FRC", 1}, {"FLR", 1}, {"KIL", 0}, {"TEX", 1}, {"TXP", 1}, {"TXL", 1},
        {"TXB", 1}, {"TXD", 3}, {"RCP", 1}, {"RSQ", 1}, {"EX2", 1}, {"LG2", 1}, {"LRP", 3}, {"COS", 1}, {"SIN", 1}, {"POW", 2},
        {"DP2", 2}, {"NRM", 1}, {"DIV", 2}, {"DIVSQ", 2}, {"DDX", 1}, {"DDY", 1}, {"PK2", 1}, {"UP2", 1}, {"PKB", 1}, {"UPB", 1},
        {"PK16", 1}, {"UP16", 1}, {"PK4", 1}, {"UP4", 1}, {"DP2A", 3}, {"REFL", 2}, {"LIT", 1}, {"DST", 2}};
    auto it = m.find(n);
    return it == m.end() ? 3 : it->second;
}
const char *ATTRN[] = {"WPOS", "COL0", "COL1", "FOGC", "TEX0", "TEX1", "TEX2", "TEX3", "TEX4", "TEX5", "TEX6", "TEX7", "TEX8", "TEX9", "SSA", "?15"};

uint32_t sw(uint32_t w) { return ((w & 0xffff) << 16) | (w >> 16); }

std::string pyg(double v) {   // Python '%g' % v
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    char b[64];
    std::snprintf(b, sizeof b, "%g", v);
    return b;
}

}  // namespace

std::vector<std::string> dis(const Bytes &code, size_t maxn) {
    std::vector<std::string> out;
    size_t i = 0;
    auto be = [&](size_t o) {
        if (o + 4 > code.size()) throw Stop("struct.error: program code past the end");
        return uint32_t(code[o]) << 24 | uint32_t(code[o + 1]) << 16 | uint32_t(code[o + 2]) << 8 | code[o + 3];
    };
    while (i + 16 <= code.size() && out.size() < maxn) {
        const uint32_t d = sw(be(i)), s0 = sw(be(i + 4)), s1 = sw(be(i + 8)), s2 = sw(be(i + 12));
        i += 16;
        const int op = int(((d >> 24) & 0x3f) | (((s1 >> 31) & 1) << 6));
        auto oi = ops().find(op);
        const std::string name = oi != ops().end() ? oi->second : u3::fmt("op%x", op);
        const uint32_t srcs[3] = {s0, s1, s2};
        const int n = nsrc(name);
        std::optional<std::array<double, 4>> cst;
        bool anyc = false;
        for (int k = 0; k < std::min(n, 3); k++) anyc = anyc || (srcs[k] & 3) == 2;
        if (anyc) {
            std::array<double, 4> c;
            for (int k = 0; k < 4; k++) {
                const uint32_t w = sw(be(i + 4 * k));
                float f;
                std::memcpy(&f, &w, 4);
                c[k] = double(f);
            }
            cst = c;
            i += 16;
        }
        auto S = [&](uint32_t s, int k) {
            const uint32_t t = s & 3, idx = (s >> 2) & 0x3f, h = (s >> 8) & 1;
            std::string swz;
            for (int j = 0; j < 4; j++) swz += "xyzw"[(s >> (9 + 2 * j)) & 3];
            std::string r;
            if (t == 0) r = (h ? "H" : "R") + std::to_string(idx);
            else if (t == 1) r = std::string("f[") + ATTRN[(d >> 13) & 0xf] + "]";
            else if (t == 2) {
                if (!cst) throw Stop("TypeError: not enough arguments for format string");
                r = "{" + pyg((*cst)[0]) + "," + pyg((*cst)[1]) + "," + pyg((*cst)[2]) + "," + pyg((*cst)[3]) + "}";
            } else
                r = "?";
            if (swz != "xyzw") r += "." + swz;
            const uint32_t ab = k == 0 ? (s >> 29) & 1 : (s >> 18) & 1;
            if (ab) r = "|" + r + "|";
            if ((s >> 17) & 1) r = "-" + r;
            return r;
        };
        std::string mask;
        for (int j = 0; j < 4; j++)
            if ((d >> (9 + j)) & 1) mask += "xyzw"[j];
        std::string dst = std::string((d >> 7) & 1 ? "H" : "R") + std::to_string((d >> 1) & 0x3f) + (mask != "xyzw" ? "." + mask : "");
        if ((d >> 30) & 1) dst = "(nodst)";
        static const std::map<uint32_t, const char *> SC = {{1, "_x2"}, {2, "_x4"}, {3, "_x8"}, {5, "_d2"}, {6, "_d4"}, {7, "_d8"}};
        auto sci = SC.find((s1 >> 28) & 7);
        const std::string sc = sci == SC.end() ? "" : sci->second, sat = ((d >> 31) & 1) ? "_SAT" : "";
        std::vector<std::string> args;
        for (int k = 0; k < n; k++) {
            if (k > 2) throw Stop("IndexError: list index out of range");
            args.push_back(S(srcs[k], k));
        }
        if (name == "TEX" || name == "TXP" || name == "TXL" || name == "TXB" || name == "TXD") args.push_back("tex" + std::to_string((d >> 17) & 0xf));
        std::string joined;
        for (size_t k = 0; k < args.size(); k++) joined += (k ? ", " : "") + args[k];
        out.push_back(name + sc + sat + " " + dst + ", " + joined + ((d & 1) ? "  (end)" : ""));
        if (d & 1) break;
    }
    return out;
}

namespace {

struct Op {
    bool ok = false;
    std::string op, d;
    std::vector<std::string> a;
    std::string l;
};

std::vector<std::string> split_str(const std::string &s, const std::string &sep) {
    std::vector<std::string> v;
    size_t a = 0;
    while (true) {
        const size_t k = s.find(sep, a);
        if (k == std::string::npos) {
            v.push_back(s.substr(a));
            return v;
        }
        v.push_back(s.substr(a, k - a));
        a = k + sep.size();
    }
}
std::string replace_all(std::string s, const std::string &a, const std::string &b) {
    for (size_t k = 0; (k = s.find(a, k)) != std::string::npos; k += b.size()) s.replace(k, a.size(), b);
    return s;
}
std::string lstrip(const std::string &s, const char *cs) {
    size_t a = 0;
    while (a < s.size() && std::strchr(cs, s[a])) a++;
    return s.substr(a);
}
std::string rstrip(const std::string &s, const char *cs) {
    size_t e = s.size();
    while (e > 0 && std::strchr(cs, s[e - 1])) e--;
    return s.substr(0, e);
}
std::string strip_ws(const std::string &s) {
    size_t a = 0, e = s.size();
    while (a < e && py_space((unsigned char)s[a])) a++;
    while (e > a && py_space((unsigned char)s[e - 1])) e--;
    return s.substr(a, e - a);
}
bool starts(const std::string &s, const std::string &p) { return s.compare(0, p.size(), p) == 0; }
bool ends(const std::string &s, const std::string &p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }
bool in_HR(const std::string &x) {   // x[:1] in 'HR' (an empty string is in every string)
    return x.empty() || x[0] == 'H' || x[0] == 'R';
}
std::string dot1(const std::string &s) {   // s.split('.')[1]
    const auto v = split_str(s, ".");
    if (v.size() < 2) throw Stop("IndexError: list index out of range");
    return v[1];
}
bool isdigits(const std::string &s) {
    if (s.empty()) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}
int xyzw(char c) {
    const char *p = std::strchr("xyzw", c);
    if (!c || !p) throw Stop("ValueError: substring not found");
    return int(p - "xyzw");
}

Op parse_op(const std::string &l) {   // re.match(r'(\w+) (\S+?),? (.*)$', l)
    static const std::regex R(R"(^(\w+) (\S+?),? (.*)$)");
    std::smatch m;
    Op o;
    o.l = l;
    if (!std::regex_search(l, m, R)) return o;
    o.ok = true;
    o.op = m[1].str();
    o.d = rstrip(m[2].str(), ",");
    for (const std::string &x : split_str(replace_all(m[3].str(), "  (end)", ""), ", ")) o.a.push_back(strip_ws(x));
    return o;
}
std::string base(const std::string &x) { return rstrip(split_str(lstrip(x, "-|"), ".")[0], "|"); }
std::optional<double> kval(const std::string &x) {
    static const std::regex KF(R"(^\{([^}]*)\}\.(\w+)$)");
    std::smatch m;
    const std::string y = lstrip(x, "-");
    if (!std::regex_search(y, m, KF)) return std::nullopt;
    std::vector<double> v;
    for (const std::string &t : split_str(m[1].str(), ",")) {
        const std::string s = strip_ws(t);
        char *e = nullptr;
        const double f = std::strtod(s.c_str(), &e);
        if (s.empty() || *e) throw Stop("ValueError: could not convert string to float");
        v.push_back(f);
    }
    const int k = xyzw(m[2].str()[0]);
    if (size_t(k) >= v.size()) throw Stop("IndexError: list index out of range");
    return v[size_t(k)] * (starts(x, "-") ? -1 : 1);
}
std::string comp(const std::string &x, const std::string &c) {
    const std::string x2 = rstrip(lstrip(x, "-|"), "|");
    if (x2.find('.') == std::string::npos) return c;
    const std::string s = dot1(x2);
    if (s.size() == 1) return s;
    const size_t k = size_t(xyzw(c.empty() ? '\0' : c[0]));
    if (c.size() != 1) throw Stop("ValueError: substring not found");
    if (s.empty()) throw Stop("IndexError: string index out of range");
    return std::string(1, s.size() > k ? s[k] : s.back());
}
std::string scal(const std::string &x0) {
    const std::string x = rstrip(lstrip(x0, "-|"), "|");
    if (x.find('.') == std::string::npos) return "x";
    const std::string s = dot1(x);
    if (s.empty()) throw Stop("IndexError: string index out of range");
    return s.substr(0, 1);
}
std::optional<int> tex_unit(const std::string &l) {   // re.search(r'tex(\d+)$', l)
    size_t e = l.size();
    while (e > 0 && l[e - 1] >= '0' && l[e - 1] <= '9') e--;
    if (e == l.size() || e < 3 || l.compare(e - 3, 3, "tex") != 0) return std::nullopt;
    return std::stoi(l.substr(e));
}

// the last write of reg.c before `before`; -1 when an aliasing R/H write intervenes
std::optional<int> writer(const std::vector<Op> &P, const std::string &reg, const std::string &c, int before) {
    for (int j = before - 1; j >= 0; j--) {
        const Op &o = P[size_t(j)];
        if (o.d.empty()) continue;
        const std::string b = base(o.d), m = o.d.find('.') != std::string::npos ? dot1(o.d) : "xyzw";
        if (o.op == "MOV" && o.a.size() == 1 && o.a[0] == b) continue;   // NV40 no-op self-move barrier (e.g. MOV R1.w, R1)
        if (b == reg && m.find(c) != std::string::npos) return j;
        if (b.substr(0, 1) == "R" && reg.substr(0, 1) == "H" && isdigits(b.substr(1)) && isdigits(reg.substr(1)) &&
            std::stoll(reg.substr(1)) / 2 == std::stoll(b.substr(1))) {
            const long long k = std::stoll(reg.substr(1));
            const std::vector<std::pair<std::string, std::string>> hit =
                k % 2 == 0 ? std::vector<std::pair<std::string, std::string>>{{"x", "xy"}, {"y", "zw"}} : std::vector<std::pair<std::string, std::string>>{{"z", "xy"}, {"w", "zw"}};
            for (const auto &[rc, hc] : hit)
                if (m.find(rc) != std::string::npos && hc.find(c) != std::string::npos) return -1;
        }
        if (b.substr(0, 1) == "H" && reg.substr(0, 1) == "R" && isdigits(b.substr(1)) && isdigits(reg.substr(1)) &&
            std::stoll(b.substr(1)) / 2 == std::stoll(reg.substr(1))) {
            const long long k = std::stoll(b.substr(1));
            static const std::map<std::string, std::string> HC = {{"x", "xy"}, {"y", "zw"}, {"z", "xy"}, {"w", "zw"}};
            auto hi = HC.find(c);
            if (hi == HC.end()) throw Stop("KeyError: " + c);
            bool any = false;
            for (char z : hi->second) any = any || m.find(z) != std::string::npos;
            if ((k % 2 == 0) == (c == "x" || c == "y" || c == "xy" || c.empty()) && any) return -1;
        }
    }
    return std::nullopt;
}

struct Chain {
    int unit;
    std::string chan, pol;
    double s;
};

std::optional<Chain> chain(const std::vector<std::string> &L) {
    std::vector<Op> P;
    for (const std::string &l : L) P.push_back(parse_op(l));
    static const std::regex VT(R"(^-?f\[TEX\d\])");
    int i = -1;
    std::string hr0;
    for (size_t k = 0; k < P.size(); k++) {
        const Op &o = P[k];
        if (o.op == "ADD_SAT" && !o.d.empty() && o.d.find('.') != std::string::npos && dot1(o.d).size() == 1) {
            int nvt = 0, nhr = 0;
            std::string h;
            for (const std::string &x : o.a) {
                if (std::regex_search(x, VT)) nvt++;
                if (in_HR(lstrip(x, "-|"))) {
                    if (!nhr) h = x;
                    nhr++;
                }
            }
            if (nvt == 1 && nhr == 1) {
                i = int(k);
                hr0 = h;
                break;
            }
        }
    }
    if (i < 0) return std::nullopt;
    const std::string dm = dot1(P[size_t(i)].d), x = hr0;
    if (starts(x, "-")) return std::nullopt;
    auto j = writer(P, base(x), comp(x, dm), i);
    if (!j || *j < 0) return std::nullopt;
    const Op &o2 = P[size_t(*j)];
    const std::string dm2 = dot1(o2.d);
    auto at = [](const std::vector<std::string> &a, size_t k) -> const std::string & {
        if (k >= a.size()) throw Stop("IndexError: list index out of range");
        return a[k];
    };
    auto two_s = [&](const std::string &reg, const std::string &c, int before) -> std::optional<double> {
        auto jd = writer(P, reg, c, before);
        if (!jd || *jd < 0) return std::nullopt;
        const Op &o3 = P[size_t(*jd)];
        if (o3.op == "MAD" && kval(at(o3.a, 1)) == 2.0 && std::fabs(kval(at(o3.a, 2)).value_or(0) - 0.01) < 1e-4) {
            auto js = writer(P, base(at(o3.a, 0)), comp(at(o3.a, 0), dot1(o3.d)), *jd);
            if (js && *js >= 0 && P[size_t(*js)].op == "MOV") return kval(at(P[size_t(*js)].a, 0));
        }
        return std::nullopt;
    };
    std::string num;
    std::optional<double> s;
    bool inv_mad;
    if (o2.op == "DIV") {
        num = at(o2.a, 0);
        const std::string den = at(o2.a, 1);
        s = two_s(base(den), scal(den), *j);
        inv_mad = false;
    } else if (o2.op == "MAD" && starts(at(o2.a, 0), "-") && at(o2.a, 1) == at(o2.a, 2) && in_HR(at(o2.a, 1))) {
        num = at(o2.a, 0).substr(1);
        auto jr = writer(P, base(at(o2.a, 1)), comp(at(o2.a, 1), dm2), *j);
        if (jr && *jr >= 0 && P[size_t(*jr)].op == "RCP") {
            const std::string xx = at(P[size_t(*jr)].a, 0);
            s = two_s(base(xx), scal(xx), *jr);
        }
        inv_mad = true;
    } else
        return std::nullopt;
    if (!s) return std::nullopt;
    std::string pol = inv_mad ? "inv" : "straight";
    if (starts(num, "-")) return std::nullopt;
    std::string c = comp(num, dm2);
    auto jn = writer(P, base(num), c, *j);
    if (!jn || *jn < 0) return std::nullopt;
    const Op *o4 = &P[size_t(*jn)];
    if (o4->op == "ADD" && starts(at(o4->a, 0), "-") && kval(at(o4->a, 1)) == 1.0) {
        pol = inv_mad ? "straight" : "inv";
        const std::string inner = at(o4->a, 0);
        c = comp(inner, c);
        jn = writer(P, base(inner), c, *jn);
        if (!jn || *jn < 0) return std::nullopt;
        o4 = &P[size_t(*jn)];
    }
    const auto u = tex_unit(o4->l);
    if (!(o4->op == "TEX" && u)) return std::nullopt;
    if (*u >= 12) return std::nullopt;
    return Chain{*u, c, pol, *s};
}

bool vc_only(const std::vector<std::string> &L) {
    static const std::regex VC(R"(^-f\[TEX\d\])");
    for (const std::string &l : L) {
        const Op o = parse_op(l);
        if (o.op == "ADD_SAT" && o.a.size() == 2 && std::regex_search(o.a[0], VC) && kval(o.a[1]) == 1.0) return true;
    }
    return false;
}

using Refs = std::vector<Ps3Programs::Ref_>;

// Sampler unit 0 belongs to the blend-factor source. Usually that is a blend map of its own, the last reference. When the
// factor is a channel of a colour layer's texture, unit 0 also samples that layer's colour. The PS3 layer blend is
// 'ADD d.xyz, c1, -c2' then 'MAD x.xyz, f, d, c2' (factor 1 = layer 1, as retail binds it): when unit 0's colour is the
// c1 term, unit 0 is layer 1, the first reference (Gompa's Garuda statue: blend from the statue texture, moss on layer 2)
bool unit0_layer1(const std::vector<std::string> &L) {
    std::vector<Op> P;
    for (const std::string &l : L) P.push_back(parse_op(l));
    auto tex_of = [&](const std::string &x, int before) -> std::optional<int> {
        const auto j = writer(P, base(x), "x", before);
        if (!j || *j < 0) return std::nullopt;
        const Op &o = P[size_t(*j)];
        if (!starts(o.op, "TEX") || o.d.find('.') == std::string::npos || dot1(o.d) != "xyz") return std::nullopt;
        return tex_unit(o.l);
    };
    for (size_t k = 0; k < P.size(); k++) {
        const Op &o = P[k];
        if (o.op != "ADD" || !ends(o.d, ".xyz") || o.a.size() != 2 || starts(o.a[0], "-") || !starts(o.a[1], "-")) continue;
        const std::string c2 = o.a[1].substr(1);
        const auto a = tex_of(o.a[0], int(k)), b = tex_of(c2, int(k));
        if (!a || !b || *a != 0 || *b == 0) continue;
        for (size_t m = k + 1; m < P.size(); m++)
            if (P[m].op == "MAD" && P[m].a.size() == 3 && base(P[m].a[1]) == base(o.d) && base(P[m].a[2]) == base(c2)) return true;
    }
    return false;
}

std::optional<std::map<int, size_t>> unit_map(const Refs &nref, const std::vector<std::string> &L) {
    std::set<int> used;
    for (const std::string &l : L)
        if (auto u = tex_unit(l)) used.insert(*u);
    std::vector<int> U;
    for (int x : used)
        if (x < 12) U.push_back(x);
    std::vector<size_t> idx;
    for (size_t k = 0; k < nref.size() && idx.size() < 3; k++)
        if (nref[k].shrt == "missingtexture") idx.push_back(k);
    if (idx.size() < 3 || idx[1] != idx[0] + 1 || idx[2] != idx[0] + 2) return std::nullopt;
    if (idx[0] > 1) return std::nullopt;
    std::vector<size_t> S;
    for (size_t k = idx[2] + 1; k < nref.size(); k++) S.push_back(k);
    for (size_t k = 0; k < idx[0]; k++) S.push_back(k);
    if (S.size() != U.size()) return std::nullopt;
    std::vector<int> order;
    const bool first0 = unit0_layer1(L);
    if (first0) order.push_back(0);
    for (int x : U)
        if (x) order.push_back(x);
    if (!first0 && std::find(U.begin(), U.end(), 0) != U.end()) order.push_back(0);
    std::map<int, size_t> um;
    for (size_t k = 0; k < order.size(); k++) um.emplace(order[k], S[k]);
    static const std::regex T(R"(^TEX\w* \w+\.(\w+),.*tex(\d+)$)"), COL("color|detail|reflection|env");
    for (const std::string &l : L) {
        std::smatch m;
        if (std::regex_search(l, m, T) && std::stoi(m[2].str()) < 12 && m[1].str() == "xyz") {
            auto ui = um.find(std::stoi(m[2].str()));
            if (ui == um.end()) throw Stop("KeyError: sampler unit");
            if (!std::regex_search(nref[ui->second].shrt, COL)) return std::nullopt;
        }
    }
    return um;
}

std::string second_last(const std::string &full) {   // full.split('/')[-2] if '/' in full else full
    if (full.find('/') == std::string::npos) return full;
    const auto v = split_str(full, "/");
    return v[v.size() - 2];
}

// the program text of a pass node; throws when something on the way is missing
std::optional<std::vector<std::string>> node_program(const Pak &p, const Ref &node, const ORef &sr) {
    const uint32_t pid = bg::be16(p, p.pbase(node.first) + node.second);
    const Ref s = bg::need(sr);
    const ORef t = bg::res(p, s.first, s.second + 0x10ull * pid + 12);
    if (!t) return std::nullopt;
    const uint64_t B = p.pbase(t->first) + t->second;
    const uint32_t size = be32(p.d, B), off = be32(p.d, B + 16);
    for (int k = 2; k < 8; k++) be32(p.d, B + 4ull * k);
    const uint64_t a = std::min<uint64_t>(B + off, p.d.size()), e = std::min<uint64_t>(B + off + size, p.d.size());
    return dis(Bytes(p.d.begin() + std::ptrdiff_t(a), p.d.begin() + std::ptrdiff_t(std::max(a, e))));
}

// the texture references of a pass node, in its order
Refs node_textures(const Pak &p, const Ref &node, const ORef &th, const std::vector<bg::Texture3> &texs) {
    const ORef tl = bg::res(p, node.first, node.second + 0x18);
    Refs nref;
    for (uint64_t y = 0; y < 0x200; y += 0x10) {
        const ORef r = tl ? bg::res(p, tl->first, tl->second + y) : std::nullopt;
        const Ref t = bg::need(th);
        if (!(r && r->first == t.first && t.second <= r->second && r->second < t.second + 4ull * texs.size())) break;
        const std::string full = texs[(r->second - t.second) / 4].name;
        Ps3Programs::Ref_ e;
        const uint64_t a = p.pbase(tl->first) + tl->second + y + 4;
        for (int k = 0; k < 3; k++) e.fl[k] = be32(p.d, a + 4 * k);
        e.shrt = second_last(full);
        e.full = full;
        nref.push_back(e);
    }
    return nref;
}

// U3: the hardware sampler units of a pass node -> the index into its node_textures
std::map<int, size_t> node_units(const Pak &p, const Ref &node, size_t textures) {
    std::map<int, size_t> um;
    const uint64_t nb = p.pbase(node.first) + node.second;
    const uint32_t cnt = nb + 12 <= p.d.size() ? bg::be16(p, nb + 10) : 0;
    const ORef pt = bg::res(p, node.first, node.second + 0x14);
    const uint64_t tb = pt ? p.pbase(pt->first) + pt->second : 0;
    for (uint32_t k = 0; pt && k < cnt && tb + 0x10ull * k + 16 <= p.d.size(); k++) {
        const uint32_t w0 = be32(p.d, tb + 0x10ull * k);
        const uint32_t w1 = be32(p.d, tb + 0x10ull * k + 4);
        const uint32_t w3 = be32(p.d, tb + 0x10ull * k + 12);
        if ((w1 & 0xffffu) == 0x0202u && w3 < textures) um[int(w0 >> 16)] = size_t(w3);
    }
    return um;
}

// the program text of a material's first pass node; throws when something on the way is missing
std::optional<std::pair<std::vector<std::string>, Ref>> program(const Pak &p, const Ref &m, const ORef &sr) {
    // ps3params._walk: the first node of the technique passes (count at +0xc on U3)
    const ORef pl = bg::res(p, m.first, m.second + 0x10);
    const uint32_t c = g_u2 ? 8u : p.pu32(m.first, m.second + 0xc);
    const uint32_t npass = c > 0 && c <= 32 ? std::min<uint32_t>(c, 8u) : 8u;
    std::optional<Ref> node;
    if (pl)
        for (uint32_t k = 0; k < npass && !node; k++) {
            const ORef ps = bg::res(p, pl->first, pl->second + 4 * k);
            if (!ps) continue;
            if (p.pu32(ps->first, ps->second) != 0) continue;
            if (const ORef nd = bg::res(p, ps->first, ps->second + 0x10)) node = *nd;
        }
    if (!node) return std::nullopt;
    auto lines = node_program(p, *node, sr);
    if (!lines) return std::nullopt;
    return std::make_pair(std::move(*lines), *node);
}

void build_table(Ps3Programs &P) {
    P.table.emplace();
    P.units.emplace();
    const Pak &p = P.p;
    const auto mts = p.items_of("MATERIAL_TABLE_1");
    if (mts.empty()) return;
    const uint32_t pg = mts[0].page;
    const uint64_t b = mts[0].data_off();
    const uint32_t nmat = p.pu32(pg, b + 0xc);
    const ORef ma = bg::res(p, pg, b + 0x20), sr = bg::res(p, pg, b + 0x1c), th = bg::res(p, pg, b + 0x18);
    std::vector<bg::Material3> mats;
    std::vector<bg::Texture3> texs;
    bg::read_materials(p, mats, texs);
    for (uint32_t i = 0; i < nmat; i++) {
        const Ref m = bg::need(p, bg::need(ma).first, bg::need(ma).second + 4 * i);
        const Ref nmr = bg::need(p, m.first, m.second);
        const std::string nm = p.pstr(nmr.first, nmr.second);
        if (P.table->count(nm)) continue;
        try {
            auto pr = program(p, m, sr);
            if (!pr) continue;
            const Ref node = pr->second;
            const Refs nref = node_textures(p, node, th, texs);
            (*P.table)[nm] = {pr->first, nref};
            if (!g_u2)
                if (auto um = node_units(p, node, nref.size()); !um.empty()) (*P.units)[nm] = std::move(um);
        } catch (const std::exception &) {
        }
    }
}

double lin2srgb(double u);
double srgb2lin(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }

// numpy's pairwise summation of float64 (8 accumulators per block of <= 128, halves above)
double pairwise(const double *a, size_t n) {
    if (n < 8) {
        double r = 0.;
        for (size_t i = 0; i < n; i++) r += a[i];
        return r;
    }
    if (n <= 128) {
        double r[8];
        for (int k = 0; k < 8; k++) r[k] = a[k];
        size_t i;
        for (i = 8; i < n - (n % 8); i += 8)
            for (int k = 0; k < 8; k++) r[k] += a[i + size_t(k)];
        double res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; i++) res += a[i];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwise(a, n2) + pairwise(a + n2, n - n2);
}

// (h, w) uint8 -> BC1 blocks (linear order), 4-colour mode, the value in G at 6 bits (R / B at 5)
Bytes bc1_grey(const std::vector<uint8_t> &img, uint32_t w, uint32_t h) {
    const uint32_t ph = (h + 3) / 4 * 4, pw = (w + 3) / 4 * 4;
    Bytes out;
    for (uint32_t by = 0; by < ph / 4; by++)
        for (uint32_t bx = 0; bx < pw / 4; bx++) {
            int bl[16];
            for (int i = 0; i < 16; i++) {
                const uint32_t x = std::min(bx * 4 + uint32_t(i & 3), w - 1), y = std::min(by * 4 + uint32_t(i >> 2), h - 1);   // edge padding
                bl[i] = img[size_t(y) * w + x];
            }
            int hi = bl[0], lo = bl[0];
            for (int v : bl) {
                hi = std::max(hi, v);
                lo = std::min(lo, v);
            }
            const int g0 = (hi * 63 + 127) / 255, g1 = (lo * 63 + 127) / 255, r0 = (hi * 31 + 127) / 255, r1 = (lo * 31 + 127) / 255;
            const int c0 = (r0 << 11) | (g0 << 5) | r0;
            int c1 = (r1 << 11) | (g1 << 5) | r1;
            const bool flat = g0 == g1;
            if (flat) c1 = c0;
            const int e0 = (g0 << 2) | (g0 >> 4), e1 = (g1 << 2) | (g1 >> 4);
            const int pal[4] = {e0, e1, (2 * e0 + e1) / 3, (e0 + 2 * e1) / 3};
            uint32_t bits = 0;
            for (int i = 0; i < 16; i++) {
                int best = 0;
                for (int j = 1; j < 4; j++)
                    if (std::abs(bl[i] - pal[j]) < std::abs(bl[i] - pal[best])) best = j;
                if (!flat) bits |= uint32_t(best) << (2 * i);
            }
            out.push_back(uint8_t(c0));
            out.push_back(uint8_t(c0 >> 8));
            out.push_back(uint8_t(c1));
            out.push_back(uint8_t(c1 >> 8));
            for (int k = 0; k < 4; k++) out.push_back(uint8_t(bits >> (8 * k)));
        }
    return out;
}

}  // namespace

std::optional<std::string> material_polarity(Ps3Programs &P, const std::string &name) {
    if (!P.polarity) {
        P.polarity.emplace();
        const Pak &p = P.p;
        const auto mts = p.items_of("MATERIAL_TABLE_1");
        if (!mts.empty()) {
            const uint32_t pg = mts[0].page;
            const uint64_t b = mts[0].data_off();
            const uint32_t nmat = p.pu32(pg, b + 0xc);
            const ORef ma = bg::res(p, pg, b + 0x20), sr = bg::res(p, pg, b + 0x1c);
            for (uint32_t i = 0; i < nmat; i++) {
                const Ref m = bg::need(p, bg::need(ma).first, bg::need(ma).second + 4 * i);
                const Ref nmr = bg::need(p, m.first, m.second);
                const std::string nm = p.pstr(nmr.first, nmr.second);
                try {
                    auto pr = program(p, m, sr);
                    if (!pr) continue;
                    // 'inv' = the program computes (1 - map) * K: MAD x, -t.y, K, K with t a texture read into .y
                    std::set<std::string> tex;
                    std::string pol = "non";
                    for (const std::string &l : pr->first) {
                        const Op o = parse_op(l);
                        if (!o.ok) continue;
                        if (starts(o.op, "TEX") && !o.d.empty() && ends(o.d, ".y")) tex.insert(base(o.d));
                        if (starts(o.op, "MAD") && o.a.size() >= 3 && starts(o.a[0], "-") && o.a[1] == o.a[2] && tex.count(base(o.a[0])) &&
                            o.a[0].find('.') != std::string::npos && starts(dot1(lstrip(o.a[0], "-")), "y")) {
                            pol = "inv";
                            break;
                        }
                    }
                    (*P.polarity)[nm] = pol;
                } catch (const std::exception &) {
                }
            }
        }
    }
    auto it = P.polarity->find(name);
    return it == P.polarity->end() ? std::nullopt : std::optional<std::string>(it->second);
}

std::optional<BlendSource> blend_source(Ps3Programs &P, const std::string &name) {
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return std::nullopt;
    const auto &[L, nref] = e->second;
    const auto ch = chain(L);
    if (!ch) {
        std::set<int> texu;
        for (const std::string &l : L)
            if (auto u = tex_unit(l); u && *u < 12) texu.insert(*u);
        if (vc_only(L) && texu.size() >= 2) {
            BlendSource b;
            b.vc_only = true;
            return b;
        }
        return std::nullopt;
    }
    const auto um = unit_map(nref, L);
    std::optional<size_t> ri;
    if (um && um->count(ch->unit)) ri = um->at(ch->unit);
    else if (!g_u2 && P.units) {
        if (const auto ui = P.units->find(name); ui != P.units->end())
            if (const auto uj = ui->second.find(ch->unit); uj != ui->second.end() && uj->second < nref.size()) ri = uj->second;
    }
    if (!ri) return std::nullopt;
    const auto &r = nref[*ri];
    BlendSource b;
    b.full = r.full;
    b.chan = ch->chan;
    b.pol = ch->pol;
    b.gamma = ((r.fl[2] >> 20) >> xyzw(ch->chan.empty() ? '\0' : ch->chan[0])) & 1;
    if (ch->chan.size() != 1) throw Stop("ValueError: substring not found");
    return b;
}

std::optional<BlendTerm> blend_term(Ps3Programs &P, const std::string &name) {
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return std::nullopt;
    const auto ch = chain(e->second.first);
    if (!ch) return std::nullopt;
    return BlendTerm{ch->s, ch->pol == "inv"};
}

std::optional<std::tuple<Bytes, uint32_t, uint32_t, uint32_t>> derive_texels(const Pak &p, const PakTexture &t, const std::string &chan, bool gamma, bool invert) {
    const auto f = tc::ps3_format(t);
    if (!f) throw Stop("TypeError: cannot unpack non-iterable NoneType object");
    if (!f->compressed) return std::nullopt;
    const uint32_t w = t.width, h = t.height;
    Bytes raw = p.vram_bytes(t.vramOffset, t.vramSize);
    raw.resize(std::min<size_t>(raw.size(), tc::ps3_linear_size(w, h, 1, f->bpb)));
    tc::Img img = tc::decode(raw, w, h, f->kind);
    const uint32_t rm = t.gcmRemapCtl & 0xffff;
    if (rm != 0xaae4)
        for (size_t i = 0; i < size_t(w) * h; i++) {
            uint8_t *px = &img.px[i * 4];
            const uint8_t argb[4] = {px[3], px[0], px[1], px[2]};
            tc::sky::gcm_remap(argb, rm, px);
        }
    return derive_texels(img, chan, gamma, invert);
}

std::optional<std::tuple<Bytes, uint32_t, uint32_t, uint32_t>> derive_texels(const tc::Img &img, const std::string &chan, bool gamma, bool invert, const tc::Img *times) {
    if (img.px.empty()) return std::nullopt;
    const uint32_t w = img.w, h = img.h;
    const int ci = xyzw(chan.empty() ? '\0' : chan[0]);
    std::vector<double> lv(size_t(w) * h);
    for (size_t i = 0; i < lv.size(); i++) {
        double v = double(img.px[i * 4 + size_t(ci)]) / 255.0;
        if (gamma) v = srgb2lin(v);
        if (invert) v = 1.0 - v;
        if (times) v = lin2srgb(srgb2lin(v) * times->px[(i / w * times->h / h * times->w + i % w * times->w / w) * 4 + 2] / 255.0);
        lv[i] = v;
    }
    Bytes all;
    uint32_t lw = w, lh = h, n = 0;
    while (true) {
        std::vector<uint8_t> q(lv.size());
        for (size_t i = 0; i < lv.size(); i++) q[i] = uint8_t(std::min(std::max(std::nearbyint(lv[i] * 255), 0.0), 255.0));
        const Bytes b = bc1_grey(q, lw, lh);
        all.insert(all.end(), b.begin(), b.end());
        n++;
        if (lh == 1 && lw == 1) break;
        uint32_t nw = lw, nh = lh;
        std::vector<double> d;
        if (lh > 1 && lw > 1) {
            if (lw % 2 || lh % 2) throw Stop("ValueError: operands could not be broadcast together");
            nw = lw / 2;
            nh = lh / 2;
            d.resize(size_t(nw) * nh);
            for (uint32_t y = 0; y < nh; y++)
                for (uint32_t x = 0; x < nw; x++) {
                    auto at = [&](uint32_t xx, uint32_t yy) { return lv[size_t(yy) * lw + xx]; };
                    d[size_t(y) * nw + x] = (((at(2 * x, 2 * y) + at(2 * x, 2 * y + 1)) + at(2 * x + 1, 2 * y)) + at(2 * x + 1, 2 * y + 1)) / 4;
                }
        } else if (lh > 1) {
            if (lh % 2) throw Stop("ValueError: operands could not be broadcast together");
            nh = lh / 2;
            d.resize(size_t(nw) * nh);
            for (uint32_t y = 0; y < nh; y++)
                for (uint32_t x = 0; x < nw; x++) d[size_t(y) * nw + x] = (lv[size_t(2 * y) * lw + x] + lv[size_t(2 * y + 1) * lw + x]) / 2;
        } else {
            if (lw % 2) throw Stop("ValueError: operands could not be broadcast together");
            nw = lw / 2;
            d.resize(size_t(nw) * nh);
            for (uint32_t y = 0; y < nh; y++)
                for (uint32_t x = 0; x < nw; x++) d[size_t(y) * nw + x] = (lv[size_t(y) * lw + 2 * x] + lv[size_t(y) * lw + 2 * x + 1]) / 2;
        }
        lv.swap(d);
        lw = nw;
        lh = nh;
    }
    return std::make_tuple(tc::ps3_to_ps4_texels(all, w, h, n, 8), w, h, n);
}

std::optional<double> mask_scale(Ps3Programs &P, const std::string &name) {
    if (auto it = P.mask.find(name); it != P.mask.end()) return it->second;
    std::optional<double> out;
    try {
        const Pak &p = P.p;
        std::vector<bg::Material3> mm;
        std::vector<bg::Texture3> texs;
        bg::read_materials(p, mm, texs);
        const bg::Material3 *m = nullptr;
        for (const auto &x : mm)
            if (x.name == name) { m = &x; break; }
        std::vector<const bg::Texture3 *> specs;
        static const std::regex SPEC("-spec");
        if (m)
            for (uint32_t i : m->textures) {
                std::string low = texs.at(i).name;
                for (char &c : low) c = char(std::tolower((unsigned char)c));
                if (std::regex_search(low, SPEC)) specs.push_back(&texs.at(i));
            }
        if (!specs.empty()) {
            const std::string full = specs[0]->name, shrt = second_last(full);
            std::string chan = "rgb";
            bool gam = false;
            if (!P.table) build_table(P);
            if (auto e = P.table->find(name); e != P.table->end()) {
                const auto &[L, nref] = e->second;
                const auto um = unit_map(nref, L);
                std::vector<size_t> ri;
                for (size_t k = 0; k < nref.size(); k++)
                    if (nref[k].shrt == shrt) ri.push_back(k);
                if (!g_u2 && spec_not_specular(P, name)) {
                    P.mask[name] = std::nullopt;
                    return std::nullopt;
                }
                if (um && !um->empty() && !ri.empty()) {
                    std::optional<int> u;
                    for (const auto &[k, v] : *um)
                        if (v == ri[0]) u = k;   // {v: k}: the last unit of a reference wins
                    static const std::regex T(R"(^TEX\w* (\w+)\.(\w+),.*tex(\d+)$)");
                    std::vector<std::string> ch;
                    for (const std::string &l : L) {
                        std::smatch mt;
                        if (std::regex_search(l, mt, T) && u && std::stoi(mt[3].str()) == *u) ch.push_back(mt[2].str());
                    }
                    if (!ch.empty() && ch[0].size() == 1) {
                        chan = ch[0];
                        gam = ((nref[ri[0]].fl[2] >> 20) >> xyzw(chan[0])) & 1;
                    }
                }
            }
            const PakTexture *t = nullptr;
            const std::vector<PakTexture> ts = p.textures();
            for (const PakTexture &x : ts)
                if (x.path.find("/" + shrt + "/") != std::string::npos) { t = &x; break; }
            if (t) {
                const auto f = tc::ps3_format(*t);
                if (!f) throw Stop("TypeError: cannot unpack non-iterable NoneType object");
                if (f->compressed) {
                    const uint32_t w = t->width, h = t->height;
                    Bytes raw = p.vram_bytes(t->vramOffset, t->vramSize);
                    raw.resize(std::min<size_t>(raw.size(), tc::ps3_linear_size(w, h, 1, f->bpb)));
                    const tc::Img img = tc::decode(raw, w, h, f->kind);
                    std::vector<double> v(size_t(w) * h);
                    for (size_t i = 0; i < v.size(); i++) {
                        const uint8_t *px = &img.px[i * 4];
                        double x = chan != "rgb" ? double(px[xyzw(chan[0])]) : ((double(px[0]) + double(px[1])) + double(px[2])) / 3.0;
                        x = x / 255.0;
                        v[i] = gam ? srgb2lin(x) : x;
                    }
                    out = v.empty() ? std::nan("") : pairwise(v.data(), v.size()) / double(v.size());
                }
            }
        }
    } catch (const std::exception &) {
        out.reset();
    }
    P.mask[name] = out;
    return out;
}

// the number of texture reads of the material's main-pass program with the second UV set (f[TEX0].zw): an overlay layer
// on UV set 2 reads two (its colour and its mask); a blended window reading only a crack mask there reads one
int uv_set2_reads(Ps3Programs &P, const std::string &name) {
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return 0;
    int n = 0;
    for (const std::string &l : e->second.first)
        n += int(l.compare(0, 3, "TEX") == 0 && l.find("f[TEX0].zw") != std::string::npos);
    return n;
}

}  // namespace u3::fp

namespace u3::fp {

// the texture coordinates the main-pass program samples each texture with: full texture name -> {"TEX0.xy", "TEX0.zw",
// "TEX6.xy", ... or "reg" for a coordinate computed in the program}. The sampler units are matched to the references as
// unit_map does (the references after the three lighting buffers take the used units below 12, unit 0 last)
std::map<std::string, std::set<std::string>> texture_coords(Ps3Programs &P, const std::string &name) {
    std::map<std::string, std::set<std::string>> out;
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return out;
    const Refs &nref = e->second.second;
    const std::vector<std::string> &L = e->second.first;
    std::set<int> used;
    for (const std::string &l : L)
        if (l.compare(0, 3, "TEX") == 0)
            if (auto u = tex_unit(l); u && *u < 12) used.insert(*u);
    std::vector<size_t> idx;
    for (size_t k = 0; k < nref.size() && idx.size() < 3; k++)
        if (nref[k].shrt == "missingtexture") idx.push_back(k);
    if (idx.size() < 3 || idx[1] != idx[0] + 1 || idx[2] != idx[0] + 2 || idx[0] > 1) return out;
    std::vector<size_t> S;
    for (size_t k = idx[2] + 1; k < nref.size(); k++) S.push_back(k);
    for (size_t k = 0; k < idx[0]; k++) S.push_back(k);
    if (S.size() != used.size()) return out;
    std::vector<int> order;
    const bool first0 = unit0_layer1(L);   // unit 0 = layer 1's colour (see unit0_layer1)
    if (first0) order.push_back(0);
    for (int x : used)
        if (x) order.push_back(x);
    if (!first0 && used.count(0)) order.push_back(0);
    std::map<int, size_t> um;
    for (size_t k = 0; k < order.size(); k++) um.emplace(order[k], S[k]);
    static const std::regex T(R"(^TEX\w* [^,]+, (-?)(f\[(TEX\d)\](\.(\w+))?|[^,]+), tex(\d+)$)");
    for (const std::string &l : L) {
        std::smatch m;
        if (!std::regex_search(l, m, T)) continue;
        auto ui = um.find(std::stoi(m[6].str()));
        if (ui == um.end()) continue;
        std::string c = "reg";
        if (m[3].matched) {
            std::string sw = m[5].matched ? m[5].str() : "xy";
            c = m[3].str() + "." + sw.substr(0, std::min<size_t>(2, sw.size()));
        }
        out[nref[ui->second].full].insert(c);
    }
    return out;
}

// the main-pass vertex program of each material raises a vertex input to a power: 'LG2 r, v[n]' (then EX2 of r times
// a constant). U3's layer-blend vertex programs do that to the vertex colour, the exponent being the material's blend
// offset (g_blendSoftness_blendOffset_linearBlendOffset y), when it is not 1
bool vc_blend_pow(Ps3Programs &P, const std::string &name) {
    if (!P.vcpow) {
        P.vcpow.emplace();
        const Pak &p = P.p;
        const auto mts = p.items_of("MATERIAL_TABLE_1");
        if (!mts.empty()) {
            const uint32_t pg = mts[0].page;
            const uint64_t b = mts[0].data_off();
            const uint32_t nmat = p.pu32(pg, b + 0xc);
            const ORef ma = bg::res(p, pg, b + 0x20), sr = bg::res(p, pg, b + 0x1c);
            for (uint32_t i = 0; i < nmat && ma && sr; i++) {
                try {
                    const Ref m = bg::need(p, ma->first, ma->second + 4 * i);
                    const Ref nmr = bg::need(p, m.first, m.second);
                    const std::string nm = p.pstr(nmr.first, nmr.second);
                    const ORef pl = bg::res(p, m.first, m.second + 0x10);
                    std::optional<Ref> node;
                    for (uint32_t k = 0; pl && k < 8 && !node; k++) {
                        const ORef ps = bg::res(p, pl->first, pl->second + 4 * k);
                        if (!ps || p.pu32(ps->first, ps->second) != 0) continue;
                        if (const ORef nd = bg::res(p, ps->first, ps->second + 0x10)) node = *nd;
                    }
                    if (!node) continue;
                    const uint32_t pid = bg::be16(p, p.pbase(node->first) + node->second);
                    const ORef vp = bg::res(p, sr->first, sr->second + 0x10ull * pid + 8);
                    if (!vp) continue;
                    const uint64_t V = p.pbase(vp->first) + vp->second;
                    if (V + 0x20 > p.d.size()) continue;
                    const uint32_t ninst = be32(p.d, V) >> 16, coff = be32(p.d, V + 16);
                    for (uint32_t n = 0; n < ninst + 4; n++) {
                        const uint64_t a = V + coff + 16ull * n;
                        if (a + 16 > p.d.size()) break;
                        const uint32_t d1 = be32(p.d, a + 4), d2 = be32(p.d, a + 8), d3 = be32(p.d, a + 12);
                        const uint32_t sop = (d1 >> 27) & 0x1f, s2 = ((d2 & 0x3f) << 11) | (d3 >> 21);
                        if (sop == 13 && (s2 & 3) == 2) {   // LG2 of a vertex input
                            P.vcpow->insert(nm);
                            break;
                        }
                        if (d3 & 1) break;   // end of program
                    }
                } catch (const std::exception &) {
                }
            }
        }
    }
    return P.vcpow->count(name) != 0;
}

// a hard-edge layer blend: 'MAD_SAT f, t.c, {100}, v' with t written by a texture read of one channel. The soft programs
// compute f = sat(v + t.c / (2s + 0.01)); with s = 0 that is the same f = sat(100 t.c + v)
bool hard_blend(Ps3Programs &P, const std::string &name) {
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return false;
    std::vector<Op> L;
    for (const std::string &l : e->second.first) L.push_back(parse_op(l));
    for (size_t k = 0; k < L.size(); k++) {
        const Op &o = L[k];
        if (o.op != "MAD_SAT" || o.a.size() != 3 || kval(o.a[1]) != 100.0 || starts(o.a[0], "-") || o.a[0].find('.') == std::string::npos) continue;
        const auto j = writer(L, base(o.a[0]), dot1(o.a[0]).substr(0, 1), int(k));
        if (j && *j >= 0 && starts(L[size_t(*j)].op, "TEX") && tex_unit(L[size_t(*j)].l)) return true;
    }
    return false;
}

namespace {
// an instruction line without register numbers and inline constant values
std::string norm_line(const std::string &l) {
    std::string o;
    bool in = false;
    for (size_t i = 0; i < l.size(); i++) {
        const char c = l[i];
        if (c == '{') {
            in = true;
            o += "{K";
            continue;
        }
        if (c == '}') {
            in = false;
            o += '}';
            continue;
        }
        if (in) continue;
        if ((c == 'R' || c == 'H') && i + 1 < l.size() && std::isdigit((unsigned char)l[i + 1]) && (i == 0 || !std::isalnum((unsigned char)l[i - 1]))) {
            o += c;
            while (i + 1 < l.size() && std::isdigit((unsigned char)l[i + 1])) i++;
            continue;
        }
        o += c;
    }
    return o;
}
// the fragment program text of a pass node
std::optional<std::vector<std::string>> node_lines(const Pak &p, const Ref &node, const Ref &sr) {
    const uint32_t pid = bg::be16(p, p.pbase(node.first) + node.second);
    const ORef t = bg::res(p, sr.first, sr.second + 0x10ull * pid + 12);
    if (!t) return std::nullopt;
    const uint64_t B = p.pbase(t->first) + t->second;
    if (B + 0x14 > p.d.size()) return std::nullopt;
    const uint32_t size = be32(p.d, B), off = be32(p.d, B + 16);
    const uint64_t a = std::min<uint64_t>(B + off, p.d.size()), e = std::min<uint64_t>(B + off + size, p.d.size());
    return dis(Bytes(p.d.begin() + std::ptrdiff_t(a), p.d.begin() + std::ptrdiff_t(std::max(a, e))), 4000);
}
// detect environment cubemap sampling and whether it is equalized by local ambient light (f[TEX5] * SSAO):
// NV40 register packing can emit 3-channel masks other than .xyz (e.g. MUL H0.xzw, H3.xyyz, {K}.xxxx followed by
// MAD H1.xyz, H1, H0.xzww, H2), which the single-line token matcher missed.
struct EnvInfo {
    bool has_env = false, amb_eq = false;
};

EnvInfo env_info(const std::vector<std::string> &L) {
    auto mask_of = [](const std::string &s) -> uint8_t {
        uint8_t m = 0;
        for (char c : s) {
            if (c == 'x') m |= 1u;
            else if (c == 'y') m |= 2u;
            else if (c == 'z') m |= 4u;
            else if (c == 'w') m |= 8u;
        }
        return m;
    };
    auto popc4 = [](uint8_t m) -> int {
        return int((m & 1u) + ((m >> 1) & 1u) + ((m >> 2) & 1u) + ((m >> 3) & 1u));
    };
    auto parse_reg = [](const std::string &tok, std::string &reg, std::string &swz) -> bool {
        const std::string t = rstrip(lstrip(tok, "-|"), "|");
        const size_t dot = t.find('.');
        reg = dot == std::string::npos ? t : t.substr(0, dot);
        swz = dot == std::string::npos ? "xyzw" : t.substr(dot + 1);
        return reg.size() >= 2 && (reg[0] == 'H' || reg[0] == 'R') && isdigits(reg.substr(1));
    };
    auto src_uses = [&](const std::string &tok, const std::map<std::string, uint8_t> &mp) -> bool {
        std::string r, sw;
        if (!parse_reg(tok, r, sw)) return false;
        auto it = mp.find(r);
        if (it == mp.end()) return false;
        const uint8_t used = mask_of(sw.substr(0, std::min<size_t>(3, sw.size())));
        return popc4(uint8_t(used & it->second)) >= 2;
    };
    auto is_wwww = [&](const std::string &tok) -> bool {
        std::string r, sw;
        return parse_reg(tok, r, sw) && sw == "wwww";
    };
    auto is_scalar_const = [](const std::string &tok) -> bool {
        const std::string t = lstrip(tok, "-");
        if (!starts(t, "{")) return false;
        const size_t p = t.find("}.");
        if (p == std::string::npos) return false;
        const std::string sw = t.substr(p + 2);
        return sw.size() == 4 && sw.find_first_not_of(sw[0]) == std::string::npos && std::strchr("xyzw", sw[0]) != nullptr;
    };

    EnvInfo out;
    std::map<std::string, uint8_t> amb, env, scaled;
    for (const std::string &l : L) {
        const Op o = parse_op(l);
        if (!o.ok || o.d.empty()) continue;
        std::string dst, dsw;
        if (!parse_reg(o.d, dst, dsw)) continue;
        const uint8_t dmask = o.d.find('.') == std::string::npos ? 0xfu : mask_of(dsw);
        const int dn = popc4(dmask);

        if ((o.op == "MAD" || o.op == "MUL") && o.a.size() >= 2 && dn >= 3) {
            if ((src_uses(o.a[0], scaled) && src_uses(o.a[1], amb)) || (src_uses(o.a[1], scaled) && src_uses(o.a[0], amb))) out.amb_eq = true;
        }

        uint8_t new_amb = 0, new_env = 0, new_scaled = 0;
        if (o.op == "MOV" && !o.a.empty()) {
            if (starts(o.a[0], "f[TEX5]")) new_amb = uint8_t(dmask & 7u);
            else if (dn >= 3) {
                if (src_uses(o.a[0], amb)) new_amb = uint8_t(dmask & 7u);
                if (src_uses(o.a[0], env)) new_env = dmask;
                if (src_uses(o.a[0], scaled)) new_scaled = dmask;
            }
        } else if (o.op == "MUL" && o.a.size() >= 2) {
            if ((src_uses(o.a[0], amb) && is_wwww(o.a[1])) || (src_uses(o.a[1], amb) && is_wwww(o.a[0]))) new_amb = dmask;
            if (dn == 3 && ((src_uses(o.a[0], env) && is_scalar_const(o.a[1])) || (src_uses(o.a[1], env) && is_scalar_const(o.a[0])))) new_scaled = dmask;
        } else if (starts(o.op, "TEX") && o.a.size() >= 2 && dn == 3) {
            std::string r, sw;
            if (auto u = tex_unit(o.l); u && *u < 12 && parse_reg(o.a[0], r, sw) && r[0] == 'H') {
                new_env = dmask;
                out.has_env = true;
            }
        }

        auto upd = [&](std::map<std::string, uint8_t> &mp, uint8_t nm) {
            if (nm) mp[dst] = nm;
            else if (auto it = mp.find(dst); it != mp.end()) {
                it->second = uint8_t(it->second & ~dmask);
                if (popc4(it->second) < 2) mp.erase(it);
            }
        };
        upd(amb, new_amb);
        upd(env, new_env);
        upd(scaled, new_scaled);
    }
    return out;
}
}  // namespace

std::set<std::string> program_tokens(Ps3Programs &P, const std::string &name) {
    if (!P.tokens) {
        P.tokens.emplace();
        const Pak &p = P.p;
        const auto mts = p.items_of("MATERIAL_TABLE_1");
        if (!mts.empty()) {
            const uint32_t pg = mts[0].page;
            const uint64_t b = mts[0].data_off();
            const uint32_t nmat = p.pu32(pg, b + 0xc);
            const ORef ma = bg::res(p, pg, b + 0x20), sr = bg::res(p, pg, b + 0x1c);
            for (uint32_t i = 0; i < nmat && ma && sr; i++) {
                try {
                    const Ref m = bg::need(p, ma->first, ma->second + 4 * i);
                    const Ref nmr = bg::need(p, m.first, m.second);
                    const std::string nm = p.pstr(nmr.first, nmr.second);
                    if (P.tokens->count(nm)) continue;
                    const ORef pl = bg::res(p, m.first, m.second + 0x10);
                    const uint32_t c = g_u2 ? 8u : p.pu32(m.first, m.second + 0xc);
                    const uint32_t npass = c > 0 && c <= 32 ? std::min<uint32_t>(c, 8u) : 8u;
                    std::optional<Ref> node;   // the main pass: the first technique pass of kind 0
                    for (uint32_t k = 0; pl && k < npass && !node; k++) {
                        const ORef ps = bg::res(p, pl->first, pl->second + 4 * k);
                        if (!ps || p.pu32(ps->first, ps->second) != 0) continue;
                        if (const ORef nd = bg::res(p, ps->first, ps->second + 0x10)) node = *nd;
                    }
                    if (!node) continue;
                    const auto L = node_lines(p, *node, *sr);
                    if (!L) continue;
                    std::set<std::string> tok;
                    for (const std::string &l : *L) tok.insert(norm_line(l));
                    for (uint32_t k = 0; pl && k < npass; k++) {
                        const ORef ps = bg::res(p, pl->first, pl->second + 4 * k);
                        if (!ps) continue;
                        const ORef nd = bg::res(p, ps->first, ps->second + 0x10);
                        if (!nd || (nd->first == node->first && nd->second == node->second)) continue;
                        const auto L2 = node_lines(p, *nd, *sr);
                        if (!L2) continue;
                        const std::string pre = u3::fmt("@%x:", p.pu32(ps->first, ps->second + 8));
                        tok.insert(pre);
                        for (const std::string &l : *L2) tok.insert(pre + norm_line(l));
                    }
                    (*P.tokens)[nm] = std::move(tok);
                } catch (const std::exception &) {
                }
            }
        }
    }
    auto it = P.tokens->find(name);
    return it == P.tokens->end() ? std::set<std::string>() : it->second;
}

std::optional<bool> water_fresnel_added(Ps3Programs &P, const std::string &name) {
    if (!P.table) build_table(P);
    const auto e = P.table->find(name);
    if (e == P.table->end()) return std::nullopt;
    // from the Fresnel power (the last EX2) to the display curve (its 0.0001 floor): a mix takes the difference of the
    // two colours, 'MAD H.xyz, reflection, scale, -refraction', or takes a part of the one colour away, 'MAD H.xyz, f, -H, H'
    static const std::regex DIFFERENCE(R"(^MAD\S* [HR]\d+\.xyz, .*, -[HR]\d+(,|$))");
    bool power = false, mixed = false;
    for (const std::string &l : e->second.first) {
        if (l.find("{1,1,1,0}") != std::string::npos) return std::nullopt;   // the foam's white
        if (l.find("0.0001,") != std::string::npos) break;
        if (l.rfind("EX2", 0) == 0) power = true, mixed = false;
        mixed = mixed || std::regex_search(l, DIFFERENCE);
    }
    if (!power) return std::nullopt;
    return !mixed;
}

// the constant table of a program (big endian): u32 +0x14 count, then one u32 offset per constant to {u16 n, n x u16
// index of the 16-byte code slot holding the constant}. Every such slot gets a value naming its constant, so the
// disassembly shows where each is read
std::vector<std::map<std::string, std::string>> constant_reads(const Pak &p, const std::string &name) {
    std::vector<std::map<std::string, std::string>> out;
    const auto mts = p.items_of("MATERIAL_TABLE_1");
    if (mts.empty()) return out;
    const uint32_t pg = mts[0].page;
    const uint64_t b = mts[0].data_off();
    const ORef ma = bg::res(p, pg, b + 0x20), sr = bg::res(p, pg, b + 0x1c);
    for (uint32_t i = 0; ma && sr && i < p.pu32(pg, b + 0xc); i++) {
        const Ref m = bg::need(p, ma->first, ma->second + 4ull * i), nn = bg::need(p, m.first, m.second);
        if (p.pstr(nn.first, nn.second) != name) continue;
        for (const bg::WalkNode &w : bg::walk_passes(p, m)) {
            const Ref node = w.node;
            const ORef names = bg::res(p, node.first, node.second + 0x14);
            const ORef t = bg::res(p, sr->first, sr->second + 0x10ull * bg::be16(p, p.pbase(node.first) + node.second) + 12);
            if (!names || !t) continue;
            std::map<uint32_t, std::string> by_id;   // the material's own constants (kind 2), by their place in the program's table
            for (uint32_t k = 0; k < 64; k++) {
                const uint64_t e = p.pbase(names->first) + names->second + 0x10ull * k;
                const ORef s = bg::res(p, names->first, names->second + 0x10ull * k + 0xc);
                if (!s || e + 0x10 > p.d.size()) break;
                const std::string c = p.pstr(s->first, s->second);
                if (c.size() < 3 || !std::isprint((unsigned char)c[0])) break;
                if (p.d[e + 7] == 2 && be32(p.d, e) >> 16 < 0x100) by_id[be32(p.d, e) >> 16] = c;
            }
            const uint64_t B = p.pbase(t->first) + t->second;
            const uint32_t size = be32(p.d, B), off = be32(p.d, B + 0x10), count = be32(p.d, B + 0x14);
            if (B + off + size > p.d.size() || 0x18ull + 4ull * count > off) continue;
            Bytes code(p.d.begin() + std::ptrdiff_t(B + off), p.d.begin() + std::ptrdiff_t(B + off + size));
            std::map<std::string, std::string> reads;
            for (const auto &[k, c] : by_id) {
                if (k >= count) continue;
                reads[c];
                const uint64_t l = B + be32(p.d, B + 0x18 + 4ull * k);
                uint32_t bits;
                const float mark = float(1000 * (k + 1));
                std::memcpy(&bits, &mark, 4);
                const uint8_t v[4] = {uint8_t(bits >> 8), uint8_t(bits), uint8_t(bits >> 24), uint8_t(bits >> 16)};   // half words swapped
                for (uint32_t q = 0; q < bg::be16(p, l); q++)
                    for (uint64_t at = 16ull * bg::be16(p, l + 2 + 2ull * q), z = at; z < at + 16 && z + 4 <= code.size(); z += 4) std::copy(v, v + 4, code.begin() + std::ptrdiff_t(z));
            }
            static const std::regex READ(R"(\{(\d+)000,\1[0]00,\1[0]00,\1[0]00\}(?:\.([xyzw]+))?)");
            for (const std::string &l : dis(code, 4000))
                for (std::sregex_iterator r(l.begin(), l.end(), READ), end; r != end; ++r) {
                    const std::string sw = (*r)[2].matched ? (*r)[2].str() : "xyzw";
                    auto c = by_id.find(uint32_t(std::stoul((*r)[1])) - 1);
                    if (c != by_id.end()) reads[c->second] += sw.find_first_not_of(sw[0]) == std::string::npos ? sw.substr(0, 1) : sw;
                }
            out.push_back(std::move(reads));
        }
        return out;
    }
    return out;
}

namespace {

// the normal map of a program whose blue channel it multiplies something by ("" = none); colour: only a colour (.xyz), not an
// alpha (most hair keeps its cut-out there)
std::string blue_factor(const std::vector<std::string> &lines, const Refs &nref, const std::map<int, size_t> &units, bool colour = false) {
    std::vector<Op> O;
    for (const std::string &l : lines) O.push_back(parse_op(l));
    for (size_t i = 0; i < O.size(); i++) {
        if (!starts(O[i].op, "TEX") || O[i].d.find('.') == std::string::npos || dot1(O[i].d) != "z") continue;
        const auto u = tex_unit(O[i].l);
        const auto at = u ? units.find(*u) : units.end();
        if (at == units.end() || at->second >= nref.size()) continue;
        const std::string &tex = nref[at->second].full;
        if (tex.find("-normal") == std::string::npos) continue;
        const std::string blue = base(O[i].d) + ".zzzz";
        for (size_t k = i + 1; k < O.size() && O[k].d != O[i].d; k++)
            if ((starts(O[k].op, "MUL") || starts(O[k].op, "MAD")) && (!colour || ends(O[k].d, ".xyz")))
                for (size_t a = 0; a < std::min<size_t>(2, O[k].a.size()); a++)
                    if (O[k].a[a] == blue) return tex;
    }
    return "";
}

}  // namespace

std::string normal_blue_mask(Ps3Programs &P, const std::string &name) {
    if (!P.table) build_table(P);
    const auto e = P.table->find(name);
    if (e == P.table->end() || !P.units) return "";
    const auto units = P.units->find(name);
    return units == P.units->end() ? "" : blue_factor(e->second.first, e->second.second, units->second);
}

std::string hair_blue_mask(const Pak &p, const std::string &name) {
    const auto mts = p.items_of("MATERIAL_TABLE_1");
    if (mts.empty()) return "";
    const uint32_t pg = mts[0].page;
    const uint64_t b = mts[0].data_off();
    const ORef ma = bg::res(p, pg, b + 0x20), sr = bg::res(p, pg, b + 0x1c), th = bg::res(p, pg, b + 0x18);
    std::vector<bg::Material3> mats;
    std::vector<bg::Texture3> texs;
    bg::read_materials(p, mats, texs);
    for (uint32_t i = 0; ma && sr && th && i < p.pu32(pg, b + 0xc); i++) {
        const Ref m = bg::need(p, ma->first, ma->second + 4ull * i), nn = bg::need(p, m.first, m.second);
        if (p.pstr(nn.first, nn.second) != name) continue;
        // (hair's first pass only writes its normals and depth: the lit ones come after it; a pass's first program is its own)
        for (const bg::WalkNode &w : bg::walk_passes(p, m)) {
            if (w.e != 0) continue;
            const Refs nref = node_textures(p, w.node, th, texs);
            if (const auto lines = node_program(p, w.node, sr))
                if (const std::string tex = blue_factor(*lines, nref, node_units(p, w.node, nref.size()), true); !tex.empty()) return tex;
        }
        break;
    }
    return "";
}

bool no_specular(Ps3Programs &P, const std::string &name) {
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return false;
    const auto &[L, nref] = e->second;
    if (L.empty()) return false;
    bool has_t14_xyz = false, has_t14_w = false, has_t15 = false, has_env = env_info(L).has_env, has_pow = false;
    for (const std::string &l : L) {
        if (l.find("TXB") == 0 || l.find("TXL") == 0) has_env = true;
        if (l.find("POW") == 0) has_pow = true;
        if (l.find("tex15") != std::string::npos) has_t15 = true;
        if (l.find("tex14") != std::string::npos) {
            const size_t cm = l.find(',');
            if (cm != std::string::npos && l.substr(0, cm).find(".xyz") != std::string::npos) has_t14_xyz = true;
            else has_t14_w = true;
        }
    }
    if (!has_t14_xyz || has_t14_w || has_t15 || has_env) return false;
    // verify the final colour write before MAX H0.xyz is a diffuse MUL (not a specular/reflection MAD or ADD),
    // allowing a trailing incandescence/fog lerp MAD H0.xyz, f, (target - H0), H0 when the program has no POW
    std::vector<Op> O;
    if (!g_u2 && !has_pow) {
        O.reserve(L.size());
        for (const std::string &l : L) O.push_back(parse_op(l));
    }
    for (int i = int(L.size()) - 1; i >= 0; i--) {
        const Op o = O.empty() ? parse_op(L[size_t(i)]) : O[size_t(i)];
        if (!o.ok || o.d.empty()) continue;
        if (o.op == "MAX" && base(o.d) == "H0") continue;
        if (o.d == "H0.w") continue;
        if (base(o.d) == "H0" && (o.d == "H0" || (o.d.find('.') != std::string::npos && dot1(o.d) == "xyz"))) {
            if (o.op == "MUL") return true;
            if (!g_u2 && !has_pow && o.op == "MAD" && o.a.size() == 3 && !starts(o.a[2], "-") && base(o.a[2]) == "H0") {
                bool is_lerp = false;
                for (int at = 0; at < 2 && !is_lerp; at++) {
                    if (starts(o.a[size_t(at)], "-") || !in_HR(base(o.a[size_t(at)]))) continue;
                    const auto jw = writer(O, base(o.a[size_t(at)]), "x", i);
                    if (!jw || *jw < 0) continue;
                    const Op &w = O[size_t(*jw)];
                    if ((w.op == "MAD" && w.a.size() == 3 && starts(w.a[2], "-") && base(w.a[2].substr(1)) == "H0") ||
                        (w.op == "ADD" && w.a.size() == 2 &&
                         ((starts(w.a[0], "-") && base(w.a[0].substr(1)) == "H0") ||
                          (starts(w.a[1], "-") && base(w.a[1].substr(1)) == "H0"))))
                        is_lerp = true;
                }
                if (is_lerp) continue;
            }
            return false;
        }
    }
    return false;
}

std::vector<FeatureNeed> program_features(Ps3Programs &P, const std::string &name) {
    // (feature, instruction, need): need = true: the instruction implies the feature; false: without the instruction the
    // feature is absent. Material instances it applies to in the 427 levels / share of them retail agrees with
    struct Rule {
        const char *feat, *tok;
        bool need;
    };
    static const Rule R[] = {
        {"AMBIENT_LIGHT_ADD_AMBIENT_DIFFUSE", "@4:MAD H.xyz, R, {K}.xxxx, R", true},             // with the next: 1878, 1.000
        {"AMBIENT_LIGHT_ADD_AMBIENT_DIFFUSE", "MAD H.xyz, R, {K}.xxxx, R", true},
        {"AMBIENT_LIGHT_ADD_AMBIENT_DIFFUSE", "@6:MUL H.xyz, H, H.wwww", false},                 // 16617, 0.998
        {"SPECULAR_LIGHT_ADD_ENVIRONMENT", "TEX H.xyz, H, tex3", true},                          // 903, 1.000
        {"SPECULAR_LIGHT_APPLY_METALNESS", "@8:ADD H.xyz, R, {K}.xxxx", true},                   // 123, 1.000
        {"SPECULAR_LIGHT_APPLY_METALNESS", "MUL H.xyz, H, H", false},                            // 1630, 1.000
        {"SPECULAR_LIGHT_ADD_AMBIENT_SPEC", "@5:TEX R, R, tex15", true},                         // 3297, 1.000
        {"SPECULAR_LIGHT_ADD_RUNTIME_LIGHTS", "@5:TEX R, R, tex15", true},                       // 3297, 1.000
        {"FINAL_COLOR_ADD_SPECULAR_LIGHT", "@5:TEX R, R, tex14", true},                          // 4408, 1.000
        {"SPECULAR_LIGHT_ADD_SUNLIGHT", "@5:MUL H.x, R.wwww, H.wwww", true},                     // 917, 1.000
        {"COLOR_4_BLACK", "MAD H.w, H, -H.yyyy, H.yyyy", true},                                  // 231, 1.000
        {"DIFFUSE_LIGHT_ADD_SUNLIGHT", "DP3_SAT H.w, R, -{K}", true},                            // 9299, 1.000
        {"NORMAL_1_USE_NORMAL_MAP", "@5:MAD H.xy, H.wwww, H, H", true},                          // 2546, 1.000
        {"NORMAL_1_BLEND_NORMAL_2", "@2:MAD H.zw, H.xxxx, H, H.xxxy", true},                     // 4937, 1.000
    };
    std::vector<FeatureNeed> out;
    const std::set<std::string> T = program_tokens(P, name);
    if (T.empty()) return out;
    auto push = [&](const std::string &feat, bool need) {
        if (std::none_of(out.begin(), out.end(), [&](const FeatureNeed &x) { return x.feat == feat; })) out.push_back({feat, need});
    };
    if (!P.table) build_table(P);
    if (auto e = P.table->find(name); e != P.table->end()) {
        const EnvInfo ei = env_info(e->second.first);
        if (ei.has_env) push("SPECULAR_LIGHT_ADD_ENVIRONMENT", true);
        push("SPECULAR_LIGHT_ENVIRONMENT_AMBIENT_EQUALIZATION", ei.amb_eq);
    }
    const bool nospec0 = no_specular(P, name);
    for (const Rule &r : R) {
        if (nospec0 && (std::strcmp(r.feat, "FINAL_COLOR_ADD_SPECULAR_LIGHT") == 0 ||
                        std::strcmp(r.feat, "SPECULAR_LIGHT_ADD_AMBIENT_SPEC") == 0 ||
                        std::strcmp(r.feat, "SPECULAR_LIGHT_ADD_RUNTIME_LIGHTS") == 0 ||
                        std::strcmp(r.feat, "SPECULAR_LIGHT_ADD_SUNLIGHT") == 0))
            continue;
        const bool t = T.count(r.tok) != 0;
        if (r.need != t) continue;   // the rule does not apply
        push(r.feat, r.need);
    }
    if (nospec0) push("FINAL_COLOR_ADD_SPECULAR_LIGHT", false);
    // U3: pass-0 metalness computes lerp(1, diffuse, metalness) as:
    //   MAD R<n>.xyz, H<m>[.sw], {K}.cccc, -{K}.cccc
    //   ADD H<k>.xyz, R<n>, {1}
    if (!g_u2 && !nospec0) {
        if (auto e = P.table->find(name); e != P.table->end()) {
            const auto &L = e->second.first;
            for (size_t k = 0; k + 1 < L.size(); k++) {
                const Op o = parse_op(L[k]);
                if (!o.ok || o.op != "MAD" || o.a.size() != 3 || !starts(o.d, "R")) continue;
                if (o.d.find('.') == std::string::npos || dot1(o.d) != "xyz") continue;
                if (!starts(o.a[0], "H") || !starts(o.a[1], "{") || !starts(o.a[2], "-") || o.a[2].substr(1) != o.a[1]) continue;
                const std::string rbase = base(o.d);
                for (size_t j = k + 1; j < std::min(L.size(), k + 6); j++) {
                    const Op o2 = parse_op(L[j]);
                    if (!o2.ok || o2.op != "ADD" || o2.a.size() != 2 || !starts(o2.d, "H")) continue;
                    if (o2.d.find('.') == std::string::npos || dot1(o2.d) != "xyz") continue;
                    if (base(o2.a[0]) == rbase && starts(o2.a[1], "{") && o2.a[1].find('1') != std::string::npos) {
                        push("SPECULAR_LIGHT_APPLY_METALNESS", true);
                        k = L.size();
                        break;
                    }
                }
            }
        }
    }
    // U3: a layer-2 specular mask multiplied by (1 - blend) (MAD dst.w, blend, -mask2, mask2) leaves layer 1 specular
    // black (COLOR_4_BLACK); a layer-1 mask multiplied by blend (MUL dst.w, blend, mask1) leaves layer 2 black (COLOR_5_BLACK)
    const auto cm = colour_spec_mask(P, name);
    if (!nospec0 && cm.size() == 1) {
        if (auto e = P.table->find(name); e != P.table->end()) {
            std::vector<Op> O;
            for (const std::string &l : e->second.first) O.push_back(parse_op(l));
            std::set<int> cu;
            for (const Op &o : O)
                if (starts(o.op, "TEX") && !o.d.empty() && o.d.find('.') != std::string::npos && dot1(o.d) == "xyz")
                    if (auto u = tex_unit(o.l); u && *u < 12) cu.insert(*u);
            if (cu.size() >= 2 && cm[0].layer == 2) {
                for (size_t k = 0; k < O.size(); k++) {
                    const Op &o = O[k];
                    if (o.op != "MAD" || o.a.size() != 3 || o.d.find('.') == std::string::npos || dot1(o.d) != "w") continue;
                    const std::string &a1 = o.a[1], &a2 = o.a[2];
                    if (!starts(a1, "-") || starts(a2, "-") || a1.substr(1) != a2) continue;
                    const std::string wc = comp(a2, "w");
                    const auto jm = writer(O, base(a2), wc, int(k));
                    if (!jm || *jm < 0) continue;
                    const Op &mw = O[size_t(*jm)];
                    const bool is_2ch = mw.op == "MUL" && mw.a.size() == 2 && mw.d.find('.') != std::string::npos && dot1(mw.d) == wc;
                    const bool is_1ch = starts(mw.op, "TEX") && mw.d.find('.') != std::string::npos && dot1(mw.d).find(wc) != std::string::npos;
                    if (is_2ch || is_1ch) {
                        push("COLOR_4_BLACK", true);
                        break;
                    }
                }
            } else if (cu.size() >= 2 && cm[0].layer == 1) {
                // check final specular MAD H0.xyz, spec, reg.wwww, diff where reg.w = MUL blend, c1.cccc
                for (int k = int(O.size()) - 1; k >= 0; k--) {
                    const Op &o = O[size_t(k)];
                    if (!o.ok || o.op == "MAX" || o.d == "H0.w") continue;
                    if (base(o.d) != "H0" || o.d.find('.') == std::string::npos || dot1(o.d) != "xyz") continue;
                    if (o.op == "MAD" && o.a.size() == 3) {
                        for (int at = 0; at < 2; at++) {
                            const std::string &op = o.a[size_t(at)];
                            if (starts(op, "-") || op.find('.') == std::string::npos) continue;
                            const std::string sw = dot1(op);
                            if (sw.size() != 4 || sw != std::string(4, sw[0])) continue;
                            const auto jm = writer(O, base(op), std::string(1, sw[0]), k);
                            if (!jm || *jm < 0) continue;
                            const Op &mw = O[size_t(*jm)];
                            if (mw.op != "MUL" || mw.a.size() != 2) continue;
                            int col_hit = 0, other_hit = 0;
                            for (int bi = 0; bi < 2; bi++) {
                                if (starts(mw.a[size_t(bi)], "-") || !in_HR(base(mw.a[size_t(bi)]))) continue;
                                const std::string lc = comp(mw.a[size_t(bi)], std::string(1, sw[0]));
                                const auto jt = writer(O, base(mw.a[size_t(bi)]), lc, *jm);
                                if (jt && *jt >= 0 && starts(O[size_t(*jt)].op, "TEX")) {
                                    if (auto u = tex_unit(O[size_t(*jt)].l); u && cu.count(*u) && *u == *cu.begin()) col_hit++;
                                    else other_hit++;
                                } else if (g_u2 || !jt || *jt < 0 || O[size_t(*jt)].op != "MAD")
                                    other_hit++;
                            }
                            if (col_hit == 1 && other_hit == 1) push("COLOR_5_BLACK", true);
                        }
                    }
                    break;
                }
            }
        }
    }
    return out;
}

std::vector<ColourSpecMask> colour_spec_mask(Ps3Programs &P, const std::string &name) {
    std::vector<ColourSpecMask> out;
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return out;
    const auto &[L, nref] = e->second;
    std::vector<Op> O;
    for (const std::string &l : L) O.push_back(parse_op(l));
    // the colour layers: the sampler units read as .xyz below 12 in ascending order (layer 1 the first colour map)
    std::set<int> cu;
    for (const Op &o : O)
        if (starts(o.op, "TEX") && !o.d.empty() && o.d.find('.') != std::string::npos && dot1(o.d) == "xyz")
            if (auto u = tex_unit(o.l); u && *u < 12) cu.insert(*u);
    std::optional<std::map<int, size_t>> um;
    try {
        um = unit_map(nref, L);
    } catch (const std::exception &) {
    }
    auto is_chan_bcast = [](const std::string &s, char &ch) {
        if (starts(s, "-") || s.find('.') == std::string::npos) return false;
        const std::string sw = dot1(s);
        if (sw.size() != 4 || sw.find_first_not_of(sw[0]) != std::string::npos || std::string("xyz").find(sw[0]) == std::string::npos) return false;
        ch = sw[0];
        return true;
    };
    auto add_mask = [&](int u, char c1, char c2, char c3) {
        ColourSpecMask m;
        m.layer = int(std::distance(cu.begin(), cu.find(u))) + 1;
        m.c1 = c1;
        m.c2 = c2;
        m.c3 = c3;
        if (um)
            if (auto ui = um->find(u); ui != um->end() && ui->second < nref.size()) {
                const auto &r = nref[ui->second];
                m.full = r.full;
                m.gamma = ((r.fl[2] >> 20) >> xyzw(c1)) & 1;
            }
        if (m.layer <= 2 && std::none_of(out.begin(), out.end(), [&](const ColourSpecMask &x) { return x.layer == m.layer; })) out.push_back(m);
    };
    for (size_t k = 0; k < O.size(); k++) {
        const Op &o = O[k];
        // c = t.c1 * t.c2 (+ x): a product of two channels of one colour read, into .w (or .xyz on rock+sand slope)
        if (!((o.op == "MUL" && o.a.size() == 2) || (o.op == "MAD" && o.a.size() == 3)) || o.d.find('.') == std::string::npos) continue;
        const std::string dm = dot1(o.d);
        if (dm != "w" && dm != "xyz") continue;
        char c1 = 0, c2 = 0;
        if (base(o.a[0]) != base(o.a[1]) || !is_chan_bcast(o.a[0], c1) || !is_chan_bcast(o.a[1], c2) || c1 == c2) continue;
        const auto ja = writer(O, base(o.a[0]), std::string(1, c1), int(k)), jb = writer(O, base(o.a[0]), std::string(1, c2), int(k));
        if (!ja || !jb || *ja < 0 || *ja != *jb) continue;
        const Op &t = O[size_t(*ja)];
        const auto u = tex_unit(t.l);
        if (!starts(t.op, "TEX") || !u || !cu.count(*u) || t.d.find('.') == std::string::npos) continue;
        const std::string td = dot1(t.d);
        if (td.find_first_not_of("xyz") != std::string::npos || td.find(c1) == std::string::npos || td.find(c2) == std::string::npos) continue;
        // check optional 3rd channel product: MUL/MAD .w, prod, t.c3 (e.g. cha-jagged-rock-to-vertical-rock: R*G*B)
        char c3 = 0;
        if (dm == "w") {
            const std::string dreg = base(o.d);
            for (size_t j = k + 1; j < O.size(); j++) {
                const Op &uop = O[j];
                if (!((uop.op == "MUL" && uop.a.size() == 2) || (uop.op == "MAD" && uop.a.size() == 3))) {
                    if (base(uop.d) == dreg && (uop.d.find('.') == std::string::npos || dot1(uop.d).find('w') != std::string::npos)) break;
                    continue;
                }
                if (uop.d.find('.') != std::string::npos && dot1(uop.d) == "w") {
                    for (int at = 0; at < 2; at++) {
                        char ch3 = 0;
                        if (base(uop.a[size_t(at)]) == dreg && !starts(uop.a[size_t(at)], "-") &&
                            is_chan_bcast(uop.a[size_t(1 - at)], ch3) && ch3 != c1 && ch3 != c2) {
                            const auto jc = writer(O, base(uop.a[size_t(1 - at)]), std::string(1, ch3), int(j));
                            if (jc && *jc == *ja) c3 = ch3;
                        }
                    }
                }
                if (base(uop.d) == dreg && (uop.d.find('.') == std::string::npos || dot1(uop.d).find('w') != std::string::npos)) break;
            }
        }
        add_mask(*u, c1, c2, c3);
    }
    // sequential 2-op vector specular multiply on single-layer rocks: MUL tmp.xyz, t.c1, spec; MAD out.xyz, tmp, t.c2, diff
    for (size_t k = 0; k < O.size(); k++) {
        const Op &o = O[k];
        if (o.op != "MUL" || o.a.size() != 2 || o.d.find('.') == std::string::npos || dot1(o.d) != "xyz") continue;
        const std::string dreg = base(o.d);
        for (int at = 0; at < 2; at++) {
            char c1 = 0;
            if (!is_chan_bcast(o.a[size_t(at)], c1)) continue;
            const std::string treg = base(o.a[size_t(at)]);
            const auto jt = writer(O, treg, std::string(1, c1), int(k));
            if (!jt || *jt < 0) continue;
            const Op &t = O[size_t(*jt)];
            const auto u = tex_unit(t.l);
            if (!starts(t.op, "TEX") || !u || !cu.count(*u) || t.d.find('.') == std::string::npos) continue;
            const std::string td = dot1(t.d);
            if (td.find_first_not_of("xyz") != std::string::npos) continue;
            for (size_t j = k + 1; j < O.size(); j++) {
                const Op &uop = O[j];
                if ((uop.op == "MUL" && uop.a.size() == 2) || (uop.op == "MAD" && uop.a.size() == 3)) {
                    if (uop.d.find('.') != std::string::npos && dot1(uop.d) == "xyz")
                        for (int bt = 0; bt < 2; bt++) {
                            char c2 = 0;
                            if (!starts(uop.a[size_t(bt)], "-") && base(uop.a[size_t(bt)]) == dreg &&
                                is_chan_bcast(uop.a[size_t(1 - bt)], c2) && c2 != c1) {
                                const auto jt2 = writer(O, base(uop.a[size_t(1 - bt)]), std::string(1, c2), int(j));
                                if (jt2 && *jt2 == *jt) add_mask(*u, c1, c2, 0);
                            }
                        }
                }
                if (base(uop.d) == dreg && (uop.d.find('.') == std::string::npos || dot1(uop.d).find('x') != std::string::npos)) break;
            }
        }
    }
    // 1-channel colour-map specular masks (Shambhala, Village, Gompa, Train Wreck): trace the scalar broadcast operand of
    // the final specular MAD H0.xyz, spec, reg.cccc, diffuse back to colour-map reads (direct, blended, blend*c1, (1-blend)*c2)
    if (!no_specular(P, name) && !cu.empty()) {
        auto is_non_color_ref = [](const std::string &shrt) {
            return shrt.find("-spec") != std::string::npos || shrt.find("-mask") != std::string::npos ||
                   shrt.find("-detail") != std::string::npos || shrt.find("-blend") != std::string::npos ||
                   shrt.find("-height") != std::string::npos || shrt.find("-normal") != std::string::npos;
        };
        auto layer_of_unit = [&](int u) -> int {
            if (cu.count(u)) {
                if (um)
                    if (auto ui = um->find(u); ui != um->end() && ui->second < nref.size() && is_non_color_ref(nref[ui->second].shrt))
                        return 0;
                const int l = int(std::distance(cu.begin(), cu.find(u))) + 1;
                return l <= 2 ? l : 0;
            }
            if (um) {
                auto ui = um->find(u);
                if (ui != um->end() && ui->second < nref.size()) {
                    const std::string &sh = nref[ui->second].shrt;
                    if (sh.find("color") == std::string::npos || is_non_color_ref(sh)) return 0;
                    for (int cu_u : cu) {
                        auto cui = um->find(cu_u);
                        if (cui != um->end() && cui->second < nref.size() && nref[cui->second].shrt == sh) {
                            const int l = int(std::distance(cu.begin(), cu.find(cu_u))) + 1;
                            return l <= 2 ? l : 0;
                        }
                    }
                }
            }
            return 0;
        };
        struct Hit1 { int layer; int unit; char ch; };
        std::function<std::vector<Hit1>(const std::string &, char, int, int, bool)> trace1 =
            [&](const std::string &reg, char ch, int before, int depth, bool allow_lerp1) -> std::vector<Hit1> {
            if (depth > 6 || !in_HR(reg)) return {};
            const auto jw = writer(O, reg, std::string(1, ch), before);
            if (!jw || *jw < 0) return {};
            const Op &w = O[size_t(*jw)];
            if (starts(w.op, "TEX")) {
                const auto u = tex_unit(w.l);
                if (!u || *u >= 12 || std::string("xyz").find(ch) == std::string::npos) return {};
                const int l = layer_of_unit(*u);
                if (l > 0) return {{l, *u, ch}};
                return {};
            }
            if (w.op == "MOV" && w.a.size() == 1 && !starts(w.a[0], "-") && in_HR(base(w.a[0]))) {
                const char nc = comp(w.a[0], std::string(1, ch))[0];
                return trace1(base(w.a[0]), nc, *jw, depth + 1, allow_lerp1);
            }
            if (w.op == "MUL" && w.a.size() == 2) {
                std::vector<Hit1> h0, h1;
                if (!starts(w.a[0], "-") && in_HR(base(w.a[0]))) h0 = trace1(base(w.a[0]), comp(w.a[0], std::string(1, ch))[0], *jw, depth + 1, false);
                if (!starts(w.a[1], "-") && in_HR(base(w.a[1]))) h1 = trace1(base(w.a[1]), comp(w.a[1], std::string(1, ch))[0], *jw, depth + 1, false);
                if (!h0.empty() && h1.empty()) return h0;
                if (!h1.empty() && h0.empty()) return h1;
                if (!g_u2 && !h0.empty() && !h1.empty()) {
                    // sequential channel product on the same layer/unit (e.g. f * c1.z * c1.x)
                    const int l0 = h0[0].layer, u0 = h0[0].unit;
                    auto same_lu = [&](const std::vector<Hit1> &v) {
                        return std::all_of(v.begin(), v.end(), [&](const Hit1 &x) { return x.layer == l0 && x.unit == u0; });
                    };
                    if (same_lu(h0) && same_lu(h1)) {
                        for (const Hit1 &x : h1)
                            if (std::none_of(h0.begin(), h0.end(), [&](const Hit1 &y) { return y.ch == x.ch; })) h0.push_back(x);
                        return h0;
                    }
                }
                return {};
            }
            if (w.op == "MAD" && w.a.size() == 3) {
                // blend * (m1 - 1) for lerp(1, m1, blend) when fed into MAD spec, dst, spec, spec
                if (allow_lerp1 && starts(w.a[2], "-")) {
                    const std::string neg2 = w.a[2].substr(1);
                    if (neg2 == w.a[0] && !starts(w.a[1], "-") && in_HR(base(w.a[1])))
                        return trace1(base(w.a[1]), comp(w.a[1], std::string(1, ch))[0], *jw, depth + 1, false);
                    if (neg2 == w.a[1] && !starts(w.a[0], "-") && in_HR(base(w.a[0])))
                        return trace1(base(w.a[0]), comp(w.a[0], std::string(1, ch))[0], *jw, depth + 1, false);
                }
                // (1 - blend) * m2: MAD dst, blend, -m2, m2
                if (starts(w.a[1], "-") && !starts(w.a[2], "-") && w.a[1].substr(1) == w.a[2] && in_HR(base(w.a[2])))
                    return trace1(base(w.a[2]), comp(w.a[2], std::string(1, ch))[0], *jw, depth + 1, false);
                // blend(m1, m2): MAD dst, blend, (m1 - m2), m2
                if (!starts(w.a[2], "-") && in_HR(base(w.a[2]))) {
                    const std::string b2 = base(w.a[2]);
                    const char c2 = comp(w.a[2], std::string(1, ch))[0];
                    auto h2 = trace1(b2, c2, *jw, depth + 1, false);
                    if (!h2.empty()) {
                        for (int bi = 0; bi < 2; bi++) {
                            if (starts(w.a[size_t(bi)], "-") || !in_HR(base(w.a[size_t(bi)]))) continue;
                            const char cd = comp(w.a[size_t(bi)], std::string(1, ch))[0];
                            const auto jd = writer(O, base(w.a[size_t(bi)]), std::string(1, cd), *jw);
                            if (!jd || *jd < 0) continue;
                            const Op &ad = O[size_t(*jd)];
                            if (ad.op != "ADD" || ad.a.size() != 2) continue;
                            std::string m1a;
                            if (starts(ad.a[1], "-") && base(ad.a[1].substr(1)) == b2 && !starts(ad.a[0], "-")) m1a = ad.a[0];
                            else if (starts(ad.a[0], "-") && base(ad.a[0].substr(1)) == b2 && !starts(ad.a[1], "-")) m1a = ad.a[1];
                            if (!m1a.empty() && in_HR(base(m1a))) {
                                auto h1 = trace1(base(m1a), comp(m1a, std::string(1, cd))[0], *jd, depth + 1, false);
                                if (!h1.empty()) {
                                    h1.insert(h1.end(), h2.begin(), h2.end());
                                    return h1;
                                }
                            }
                        }
                    }
                }
            }
            return {};
        };
        auto emit_hits = [&](const std::vector<Hit1> &hits) {
            for (const Hit1 &h : hits) {
                if (h.layer <= 0 || h.layer > 2) continue;
                auto it = std::find_if(out.begin(), out.end(), [&](const ColourSpecMask &x) { return x.layer == h.layer; });
                if (it != out.end()) {
                    if (!g_u2 && it->c1 != h.ch && it->c2 != h.ch && it->c3 != h.ch) {
                        if (!it->c2) it->c2 = h.ch;
                        else if (!it->c3) it->c3 = h.ch;
                    }
                    continue;
                }
                ColourSpecMask m;
                m.layer = h.layer;
                m.c1 = h.ch;
                m.c2 = 0;
                m.c3 = 0;
                if (um)
                    if (auto ui = um->find(h.unit); ui != um->end() && ui->second < nref.size()) {
                        const auto &r = nref[ui->second];
                        m.full = r.full;
                        m.gamma = ((r.fl[2] >> 20) >> xyzw(h.ch)) & 1;
                    }
                out.push_back(m);
            }
        };
        for (int k = int(O.size()) - 1; k >= 0; k--) {
            const Op &o = O[size_t(k)];
            if (!o.ok || o.op == "MAX" || o.d == "H0.w") continue;
            if (base(o.d) != "H0" || o.d.find('.') == std::string::npos || dot1(o.d) != "xyz") continue;
            if (o.op == "MAD" && o.a.size() == 3) {
                for (int at = 0; at < 2; at++) {
                    const std::string &op = o.a[size_t(at)];
                    if (starts(op, "-") || op.find('.') == std::string::npos) continue;
                    const std::string sw = dot1(op);
                    if (sw.size() != 4 || sw != std::string(4, sw[0])) continue;
                    emit_hits(trace1(base(op), sw[0], k, 0, false));
                }
                // U3: pre-multiplied specular operand added into diffuse (MAD H0.xyz, diffL, diff, spec),
                // where spec was masked one op earlier by lerp(1, c1.ch, blend) or MUL spec, spec, mask.cccc
                if (!g_u2 && out.empty() && !starts(o.a[2], "-") && in_HR(base(o.a[2]))) {
                    const auto js = writer(O, base(o.a[2]), "x", k);
                    if (js && *js >= 0) {
                        const Op &s = O[size_t(*js)];
                        if (s.op == "MAD" && s.a.size() == 3 && !starts(s.a[2], "-") && base(s.a[2]) == base(o.a[2])) {
                            for (int at = 0; at < 2; at++) {
                                const std::string &op = s.a[size_t(at)], &other = s.a[size_t(1 - at)];
                                if (starts(op, "-") || op.find('.') == std::string::npos || starts(other, "-") || base(other) != base(s.a[2])) continue;
                                const std::string sw = dot1(op);
                                if (sw.size() != 4 || sw != std::string(4, sw[0])) continue;
                                emit_hits(trace1(base(op), sw[0], *js, 0, true));
                            }
                        } else if (s.op == "MUL" && s.a.size() == 2) {
                            for (int at = 0; at < 2; at++) {
                                const std::string &op = s.a[size_t(at)];
                                if (starts(op, "-") || op.find('.') == std::string::npos) continue;
                                const std::string sw = dot1(op);
                                if (sw.size() != 4 || sw != std::string(4, sw[0])) continue;
                                emit_hits(trace1(base(op), sw[0], *js, 0, false));
                            }
                        }
                    }
                }
            }
            break;
        }
    }
    return out;
}

std::vector<DetailOnColour> detail_on_colour(Ps3Programs &P, const std::string &name) {
    std::vector<DetailOnColour> out;
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return out;
    const auto &[L, nref] = e->second;
    std::optional<std::map<int, size_t>> um;
    try {
        um = unit_map(nref, L);
    } catch (const std::exception &) {
    }
    if (!um) return out;
    std::vector<Op> O;
    for (const std::string &l : L) O.push_back(parse_op(l));
    auto ref_of = [&](const Op &o) -> const Ps3Programs::Ref_ * {
        const auto u = tex_unit(o.l);
        if (!u || *u >= 12) return nullptr;
        const auto ui = um->find(*u);
        return ui != um->end() && ui->second < nref.size() ? &nref[ui->second] : nullptr;
    };
    auto is_detail = [](const std::string &s) { return s.find("-detail") != std::string::npos && s.find("-detail-normal") == std::string::npos; };
    try {
        for (size_t k = 0; k < O.size(); k++) {
            const Op &t = O[k];
            // a one-channel read of a '-detail' map
            if (!t.ok || !starts(t.op, "TEX") || t.d.find('.') == std::string::npos || dot1(t.d).size() != 1) continue;
            const Ps3Programs::Ref_ *dr = ref_of(t);
            if (!dr || !is_detail(dr->shrt)) continue;
            const std::string reg = base(t.d), ch = dot1(t.d);
            // its first use: a factor of a MUL / MAD (the channel broadcast), still the value the read wrote
            for (size_t j = k + 1; j < O.size(); j++) {
                const Op &u = O[j];
                if (!u.ok) continue;
                int at = -1;
                for (int i = 0; i < int(std::min<size_t>(u.a.size(), 2)); i++)
                    if (base(u.a[size_t(i)]) == reg && u.a[size_t(i)].find('.') != std::string::npos && dot1(u.a[size_t(i)]) == std::string(4, ch[0])) at = i;
                if (at < 0) {
                    if (std::any_of(u.a.begin(), u.a.end(), [&](const std::string &x) {
                            if (base(x) != reg) return false;
                            if (!g_u2 && x.find('.') != std::string::npos && dot1(x).find(ch[0]) == std::string::npos) return false;
                            return true;
                        }))
                        break;   // used otherwise
                    continue;
                }
                if (!((u.op == "MUL" && u.a.size() == 2) || (u.op == "MAD" && u.a.size() == 3))) break;
                const auto w = writer(O, reg, ch, int(j));
                if (!w || *w != int(k)) break;
                // the other factor, back through plain copies and scalings only (either factor of a MUL), to a
                // three-channel colour-map read
                std::function<const Ps3Programs::Ref_ *(const std::string &, int, int)> trace = [&](const std::string &x, int before, int depth) -> const Ps3Programs::Ref_ * {
                    if (depth > 8 || x.empty() || starts(x, "-") || starts(x, "{") || !in_HR(base(x))) return nullptr;
                    const auto wx = writer(O, base(x), scal(x), before);
                    if (!wx || *wx < 0) return nullptr;
                    const Op &s = O[size_t(*wx)];
                    if (starts(s.op, "TEX")) return s.d.find('.') != std::string::npos && dot1(s.d) == "xyz" ? ref_of(s) : nullptr;
                    if (s.op == "MOV" && s.a.size() == 1) return trace(s.a[0], *wx, depth + 1);
                    if (s.op != "MUL" || s.a.size() != 2) return nullptr;
                    const Ps3Programs::Ref_ *r = trace(s.a[0], *wx, depth + 1);
                    return r ? r : trace(s.a[1], *wx, depth + 1);
                };
                const Ps3Programs::Ref_ *cr = trace(u.a[size_t(1 - at)], int(j), 0);
                const bool colour = cr && !is_detail(cr->shrt) && std::regex_search(cr->shrt, std::regex("color"));
                // (a plain MUL whose other factor is no single colour read, e.g. the blend of two layers: colour stays '')
                if (colour || (!cr && u.op == "MUL")) {
                    DetailOnColour d;
                    d.detail = dr->full;
                    d.chan = ch[0];
                    d.gamma = ((dr->fl[2] >> 20) >> xyzw(ch[0])) & 1;
                    if (colour) d.colour = cr->full;
                    out.push_back(d);
                }
                break;
            }
        }
    } catch (const std::exception &) {
    }
    return out;
}

namespace {
// the mean over the top mip of the product of channels in 'chans' ('x', 'xy', 'yz', 'xyz', ...) of a PS3 colour texture
double texture_mean_chans(const Pak &p, const std::string &full, const std::string &chans, bool gamma) {
    if (chans.empty()) return std::nan("");
    const std::string shrt = second_last(full);
    for (const PakTexture &t : p.textures()) {
        if (t.path.find("/" + shrt + "/") == std::string::npos) continue;
        const auto f = tc::ps3_format(t);
        if (!f || !f->compressed || t.type == 2) return std::nan("");
        Bytes raw = p.vram_bytes(t.vramOffset, t.vramSize);
        raw.resize(std::min<size_t>(raw.size(), tc::ps3_linear_size(t.width, t.height, 1, f->bpb)));
        const tc::Img img = tc::decode(raw, t.width, t.height, f->kind);
        std::vector<int> idxs;
        for (char c : chans) idxs.push_back(xyzw(c));
        std::vector<double> v(size_t(t.width) * t.height);
        for (size_t i = 0; i < v.size(); i++) {
            double prod = 1.0;
            for (int ci : idxs) {
                double x = double(img.px[i * 4 + size_t(ci)]) / 255.0;
                if (gamma) x = srgb2lin(x);
                prod *= x;
            }
            v[i] = prod;
        }
        return v.empty() ? std::nan("") : pairwise(v.data(), v.size()) / double(v.size());
    }
    return std::nan("");
}
double lin2srgb(double u) {
    if (u <= 0.0) return 0.0;
    if (u >= 1.0) return 1.0;
    return u <= 0.0031308 ? u * 12.92 : 1.055 * std::pow(u, 1.0 / 2.4) - 0.055;
}
}  // namespace

double colour_mask_mean(const Pak &p, const std::string &full, char c1, char c2, bool gamma) {
    return texture_mean_chans(p, full, std::string(1, c1) + std::string(1, c2), gamma);
}

double colour_mask_mean_channels(const Pak &p, const std::string &full, const std::string &chans, bool gamma) {
    return texture_mean_chans(p, full, chans, gamma);
}

double channel_mean(const Pak &p, const std::string &full, char c, bool gamma) {
    return texture_mean_chans(p, full, std::string(1, c), gamma);
}

int vertex_overlay_layer(Ps3Programs &P, const std::string &name) {
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return 0;
    const auto &[L, nref] = e->second;
    std::vector<Op> O;
    for (const std::string &l : L) O.push_back(parse_op(l));
    std::set<int> cu;
    for (const Op &o : O)
        if (starts(o.op, "TEX") && !o.d.empty() && o.d.find('.') != std::string::npos && dot1(o.d) == "xyz")
            if (auto u = tex_unit(o.l); u && *u < 12) cu.insert(*u);
    if (cu.size() < 3) return 0;
    auto is_col0_y = [&](const std::string &op, int before) {
        if (starts(op, "-") || op.find('.') == std::string::npos) return false;
        const std::string sw = dot1(op);
        if (sw.size() != 4 || sw.find_first_not_of(sw[0]) != std::string::npos) return false;
        if (base(op) == "f[COL0]") return sw[0] == 'y';
        const auto j = writer(O, base(op), std::string(1, sw[0]), before);
        if (!j || *j < 0) return false;
        const Op &m = O[size_t(*j)];
        if (m.op != "MOV" || m.a.size() != 1 || base(m.a[0]) != "f[COL0]") return false;
        const std::string msw = m.a[0].find('.') == std::string::npos ? "xyzw" : dot1(m.a[0]);
        const int lane = xyzw(sw[0]);
        return lane < int(msw.size()) && msw[size_t(lane)] == 'y';
    };
    for (size_t k = 0; k < O.size(); k++) {
        const Op &o = O[k];
        if (o.op != "MAD" || o.a.size() != 3 || o.d.find('.') == std::string::npos || dot1(o.d) != "xyz") continue;
        const std::string &bop = o.a[2];
        if (starts(bop, "-") || !in_HR(base(bop))) continue;
        const auto jb = writer(O, base(bop), "x", int(k));
        if (!jb || *jb < 0) continue;
        const Op &tb = O[size_t(*jb)];
        const auto ub = tex_unit(tb.l);
        if (!starts(tb.op, "TEX") || !ub || !cu.count(*ub)) continue;
        for (int at = 0; at < 2; at++) {
            if (!is_col0_y(o.a[size_t(at)], int(k))) continue;
            const std::string &dop = o.a[size_t(1 - at)];
            if (starts(dop, "-") || !in_HR(base(dop))) continue;
            const auto jd = writer(O, base(dop), "x", int(k));
            if (!jd || *jd < 0) continue;
            const Op &ad = O[size_t(*jd)];
            if (ad.op != "ADD" || ad.a.size() != 2) continue;
            std::string ov;
            if (starts(ad.a[0], "-") && base(ad.a[0].substr(1)) == base(bop) && !starts(ad.a[1], "-")) ov = ad.a[1];
            else if (starts(ad.a[1], "-") && base(ad.a[1].substr(1)) == base(bop) && !starts(ad.a[0], "-")) ov = ad.a[0];
            else continue;
            const auto jo = writer(O, base(ov), "x", *jd);
            if (!jo || *jo < 0) continue;
            const Op &to = O[size_t(*jo)];
            const auto uo = tex_unit(to.l);
            if (!starts(to.op, "TEX") || !uo || !cu.count(*uo) || *uo == *ub) continue;
            const int layer = int(std::distance(cu.begin(), cu.find(*ub))) + 1;
            if (layer == 1 || layer == 2) return layer;
        }
    }
    return 0;
}

std::vector<AlphaOverlay> alpha_overlays(Ps3Programs &P, const std::string &name) {
    std::vector<AlphaOverlay> out;
    if (g_u2) return out;
    if (!P.table) build_table(P);
    const auto e = P.table->find(name);
    const auto ui = P.units->find(name);
    if (e == P.table->end() || ui == P.units->end()) return out;
    const auto &[L, nref] = e->second;
    std::vector<Op> O;
    for (const std::string &l : L) O.push_back(parse_op(l));
    auto unit_of = [&](const Op &o) {   // the material texture unit a TEX reads, else -1
        const auto u = starts(o.op, "TEX") ? tex_unit(o.l) : std::nullopt;
        return u && *u < 12 ? *u : -1;
    };
    auto three = [](const Op &o) { return o.d.find('.') != std::string::npos && dot1(o.d).size() == 3; };
    auto splat = [](const std::string &x) { return x.find('.') != std::string::npos ? dot1(x) : std::string(); };
    std::set<int> cols;   // the colour maps of the layers (three-channel reads), in unit order
    for (const Op &o : O)
        if (unit_of(o) >= 0 && three(o)) cols.insert(unit_of(o));
    std::set<int> laid;   // the units of the overlays found so far
    // the colour maps and overlays a value is made of
    std::function<void(const std::string &, int, int, std::set<int> &)> made_of = [&](const std::string &x, int before, int depth, std::set<int> &units) {
        if (depth > 10 || base(x).empty() || !in_HR(base(x))) return;
        const auto w = writer(O, base(x), "x", before);
        if (!w || *w < 0) return;
        const Op &o = O[size_t(*w)];
        if (starts(o.op, "TEX")) {
            if (cols.count(unit_of(o)) || laid.count(unit_of(o))) units.insert(unit_of(o));
            return;
        }
        for (const std::string &a : o.a) made_of(a, *w, depth + 1, units);
    };
    // the alpha x (a '.wwww' operand at line `at`) of the read at line k: 1 the alpha itself, 2 times the vertex colour, 0 no
    auto alpha_of = [&](const std::string &x, int at, int k) {
        if (splat(x) != "wwww" || starts(x, "-")) return 0;
        const auto w = writer(O, base(x), "w", at);
        if (w && *w == k) return 1;
        if (!w || *w < 0 || O[size_t(*w)].op != "MUL" || O[size_t(*w)].a.size() != 2) return 0;
        const Op &m = O[size_t(*w)];
        for (size_t f = 0; f < 2; f++) {
            const auto a = in_HR(base(m.a[f])) && comp(m.a[f], "w") == "w" ? writer(O, base(m.a[f]), "w", *w) : std::nullopt;
            if (!a || *a != k) continue;
            const std::string v = base(m.a[1 - f]);
            const auto c = in_HR(v) ? writer(O, v, scal(m.a[1 - f]), *w) : std::nullopt;
            if (starts(m.a[1 - f], "f[COL0]") || (c && *c >= 0 && !O[size_t(*c)].a.empty() && starts(O[size_t(*c)].a[0], "f[COL0]"))) return 2;
        }
        return 0;
    };
    for (size_t j = 0; j < O.size(); j++) {   // overlay - below
        const Op &s = O[j];
        if (s.op != "ADD" || s.a.size() != 2 || !three(s)) continue;
        for (size_t at = 0; at < 2; at++) {
            if (!in_HR(base(s.a[at])) || starts(s.a[at], "-") || !starts(s.a[1 - at], "-")) continue;
            const auto k = writer(O, base(s.a[at]), "x", int(j));
            if (!k || *k < 0) continue;
            const Op &t = O[size_t(*k)];   // the overlay: colour and alpha in one read with the second UV set
            const auto ri = ui->second.find(unit_of(t));
            if (unit_of(t) < 0 || t.d.find('.') != std::string::npos || !starts(t.a[0], "f[TEX0].zw") || ri == ui->second.end() || ri->second >= nref.size()) continue;
            int how = 0;   // ... times the overlay's alpha
            for (size_t i = j + 1; i < O.size() && !how; i++) {
                const Op &m = O[i];
                if ((m.op != "MAD" && m.op != "MUL") || m.a.size() < 2) continue;
                for (size_t f = 0; f < 2 && !how; f++)
                    if (const auto w = base(m.a[f]) == base(s.d) && !starts(m.a[f], "-") ? writer(O, base(s.d), dot1(s.d).substr(0, 1), int(i)) : std::nullopt; w && *w == int(j))
                        how = alpha_of(m.a[1 - f], int(i), *k);
            }
            if (!how) continue;
            std::set<int> under;
            made_of(s.a[1 - at], int(j), 0, under);
            if (under.empty()) continue;
            const bool one = under.size() == 1 && cols.count(*under.begin());
            out.push_back({one ? 1 + int(std::distance(cols.begin(), cols.find(*under.begin()))) : 3, how == 2, nref[ri->second].full});
            laid.insert(unit_of(t));
        }
    }
    return out;
}

VertexTint vertex_tint(Ps3Programs &P, const std::string &name) {
    VertexTint out;
    if (!P.table) build_table(P);
    auto e = P.table->find(name);
    if (e == P.table->end()) return out;
    const auto &[L, nref] = e->second;
    std::vector<Op> O;
    for (const std::string &l : L) O.push_back(parse_op(l));
    std::set<int> cu;
    for (const Op &o : O)
        if (starts(o.op, "TEX") && !o.d.empty() && o.d.find('.') != std::string::npos && dot1(o.d) == "xyz")
            if (auto u = tex_unit(o.l); u && *u < 12) cu.insert(*u);
    if (cu.empty()) return out;
    const int u1 = *cu.begin();
    // look for MOV r.xyz, f[COL0] feeding a colour-1 multiply (possibly through g_colorTint1 * g_colorBrightness1)
    bool found = false;
    for (size_t k = 0; k < O.size() && !found; k++) {
        const Op &m = O[k];
        if (m.op != "MOV" || m.a.size() != 1 || m.a[0] != "f[COL0]" || m.d.find('.') == std::string::npos || dot1(m.d) != "xyz") continue;
        std::set<std::string> tainted = {base(m.d)};
        for (size_t j = k + 1; j < O.size(); j++) {
            const Op &o = O[j];
            if ((o.op == "MUL" && o.a.size() == 2) || (o.op == "MAD" && o.a.size() == 3)) {
                if (o.d.find('.') != std::string::npos && dot1(o.d) == "xyz") {
                    for (int at = 0; at < 2; at++) {
                        if (starts(o.a[size_t(at)], "-") || !tainted.count(base(o.a[size_t(at)]))) continue;
                        const std::string &other = o.a[size_t(1 - at)];
                        if (!starts(other, "-") && in_HR(base(other))) {
                            const auto jt = writer(O, base(other), "x", int(j));
                            if (jt && *jt >= 0 && starts(O[size_t(*jt)].op, "TEX")) {
                                if (auto u = tex_unit(O[size_t(*jt)].l); u && *u == u1) {
                                    found = true;
                                    break;
                                }
                            }
                        }
                        if (o.op == "MUL") tainted.insert(base(o.d));
                    }
                    if (found) break;
                }
            }
        }
    }
    if (!found) return out;
    out.layer = 1;
    // check whether the main-pass vertex program gamma-decodes v[4].rgb (3+ LG2 of v[4]: pow(vcol, 2.2))
    if (!P.vctint_gamma) {
        P.vctint_gamma.emplace();
        const Pak &p = P.p;
        const auto mts = p.items_of("MATERIAL_TABLE_1");
        if (!mts.empty()) {
            const uint32_t pg = mts[0].page;
            const uint64_t b = mts[0].data_off();
            const uint32_t nmat = p.pu32(pg, b + 0xc);
            const ORef ma = bg::res(p, pg, b + 0x20), sr = bg::res(p, pg, b + 0x1c);
            for (uint32_t i = 0; i < nmat && ma && sr; i++) {
                try {
                    const Ref m = bg::need(p, ma->first, ma->second + 4 * i);
                    const Ref nmr = bg::need(p, m.first, m.second);
                    const std::string nm = p.pstr(nmr.first, nmr.second);
                    const ORef pl = bg::res(p, m.first, m.second + 0x10);
                    std::optional<Ref> node;
                    for (uint32_t k = 0; pl && k < 8 && !node; k++) {
                        const ORef ps = bg::res(p, pl->first, pl->second + 4 * k);
                        if (!ps || p.pu32(ps->first, ps->second) != 0) continue;
                        if (const ORef nd = bg::res(p, ps->first, ps->second + 0x10)) node = *nd;
                    }
                    if (!node) continue;
                    const uint32_t pid = bg::be16(p, p.pbase(node->first) + node->second);
                    const ORef vp = bg::res(p, sr->first, sr->second + 0x10ull * pid + 8);
                    if (!vp) continue;
                    const uint64_t V = p.pbase(vp->first) + vp->second;
                    if (V + 0x20 > p.d.size()) continue;
                    const uint32_t ninst = be32(p.d, V) >> 16, coff = be32(p.d, V + 16);
                    int lg2_v4 = 0;
                    for (uint32_t ni = 0; ni < ninst + 4; ni++) {
                        const uint64_t a = V + coff + 16ull * ni;
                        if (a + 16 > p.d.size()) break;
                        const uint32_t d1 = be32(p.d, a + 4), d2 = be32(p.d, a + 8), d3 = be32(p.d, a + 12);
                        const uint32_t sop = (d1 >> 27) & 0x1f, vin = (d1 >> 8) & 0xf, s2 = ((d2 & 0x3f) << 11) | (d3 >> 21);
                        if (sop == 13 && (s2 & 3) == 2 && vin == 4) lg2_v4++;
                        if (d3 & 1) break;
                    }
                    if (lg2_v4 >= 3) P.vctint_gamma->insert(nm);
                } catch (const std::exception &) {
                }
            }
        }
    }
    out.gamma = P.vctint_gamma->count(name) != 0;
    return out;
}

std::vector<LayerTint> own_tints(const bg::Params &p3, int layers) {
    std::vector<LayerTint> out;
    for (int d = 1; d <= layers; d++) {
        LayerTint t;
        t.layer = d;
        const std::vector<double> *c = bg::param(p3, "g_colorTint" + std::to_string(d)), *b = bg::param(p3, "g_colorBrightness" + std::to_string(d));
        bool white = true;
        for (size_t i = 0; i < 3; i++) {
            t.rgb[i] = (c && c->size() > i ? (*c)[i] : 1.0) * (b && !b->empty() ? (*b)[0] : 1.0);
            white = white && std::fabs(t.rgb[i] - 1.0) <= 0.02;
        }
        if (!white) out.push_back(t);
    }
    return out;
}

tc::Img ps3_picture(const Pak &p, const PakTexture &x) {
    const auto f = tc::ps3_format(x);
    if (!f || (f->kind != "DXT1" && f->kind != "DXT5" && f->kind != "DXT3") || x.type == 2) return tc::Img();
    Bytes raw = p.vram_bytes(x.vramOffset, x.vramSize);
    raw.resize(std::min<size_t>(raw.size(), tc::ps3_linear_size(x.width, x.height, 1, f->bpb)));
    tc::Img img = tc::decode(raw, x.width, x.height, f->kind);
    const uint32_t rm = x.gcmRemapCtl & 0xffff;
    for (size_t i = 0; rm != 0xaae4 && i < size_t(x.width) * x.height; i++) {
        uint8_t *px = &img.px[i * 4];
        const uint8_t argb[4] = {px[3], px[0], px[1], px[2]};
        tc::gcm_remap(argb, rm, px);
    }
    return img;
}

std::array<double, 3> mean_linear(const tc::Img &img, const tc::Img &cut) {
    std::array<double, 256> linear;
    for (size_t v = 0; v < 256; v++) linear[v] = srgb2lin(double(v) / 255.0);
    std::array<double, 3> sum{};
    double drawn = 0;
    for (size_t y = 0; !img.px.empty() && y < img.h; y++)
        for (size_t x = 0; x < img.w; x++) {
            const double weight = cut.px[(y * cut.h / img.h * cut.w + x * cut.w / img.w) * 4 + 1];
            drawn += weight;
            for (size_t c = 0; c < 3; c++) sum[c] += weight * linear[img.px[(y * img.w + x) * 4 + c]];
        }
    for (double &s : sum) s = drawn > 0 ? s / drawn : 0;
    return sum;
}

std::optional<std::tuple<Bytes, uint32_t, uint32_t, uint32_t>> tint_texels(const Pak &p, const PakTexture &t, double mR, double mG, double mB, bool alpha, bool &bc3, const PakTexture *mask) {
    const tc::Img img = ps3_picture(p, t);
    if (img.px.empty() || !mask) return tint_picture(img, {mR, mG, mB}, {0, 0, 0}, alpha, bc3);
    const tc::Img m = ps3_picture(p, *mask);
    if (m.px.empty()) return std::nullopt;
    return tint_picture(img, {mR, mG, mB}, {0, 0, 0}, alpha, bc3, &m);
}

std::optional<std::tuple<Bytes, uint32_t, uint32_t, uint32_t>> tint_picture(const tc::Img &img, const std::array<double, 3> &mult, const std::array<double, 3> &add, bool alpha, bool &bc3,
                                                                            const tc::Img *mask) {
    if (img.px.empty()) return std::nullopt;
    const uint32_t w = img.w, h = img.h;
    // (four values per texel: the tinted linear colour and the alpha as it is)
    std::vector<double> lv(size_t(w) * h * 4);
    bc3 = false;
    for (size_t i = 0; i < size_t(w) * h; i++) {
        for (int c = 0; c < 3; c++)
            lv[i * 4 + c] = std::min(std::max(srgb2lin(double(img.px[i * 4 + c]) / 255.0) * mult[size_t(c)] + add[size_t(c)], 0.0), 1.0);
        lv[i * 4 + 3] = img.px[i * 4 + 3] / 255.0;
        bc3 = bc3 || (alpha && img.px[i * 4 + 3] != 255);
    }
    if (mask) {   // (read linear)
        const tc::Img &mi = *mask;
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                const double g = mi.px[(size_t(uint64_t(y) * mi.h / h) * mi.w + size_t(uint64_t(x) * mi.w / w)) * 4 + 1] / 255.0;
                for (int c = 0; c < 3; c++) lv[(size_t(y) * w + x) * 4 + c] *= g;
            }
    }
    Bytes all;
    uint32_t lw = w, lh = h, n = 0;
    while (true) {
        tc::Img cur;
        cur.w = lw;
        cur.h = lh;
        cur.px.resize(size_t(lw) * lh * 4);
        for (size_t i = 0; i < size_t(lw) * lh; i++) {
            for (int c = 0; c < 3; c++) cur.px[i * 4 + c] = uint8_t(std::min(std::max(std::nearbyint(lin2srgb(lv[i * 4 + c]) * 255.0), 0.0), 255.0));
            cur.px[i * 4 + 3] = bc3 ? uint8_t(std::nearbyint(lv[i * 4 + 3] * 255.0)) : 255;
        }
        const Bytes b = bc3 ? tc::encode_bc3(cur) : tc::encode_bc1(cur);
        all.insert(all.end(), b.begin(), b.end());
        n++;
        if (lh == 1 && lw == 1) break;
        const uint32_t nw = std::max(1u, lw / 2), nh = std::max(1u, lh / 2);
        std::vector<double> d(size_t(nw) * nh * 4);
        for (uint32_t y = 0; y < nh; y++)
            for (uint32_t x = 0; x < nw; x++)
                for (int c = 0; c < 4; c++) {
                    auto px = [&](uint32_t dx, uint32_t dy) { return lv[(size_t(std::min(2 * y + dy, lh - 1)) * lw + std::min(2 * x + dx, lw - 1)) * 4 + c]; };
                    d[(size_t(y) * nw + x) * 4 + c] = (px(0, 0) + px(1, 0) + px(0, 1) + px(1, 1)) / 4.0;
                }
        lv.swap(d);
        lw = nw;
        lh = nh;
    }
    return std::make_tuple(tc::ps3_to_ps4_texels(all, w, h, n, bc3 ? 16 : 8), w, h, n);
}

namespace {

std::optional<std::pair<int, char>> trace_scalar_tex(const std::vector<Op> &O, const std::string &arg, const std::string &wc, int before, int depth, bool strict_alpha) {
    if (depth <= 0 || arg.empty()) return std::nullopt;
    const std::string reg = base(arg);
    if (reg.empty() || !in_HR(reg)) return std::nullopt;
    const std::string c = comp(arg, wc);
    const auto wi = writer(O, reg, c, before);
    if (!wi || *wi < 0) return std::nullopt;
    const Op &w = O[size_t(*wi)];
    if (starts(w.op, "TEX")) {
        const auto u = tex_unit(w.l);
        if (!u || *u >= 12) return std::nullopt;
        if (strict_alpha) {
            const std::string dm = w.d.find('.') != std::string::npos ? dot1(w.d) : std::string();
            const bool single = dm.size() == 1;
            const bool rgba_a = (dm.empty() || dm == "xyzw") && c == "w";
            if (!single && !rgba_a) return std::nullopt;
        }
        return std::make_pair(*u, c[0]);
    }
    if (starts(w.op, "MOV") || starts(w.op, "MUL") || starts(w.op, "ADD") || starts(w.op, "MAD")) {
        const std::string dm = w.d.find('.') != std::string::npos ? dot1(w.d) : std::string();
        if (dm.empty() || dm == "xyz") return std::nullopt;
        for (const std::string &a : w.a)
            if (auto r = trace_scalar_tex(O, a, c, *wi, depth - 1, strict_alpha)) return r;
    }
    return std::nullopt;
}

}  // namespace

std::optional<MaskTex> incand_mask(Ps3Programs &P, const std::string &name) {
    if (g_u2) return std::nullopt;
    if (!P.table) build_table(P);
    if (!P.units) return std::nullopt;
    const auto e = P.table->find(name);
    const auto ui = P.units->find(name);
    if (e == P.table->end() || ui == P.units->end()) return std::nullopt;
    const auto &[L, nref] = e->second;
    const auto &um = ui->second;
    std::vector<Op> O;
    O.reserve(L.size());
    for (const std::string &l : L) O.push_back(parse_op(l));
    // Trace backwards from the final H0.xyz output (unwrapping MAX/MOV and at most one trailing fog lerp) so we only
    // match a final incandescence lerp(lit, incand, mask) and never a mid-shader diffuse layer blend.
    std::string cur = "H0";
    int before = int(O.size());
    for (int hop = 0; hop < 4; hop++) {
        const auto wi = writer(O, cur, "x", before);
        if (!wi || *wi < 0) break;
        const int i = *wi;
        const Op &o = O[size_t(i)];
        if (!o.ok) break;
        if ((o.op == "MAX" || o.op == "MOV" || o.op == "MOV_SAT") && !o.a.empty() && in_HR(base(o.a[0]))) {
            cur = base(o.a[0]);
            before = i;
            continue;
        }
        if (o.op != "MAD" || o.a.size() != 3 || o.d.find('.') == std::string::npos || dot1(o.d) != "xyz") break;
        for (int fi = 0; fi < 2; fi++) {
            const std::string &fop = o.a[size_t(fi)], &dop = o.a[size_t(1 - fi)], &lop = o.a[2];
            if (starts(fop, "-") || fop.find('.') == std::string::npos) continue;
            const std::string fb = base(fop), db = base(dop), lb = base(lop);
            if (fb.empty() || db.empty() || lb.empty() || !in_HR(fb) || !in_HR(db) || !in_HR(lb)) continue;
            const std::string sw = dot1(fop);
            if (sw.size() != 4 || sw != std::string(4, sw[0])) continue;
            const auto dw = writer(O, db, "x", i);
            if (!dw || *dw < 0) continue;
            const Op &d = O[size_t(*dw)];
            if (d.op == "MAD" && d.a.size() == 3 && starts(d.a[2], "-") && base(d.a[2]) == lb) {
                if (const auto r = trace_scalar_tex(O, fop, "x", i, 6, false)) {
                    const auto it = um.find(r->first);
                    if (it != um.end() && it->second < nref.size()) {
                        const auto &rf = nref[it->second];
                        const bool gam = (((rf.fl[2] >> 20) >> xyzw(r->second)) & 1) != 0;
                        return MaskTex{rf.full, r->second, gam, r->first};
                    }
                }
            }
        }
        // If this final MAD is a fog lerp MAD out.xyz, fog_f, (fog_col - lit), lit, step into lit and keep checking
        const std::string lb = base(o.a[2]);
        if (!lb.empty() && in_HR(lb)) {
            cur = lb;
            before = i;
            continue;
        }
        break;
    }
    return std::nullopt;
}

std::optional<MaskTex> trans_map(Ps3Programs &P, const std::string &name) {
    if (g_u2) return std::nullopt;
    if (!P.table) build_table(P);
    if (!P.units) return std::nullopt;
    const auto e = P.table->find(name);
    const auto ui = P.units->find(name);
    if (e == P.table->end() || ui == P.units->end()) return std::nullopt;
    const auto &[L, nref] = e->second;
    const auto &um = ui->second;
    std::vector<Op> O;
    O.reserve(L.size());
    for (const std::string &l : L) O.push_back(parse_op(l));
    for (int i = int(O.size()) - 1; i >= 0; i--) {
        const Op &o = O[size_t(i)];
        if (!o.ok || base(o.d) != "H0") continue;
        const std::string dm = o.d.find('.') != std::string::npos ? dot1(o.d) : std::string();
        if (!dm.empty() && dm.find('w') == std::string::npos) continue;
        std::optional<std::pair<int, char>> r;
        if (starts(o.op, "TEX")) {
            if (const auto u = tex_unit(o.l); u && *u < 12) r = std::make_pair(*u, 'w');
        } else {
            for (const std::string &a : o.a)
                if ((r = trace_scalar_tex(O, a, "w", i, 8, true))) break;
        }
        if (r) {
            const auto it = um.find(r->first);
            if (it != um.end() && it->second < nref.size()) {
                const auto &rf = nref[it->second];
                const bool gam = (((rf.fl[2] >> 20) >> xyzw(r->second)) & 1) != 0;
                return MaskTex{rf.full, r->second, gam, r->first};
            }
        }
        return std::nullopt;
    }
    return std::nullopt;
}

bool spec_not_specular(Ps3Programs &P, const std::string &name) {
    if (g_u2) return false;
    if (!P.table) build_table(P);
    if (!P.units) return false;
    const auto e = P.table->find(name);
    const auto ui = P.units->find(name);
    if (e == P.table->end() || ui == P.units->end()) return false;
    const auto &nref = e->second.second;
    std::vector<size_t> spec_idx;
    for (size_t k = 0; k < nref.size(); k++) {
        std::string low = nref[k].shrt;
        for (char &c : low) c = char(std::tolower((unsigned char)c));
        if (low.find("-spec") != std::string::npos) spec_idx.push_back(k);
    }
    if (spec_idx.empty()) return false;
    std::vector<int> spec_units;
    for (const auto &[u, idx] : ui->second)
        if (std::find(spec_idx.begin(), spec_idx.end(), idx) != spec_idx.end()) spec_units.push_back(u);
    if (spec_units.empty()) return false;
    const auto im = incand_mask(P, name);
    const auto tm = trans_map(P, name);
    for (int u : spec_units)
        if ((!im || im->unit != u) && (!tm || tm->unit != u)) return false;
    return true;
}

int texture_gamma(Ps3Programs &P, const std::string &shrt) {
    if (!P.table) build_table(P);
    const std::string last = shrt.substr(shrt.rfind('/') == std::string::npos ? 0 : shrt.rfind('/') + 1);
    bool g = false, lin = false;
    for (const auto &[nm, t] : *P.table)
        for (const auto &r : t.second) {
            if (r.shrt != last) continue;
            if (((r.fl[2] >> 20) & 7) != 0) g = true;
            else lin = true;
        }
    return g && !lin ? 1 : lin && !g ? 0 : -1;
}

}  // namespace u3::fp
