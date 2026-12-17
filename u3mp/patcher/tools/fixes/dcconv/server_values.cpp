// dcconv/server_values.cpp: see server_values.hpp.
#include "server_values.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <utility>

namespace u3 {
namespace {

// the object starts of a module: symbol values, pointer targets, the end of the symbol table and of the data
std::set<uint64_t> object_starts(const Dc &m) {
    std::set<uint64_t> s;
    const uint64_t end = m.reloc && m.reloc <= m.d.size() ? m.reloc : m.d.size();
    for (const Sym &y : m.syms) s.insert(y.off);
    s.insert(0x18 + uint64_t(m.syms.size()) * (m.ps == 4 ? 12 : 16));
    for (uint64_t p : m.ptrs)
        if (p + uint64_t(m.ps) <= end)
            if (const uint64_t t = m.ptr(p); t && t < end) s.insert(t);
    s.insert(end);
    return s;
}

struct Side {
    const Dc &m;
    std::set<uint64_t> starts;
    uint64_t end;
    explicit Side(const Dc &d) : m(d), starts(object_starts(d)), end(*starts.rbegin()) {}
    uint64_t size(uint64_t o) const { return *starts.upper_bound(o) - o; }
    std::vector<uint64_t> pointers(uint64_t o, uint64_t n) const {   // pointer words in [o, o + n), as offsets from o
        std::vector<uint64_t> v;
        for (auto it = m.ptrs.lower_bound(o); it != m.ptrs.end() && *it < o + n; ++it) v.push_back(*it - o);
        return v;
    }
};

}  // namespace

ServerChanges server_changes(const Dc &base, const Dc &server) {
    ServerChanges c;
    const Side A(base), B(server);
    std::map<uint64_t, uint64_t> to_b, to_a;   // matched objects, both ways
    std::set<uint32_t> changed, reshaped;
    for (const auto &[sid, ts] : base.bysid) {
        const auto it = server.bysid.find(sid);
        if (it == server.bysid.end() || it->second.first != ts.first) {
            reshaped.insert(sid);
            continue;
        }
        std::set<uint64_t> seen;   // this symbol's objects (base side)
        std::vector<std::pair<uint64_t, uint64_t>> todo{{ts.second, it->second.second}};
        bool diff = false, shape = false;
        while (!todo.empty() && !shape) {
            const auto [a, b] = todo.back();
            todo.pop_back();
            if (!a || !b) {
                shape = a != b;
                continue;
            }
            if (a >= A.end || b >= B.end) {
                shape = true;
                continue;
            }
            if (!seen.insert(a).second) {
                shape = to_b.at(a) != b;
                continue;
            }
            const auto ma = to_b.find(a), mb = to_a.find(b);
            if ((ma != to_b.end() && ma->second != b) || (mb != to_a.end() && mb->second != a)) {
                shape = true;
                continue;
            }
            const uint64_t n = A.size(a);
            const std::vector<uint64_t> pa = A.pointers(a, n), pb = B.pointers(b, n);
            if (B.size(b) != n || pa != pb) {
                shape = true;
                continue;
            }
            const bool fresh = ma == to_b.end();
            to_b[a] = b, to_a[b] = a;
            size_t k = 0;
            for (uint64_t i = 0; i < n;) {
                if (k < pa.size() && pa[k] == i) {
                    todo.push_back({base.ptr(a + i), server.ptr(b + i)});
                    i += uint64_t(base.ps), k++;
                    continue;
                }
                if (base.d[a + i] != server.d[b + i]) {
                    diff = true;
                    if (fresh) c.bytes[a + i] = server.d[b + i];
                }
                i++;
            }
        }
        if (shape) reshaped.insert(sid);
        else if (diff) changed.insert(sid);
    }
    for (const auto &[sid, ts] : server.bysid)
        if (!base.bysid.count(sid)) reshaped.insert(sid);
    // a reshaped symbol's bytes stay out: its objects did not all line up
    if (!reshaped.empty()) {
        // the base objects of reshaped symbols that matched: their bytes are dropped
        std::set<uint64_t> drop;
        for (uint32_t sid : reshaped) {
            const auto t = base.bysid.find(sid);
            if (t == base.bysid.end()) continue;
            std::vector<uint64_t> todo{t->second.second};
            while (!todo.empty()) {
                const uint64_t a = todo.back();
                todo.pop_back();
                if (!a || a >= A.end || !to_b.count(a) || !drop.insert(a).second) continue;
                const uint64_t n = A.size(a);
                for (uint64_t p : A.pointers(a, n)) todo.push_back(base.ptr(a + p));
            }
        }
        for (uint64_t a : drop)
            for (auto it = c.bytes.lower_bound(a), e = c.bytes.lower_bound(a + A.size(a)); it != e;) it = c.bytes.erase(it);
    }
    c.changed.assign(changed.begin(), changed.end());
    c.reshaped.assign(reshaped.begin(), reshaped.end());
    return c;
}


namespace {

using Word = std::array<uint8_t, 4>;

// a run of data between two pointers of an object, cut into 4-byte words (the last one may be shorter)
struct Run {
    const uint8_t *d;
    uint64_t at, len;   // file offset and length
    size_t words() const { return size_t((len + 3) / 4); }
    size_t width(size_t k) const { return size_t(std::min<uint64_t>(4, len - 4 * k)); }
    Word word(size_t k) const {
        Word w{};
        std::copy_n(d + at + 4 * k, width(k), w.begin());
        return w;
    }
};

Word swap32(Word w) { return {w[3], w[2], w[1], w[0]}; }
Word swap16(Word w) { return {w[1], w[0], w[3], w[2]}; }

// the PS4 forms of a PS3 word: 32-bit value, two 16-bit values, raw bytes (a short last word: raw only)
std::vector<Word> forms(const Word &w, bool full) {
    std::vector<Word> f{w};
    if (full) f.push_back(swap32(w)), f.push_back(swap16(w));
    return f;
}

bool zero(const Word &w) { return w == Word{}; }

// The alignments of a PS3 run (u, with the server's words s) to a PC run (q). Returns, for each changed PS3 word, the
// PC run as every alignment through it would write it; nullopt when no alignment exists.
struct Aligned {
    std::vector<std::set<std::vector<Word>>> results;   // per changed word index (in order of `changed`)
};
std::optional<Aligned> align(const std::vector<Word> &u, const std::vector<bool> &ufull, const std::vector<Word> &s,
                             const std::vector<Word> &q, const std::vector<bool> &qfull, const std::vector<size_t> &changed, bool tail, uint64_t uat, uint64_t qat) {
    const size_t n = u.size(), m = q.size();
    if (n > m || (n + 1) * (m + 1) > 40'000'000) return std::nullopt;
    auto one = [&](size_t i, size_t j) {   // the forms of u[i] that are q[j]
        std::vector<int> k;
        if (ufull[i] != qfull[j] && !(ufull[i] == false && qfull[j])) return k;
        const std::vector<Word> f = forms(u[i], ufull[i] && qfull[j]);
        for (size_t x = 0; x < f.size(); x++)
            if (f[x] == q[j]) k.push_back(int(x));
        return k;
    };
    auto two = [&](size_t i, size_t j) {   // u[i], u[i + 1] as one 64-bit value at q[j], q[j + 1]
        // a 64-bit value is 8-aligned in both modules
        return (uat + 4 * i) % 8 == 0 && (qat + 4 * j) % 8 == 0 && ufull[i] && ufull[i + 1] && qfull[j] && qfull[j + 1] && q[j] == swap32(u[i + 1]) && q[j + 1] == swap32(u[i]);
    };
    std::vector<uint8_t> F((n + 1) * (m + 1), 0), B((n + 1) * (m + 1), 0);
    auto at = [&](std::vector<uint8_t> &v, size_t i, size_t j) -> uint8_t & { return v[i * (m + 1) + j]; };
    at(F, 0, 0) = 1;
    for (size_t i = 0; i <= n; i++)
        for (size_t j = 0; j <= m; j++) {
            if (!at(F, i, j)) continue;
            if (j < m && zero(q[j])) at(F, i, j + 1) = 1;
            if (i < n && j < m && !one(i, j).empty()) at(F, i + 1, j + 1) = 1;
            if (i + 1 < n && j + 1 < m && two(i, j)) at(F, i + 2, j + 2) = 1;
        }
    // tail: the PS3 run ends with the type header of the object after it ([type], on PS4 [0][type], or none), which
    // is that object's and may differ: its last word may stay unmatched, with the last PC word, or a zero and it
    std::vector<size_t> ends;   // PC words used when the last PS3 word stays unmatched
    if (tail && n)
        for (size_t d : {0, 1, 2})
            if (d <= m && (d < 2 || zero(q[m - 2]))) ends.push_back(m - d);
    bool any = at(F, n, m);
    for (size_t e : ends) any = any || at(F, n - 1, e);
    if (!any) return std::nullopt;
    at(B, n, m) = 1;
    for (size_t e : ends) at(B, n - 1, e) = 1;
    for (size_t i = n + 1; i-- > 0;)
        for (size_t j = m + 1; j-- > 0;) {
            uint8_t &b = at(B, i, j);
            if (j < m && zero(q[j]) && at(B, i, j + 1)) b = 1;
            if (i < n && j < m && at(B, i + 1, j + 1) && !one(i, j).empty()) b = 1;
            if (i + 1 < n && j + 1 < m && at(B, i + 2, j + 2) && two(i, j)) b = 1;
        }
    Aligned r;
    for (size_t i : changed) {
        std::set<std::vector<Word>> out;
        if (i + 1 == n)
            for (size_t e : ends)
                if (at(F, n - 1, e)) out.insert(q);   // left unmatched: not written
        for (size_t j = 0; j < m; j++) {
            if (at(F, i, j) && at(B, i + 1, j + 1))
                for (int x : one(i, j)) {
                    std::vector<Word> w = q;
                    w[j] = forms(s[i], ufull[i] && qfull[j])[size_t(x)];
                    out.insert(std::move(w));
                }
            if (i + 1 < n && j + 1 < m && at(F, i, j) && at(B, i + 2, j + 2) && two(i, j)) {
                std::vector<Word> w = q;
                w[j] = swap32(s[i + 1]), w[j + 1] = swap32(s[i]);
                out.insert(std::move(w));
            }
            if (i > 0 && j + 1 < m && at(F, i - 1, j) && at(B, i + 1, j + 2) && two(i - 1, j)) {
                std::vector<Word> w = q;
                w[j] = swap32(s[i]), w[j + 1] = swap32(s[i - 1]);
                out.insert(std::move(w));
            }
        }
        r.results.push_back(std::move(out));
    }
    return r;
}

}  // namespace

CarryReport carry_server_values(Bytes &pc_bytes, const Dc &base, const ServerChanges &c) {
    CarryReport rep;
    const Dc pc(pc_bytes, "PC net.bin");
    const Side A(base), P(pc);
    // the base with the server's bytes: the server's objects at the base's offsets
    Bytes sd = base.d;
    for (const auto &[o, v] : c.bytes) sd[o] = v;
    for (uint32_t sid : c.changed) {
        const auto tb = base.bysid.find(sid), tp = pc.bysid.find(sid);
        if (tb == base.bysid.end() || tp == pc.bysid.end()) {
            rep.why[sid] = "not in the PC file";
            rep.skipped.push_back(sid);
            continue;
        }
        std::set<uint64_t> need, placed;   // changed base bytes of this symbol, and those placed
        std::map<uint64_t, uint8_t> writes;
        bool already = false;
        std::string why;
        auto because = [&](const char *w, uint64_t o) {
            if (why.empty()) why = std::string(w) + " at base +" + hex8(uint32_t(o));
        };
        std::set<uint64_t> seen;
        std::vector<std::pair<uint64_t, uint64_t>> todo{{tb->second.second, tp->second.second}};
        // every changed word the symbol reaches in the base
        {
            std::set<uint64_t> s2;
            std::vector<uint64_t> t2{tb->second.second};
            while (!t2.empty()) {
                const uint64_t a = t2.back();
                t2.pop_back();
                if (!a || a >= A.end || !s2.insert(a).second) continue;
                const uint64_t n = A.size(a);
                for (auto it = c.bytes.lower_bound(a), e = c.bytes.lower_bound(a + n); it != e; ++it) need.insert(it->first);
                for (uint64_t p : A.pointers(a, n)) t2.push_back(base.ptr(a + p));
            }
        }
        while (!todo.empty()) {
            const auto [a, p] = todo.back();
            todo.pop_back();
            if (!a || !p || a >= A.end || p >= P.end || !seen.insert(a).second) continue;
            const uint64_t na = A.size(a), np = P.size(p);
            const std::vector<uint64_t> pa = A.pointers(a, na), pp = P.pointers(p, np);
            if (pa.size() != pp.size()) {
                because("another pointer count", a);
                continue;
            }
            for (size_t k = 0; k < pa.size(); k++) todo.push_back({base.ptr(a + pa[k]), pc.ptr(p + pp[k])});
            if (c.bytes.lower_bound(a) == c.bytes.lower_bound(a + na)) continue;
            // the runs between pointers
            for (size_t k = 0; k <= pa.size(); k++) {
                const uint64_t ra = k ? pa[k - 1] + 4 : 0, ea = k < pa.size() ? pa[k] : na;
                const uint64_t rp = k ? pp[k - 1] + 8 : 0, ep = k < pp.size() ? pp[k] : np;
                if (ea <= ra) continue;
                const auto lo = c.bytes.lower_bound(a + ra), hi = c.bytes.lower_bound(a + ea);
                if (lo == hi) continue;
                // another object follows, at a 4-aligned start (a type header is an aligned word)
                const bool tail = k == pa.size() && a + na < A.end && p + np < P.end && (a + na) % 4 == 0 && (a + ra) % 4 == 0;
                const Run ru{base.d.data(), a + ra, ea - ra}, rs{sd.data(), a + ra, ea - ra}, rq{pc.d.data(), p + rp, ep > rp ? ep - rp : 0};
                std::vector<Word> u, s, q;
                std::vector<bool> uf, qf;
                for (size_t w = 0; w < ru.words(); w++) u.push_back(ru.word(w)), s.push_back(rs.word(w)), uf.push_back(ru.width(w) == 4);
                for (size_t w = 0; w < rq.words(); w++) q.push_back(rq.word(w)), qf.push_back(rq.width(w) == 4);
                std::vector<size_t> ch;
                for (auto it = lo; it != hi; ++it)
                    if (const size_t w = size_t((it->first - (a + ra)) / 4); ch.empty() || ch.back() != w) ch.push_back(w);
                if (const auto al = align(u, uf, s, q, qf, ch, tail, a + ra, p + rp)) {
                    for (size_t x = 0; x < ch.size(); x++) {
                        if (al->results[x].size() != 1) {   // placed differently by different alignments
                            because("ambiguous", a + ra + 4 * ch[x]);
                            continue;
                        }
                        const std::vector<Word> &w = *al->results[x].begin();
                        if (w == q) already = true;   // the PC file has the server's value there
                        for (size_t j = 0; j < w.size(); j++)   // only the words this placement changes
                            if (w[j] != q[j])
                                for (size_t b = 0; b < rq.width(j); b++) writes[p + rp + 4 * j + b] = w[j][b];
                        for (uint64_t b = 0; b < ru.width(ch[x]); b++) placed.insert(a + ra + 4 * ch[x] + b);
                    }
                } else if (align(s, uf, s, q, qf, {}, tail, a + ra, p + rp)) {   // the PC run already is the server's
                    already = true;
                    for (size_t x : ch)
                        for (uint64_t b = 0; b < ru.width(x); b++) placed.insert(a + ra + 4 * x + b);
                } else
                    because("PC data differs from the base", a + ra);
            }
        }
        if (!std::includes(placed.begin(), placed.end(), need.begin(), need.end())) {
            if (why.empty()) why = "not reached";
            rep.why[sid] = why;
            rep.skipped.push_back(sid);
            continue;
        }
        size_t words = 0;
        std::set<uint64_t> touched;
        for (const auto &[o, v] : writes)
            if (pc_bytes[o] != v) pc_bytes[o] = v, touched.insert(o / 4);
        words = touched.size();
        rep.words += words;
        if (words) rep.carried.push_back(sid);
        else if (already) rep.already.push_back(sid);
    }
    return rep;
}

Bytes weapon_skin_tables(const Bytes &pc, const Dc &ps3) {
    // a row: skin id, weapon id, weapon class, two words, the two material names of the swap
    constexpr uint64_t ROW3 = 0x1c, ROW4 = 0x28;
    const Dc c(pc, "net.bin");
    DcEdit e(pc, "net.bin");
    std::map<std::string, uint64_t> text;
    auto name = [&](uint64_t to, uint64_t from) {
        const uint64_t p = ps3.ptr(from);
        if (!p) return;
        const std::string s = ps3.str_or_empty(p);
        auto it = text.find(s);
        if (it == text.end()) it = text.emplace(s, e.add_string(s)).first;
        e.putptr(to, it->second);
    };
    for (uint32_t table : {0xe77d8fbau, 0xa94f33c0u}) {
        const auto t3 = ps3.bysid.find(table), t4 = c.bysid.find(table);
        if (t3 == ps3.bysid.end() || t4 == c.bysid.end()) throw Stop("no weapon skin table");
        const uint64_t o3 = t3->second.second, o4 = t4->second.second, from = ps3.ptr(o3 + 4);
        const uint32_t n = ps3.u32(o3);
        const uint64_t to = e.alloc(n * ROW4);
        for (uint32_t i = 0; i < n; i++) {
            const uint64_t r3 = from + i * ROW3, r4 = to + i * ROW4;
            e.raw32(r4, ps3.u32(r3));
            e.raw32(r4 + 4, ps3.u32(r3 + 4));
            name(r4 + 8, r3 + 8);
            e.raw32(r4 + 0x10, ps3.u32(r3 + 0xc));
            e.raw32(r4 + 0x14, ps3.u32(r3 + 0x10));
            name(r4 + 0x18, r3 + 0x14);
            name(r4 + 0x20, r3 + 0x18);
        }
        e.put32(o4, n);
        e.putptr(o4 + 8, to);
    }
    return e.build();
}

}  // namespace u3
