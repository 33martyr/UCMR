// ps4link.cpp - see ps4link.h.
#include "ps4link.h"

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

    Bytes ops, pending;
    auto flush = [&]() {
        if (pending.empty()) return;
        ops.push_back('I');
        put64(ops, pending.size());
        ops.insert(ops.end(), pending.begin(), pending.end());
        pending.clear();
    };
    auto copy = [&](uint64_t off, uint64_t n) {
        flush();
        ops.push_back('C');
        put64(ops, off);
        put64(ops, n);
    };
    for (size_t p = 0; p < target.size();) {
        // the same place in the retail ELF (most of the file)
        size_t same = 0;
        while (p + same < target.size() && p + same < retail.size() && retail[p + same] == target[p + same]) same++;
        if (same >= 8) {
            copy(p, same);
            p += same;
            continue;
        }
        // anywhere else (the moved relocation table, code the helper keeps a copy of)
        if (p + WINDOW <= target.size()) {
            auto it = where.find(window_hash(&target[p]));
            if (it != where.end() && std::memcmp(&retail[it->second], &target[p], WINDOW) == 0) {
                size_t n = WINDOW;
                while (p + n < target.size() && it->second + n < retail.size() && retail[it->second + n] == target[p + n]) n++;
                copy(it->second, n);
                p += n;
                continue;
            }
        }
        pending.push_back(target[p++]);
    }
    flush();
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
