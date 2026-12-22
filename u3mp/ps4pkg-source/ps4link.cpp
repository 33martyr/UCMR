// ps4link.cpp - see ps4link.h.
#include "ps4link.h"
#include "held_runs.h"

#include <cstring>
#include <stdexcept>
#include <unordered_map>

#include "sha256.h"

namespace ps4pkg {

namespace {

const char MAGIC[8] = {'U', '3', 'P', 'S', '4', 'L', 'K', '1'};
const size_t WINDOW = 32;   // the shortest run looked up anywhere in the retail ELF

uint64_t window_hash(const uint8_t* p) {   // FNV-1a over WINDOW bytes
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < WINDOW; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

void put64(Bytes& b, uint64_t v) {
    for (int i = 0; i < 8; i++) b.push_back(uint8_t(v >> (8 * i)));
}

Bytes digest(const Bytes& b) {
    const auto d = sha256(b.data(), b.size());
    return Bytes(d.begin(), d.end());
}

}  // namespace

Bytes make_link(const Bytes& retail, const Bytes& target) {
    // every 4-byte-aligned window of the retail ELF, by hash (the first place it occurs)
    std::unordered_map<uint64_t, uint32_t> where;
    where.reserve(retail.size() / 4 + 1);
    for (size_t o = 0; o + WINDOW <= retail.size(); o += 4) where.emplace(window_hash(&retail[o]), uint32_t(o));

    struct Op {
        bool copy;
        uint64_t at, len, off;   // the stretch [at, at + len) of the target; off: where the retail ELF has it
    };
    std::vector<Op> plan;
    auto copy = [&](uint64_t at, uint64_t off, uint64_t n) { plan.push_back({true, at, n, off}); };
    for (size_t p = 0; p < target.size();) {
        // the same place in the retail ELF (most of the file)
        size_t same = 0;
        while (p + same < target.size() && p + same < retail.size() && retail[p + same] == target[p + same]) same++;
        if (same >= 8) {
            copy(p, p, same);
            p += same;
            continue;
        }
        // anywhere else (the moved relocation table, code the helper keeps a copy of)
        if (p + WINDOW <= target.size()) {
            auto it = where.find(window_hash(&target[p]));
            if (it != where.end() && std::memcmp(&retail[it->second], &target[p], WINDOW) == 0) {
                size_t n = WINDOW;
                while (p + n < target.size() && it->second + n < retail.size() && retail[it->second + n] == target[p + n]) n++;
                copy(p, it->second, n);
                p += n;
                continue;
            }
        }
        if (plan.empty() || plan.back().copy) plan.push_back({false, p, 0, 0});
        plan.back().len++, p++;
    }
    // a change within the game's own code (the game's bytes stand unmoved on both sides of it) can hold short stretches
    // of the game too, the instructions it moves: copies as well
    std::vector<std::pair<size_t, size_t>> rest;
    auto unmoved = [&](size_t i) { return i < plan.size() && plan[i].copy && plan[i].off == plan[i].at; };
    for (size_t i = 1; i < plan.size(); i++)
        if (!plan[i].copy && unmoved(i - 1) && unmoved(i + 1)) rest.push_back({plan[i].at, plan[i].at + plan[i].len});
    const std::vector<HeldRun> held = held_runs(retail, target, rest);

    Bytes ops;
    auto put_insert = [&](uint64_t from, uint64_t to) {
        if (from == to) return;
        ops.push_back('I');
        put64(ops, to - from);
        ops.insert(ops.end(), target.begin() + std::ptrdiff_t(from), target.begin() + std::ptrdiff_t(to));
    };
    auto put_copy = [&](uint64_t off, uint64_t n) {
        ops.push_back('C');
        put64(ops, off);
        put64(ops, n);
    };
    size_t h = 0;
    for (const Op& o : plan) {
        if (o.copy) {
            put_copy(o.off, o.len);
            continue;
        }
        uint64_t p = o.at;
        for (; h < held.size() && held[h].at < o.at + o.len; h++) {
            put_insert(p, held[h].at);
            put_copy(held[h].src, held[h].len);
            p = held[h].at + held[h].len;
        }
        put_insert(p, o.at + o.len);
    }
    Bytes out(MAGIC, MAGIC + 8);
    const Bytes a = digest(retail), b = digest(target);
    out.insert(out.end(), a.begin(), a.end());
    out.insert(out.end(), b.begin(), b.end());
    put64(out, target.size());
    put64(out, ops.size());
    out.insert(out.end(), ops.begin(), ops.end());
    return out;
}

Bytes apply_link(const Bytes& retail, const Bytes& link) {
    if (link.size() < 88 || std::memcmp(link.data(), MAGIC, 8) != 0) throw std::runtime_error("not a PS4 executable link");
    const Bytes want_retail(link.begin() + 8, link.begin() + 40), want_out(link.begin() + 40, link.begin() + 72);
    if (digest(retail) != want_retail)
        throw std::runtime_error("this game's big3-ps4_Shipping.elf is not the version the package maker knows (update 1.02)");
    const uint64_t size = rd64(link, 72), n = rd64(link, 80);
    need(link.size(), 88, n, "link ops");
    Bytes out;
    out.reserve(size);
    for (uint64_t p = 88; p < 88 + n;) {
        const uint8_t t = link[p++];
        if (t == 'C') {
            const uint64_t off = rd64(link, p), len = rd64(link, p + 8);
            p += 16;
            need(retail.size(), off, len, "link copy");
            out.insert(out.end(), retail.begin() + std::ptrdiff_t(off), retail.begin() + std::ptrdiff_t(off + len));
        } else if (t == 'I') {
            const uint64_t len = rd64(link, p);
            p += 8;
            need(link.size(), p, len, "link insert");
            out.insert(out.end(), link.begin() + std::ptrdiff_t(p), link.begin() + std::ptrdiff_t(p + len));
            p += len;
        } else {
            throw std::runtime_error("the PS4 executable link is damaged");
        }
    }
    if (out.size() != size || digest(out) != want_out) throw std::runtime_error("the PS4 executable did not come out exactly");
    return out;
}

}  // namespace ps4pkg
