// Unit test of the walk up a job's stack frames (src/u3fix/caller_walk.h), against the walk it replaces, which asks
// about every frame: the same return addresses for chains inside one page, over several regions, into memory that
// cannot be read, with loops and with more frames than are kept, and never more questions than before.
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include "u3fix/caller_walk.h"

namespace {

int failures = 0;

void Check(bool ok, const char *what, int line) {
    if (!ok) {
        std::printf("FAIL line %d: %s\n", line, what);
        ++failures;
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

constexpr uintptr_t kPage = 4096;

// Pages of real memory, each marked readable or not: what the system would answer.
struct Memory {
    std::vector<unsigned char> bytes;
    std::vector<bool> readable;
    uintptr_t base;
    unsigned questions = 0;

    explicit Memory(size_t pages) : bytes((pages + 1) * kPage), readable(pages, true) {
        base = (reinterpret_cast<uintptr_t>(bytes.data()) + kPage - 1) & ~(kPage - 1);
    }
    uint64_t *at(size_t offset) { return reinterpret_cast<uint64_t *>(base + offset); }
    // As the system answers: the page of the address up to the end of the pages of the same kind.
    bool ask(const uint64_t *f, u3fix::ReadableSpan &span) {
        ++questions;
        const uintptr_t a = reinterpret_cast<uintptr_t>(f);
        if (a < base || a >= base + readable.size() * kPage) return false;
        const size_t page = (a - base) / kPage;
        if (!readable[page]) return false;
        size_t end = page;
        while (end < readable.size() && readable[end]) ++end;
        span.lo = base + page * kPage;
        span.hi = base + end * kPage;
        return a + 16 <= span.hi;
    }
};

// The walk as it was: a question for every frame.
unsigned model_walk(Memory &m, const uint64_t *f, uint64_t *callers) {
    unsigned n = 0;
    for (int i = 0; i < 8; i++) {
        u3fix::ReadableSpan span;
        if (!m.ask(f, span)) break;
        callers[n++] = f[1];
        const uint64_t *next = reinterpret_cast<const uint64_t *>(f[0]);
        if (next <= f) break;
        f = next;
    }
    return n;
}

// Both walks from f: the same callers; returns the questions of the new one.
unsigned compare(Memory &m, const uint64_t *f, int line) {
    uint64_t want[8] = {}, got[8] = {};
    m.questions = 0;
    const unsigned n = model_walk(m, f, want);
    const unsigned before = m.questions;
    m.questions = 0;
    const unsigned k = u3fix::walk_callers(f, got, 8, [&](const uint64_t *at, u3fix::ReadableSpan &span) {
        return m.ask(at, span);
    });
    bool same = n == k;
    for (unsigned i = 0; same && i < n; i++) same = want[i] == got[i];
    Check(same, "the same callers", line);
    Check(m.questions <= before, "no more questions", line);
    return m.questions;
}

void put_frame(Memory &m, size_t offset, uint64_t next, uint64_t ret) {
    m.at(offset)[0] = next;
    m.at(offset)[1] = ret;
}

void fixed_chains() {
    Memory m(8);
    // three frames in one page, the last ends the chain: no question at all
    put_frame(m, 0x100, reinterpret_cast<uintptr_t>(m.at(0x200)), 11);
    put_frame(m, 0x200, reinterpret_cast<uintptr_t>(m.at(0x300)), 22);
    put_frame(m, 0x300, 0, 33);
    CHECK(compare(m, m.at(0x100), __LINE__) == 0);
    // on into the next pages, all of one region: one question
    put_frame(m, 0x300, reinterpret_cast<uintptr_t>(m.at(kPage + 0x40)), 33);
    put_frame(m, kPage + 0x40, reinterpret_cast<uintptr_t>(m.at(3 * kPage + 0x10)), 44);
    put_frame(m, 3 * kPage + 0x10, reinterpret_cast<uintptr_t>(m.at(6 * kPage)), 55);
    put_frame(m, 6 * kPage, 0, 66);
    CHECK(compare(m, m.at(0x100), __LINE__) == 1);
    // a page between cannot be read: a frame behind it needs its own question
    m.readable[4] = false;
    CHECK(compare(m, m.at(0x100), __LINE__) == 2);
    // a frame in the page that cannot be read ends the walk
    put_frame(m, 3 * kPage + 0x10, reinterpret_cast<uintptr_t>(m.at(4 * kPage + 0x80)), 55);
    compare(m, m.at(0x100), __LINE__);
    // so does one outside all memory, and one that points at itself or back
    put_frame(m, 0x200, 0xffffffffffffff00ull, 22);
    compare(m, m.at(0x100), __LINE__);
    for (uint64_t last = 1; last <= 24; last++) {   // the very end of the address space (-1 is no rare value)
        put_frame(m, 0x200, 0 - last, 22);
        compare(m, m.at(0x100), __LINE__);
    }
    put_frame(m, 0x200, reinterpret_cast<uintptr_t>(m.at(0x200)), 22);
    compare(m, m.at(0x100), __LINE__);
    put_frame(m, 0x200, reinterpret_cast<uintptr_t>(m.at(0x100)), 22);
    compare(m, m.at(0x100), __LINE__);
}

void long_chain() {
    Memory m(4);
    for (size_t i = 0; i < 20; i++)
        put_frame(m, 0x40 + i * 0x20, reinterpret_cast<uintptr_t>(m.at(0x40 + (i + 1) * 0x20)), 100 + i);
    uint64_t got[8] = {};
    CHECK(u3fix::walk_callers(m.at(0x40), got, 8, [&](const uint64_t *at, u3fix::ReadableSpan &span) {
              return m.ask(at, span);
          }) == 8);
    CHECK(got[0] == 100 && got[7] == 107);
    compare(m, m.at(0x40), __LINE__);
}

void random_chains() {
    std::mt19937_64 rng(20261222);
    unsigned asked = 0, frames = 0;
    for (int round = 0; round < 20000; round++) {
        Memory m(12);
        for (size_t p = 1; p < 12; p++) m.readable[p] = rng() % 5 != 0;
        size_t offset = (rng() % (kPage / 16)) * 16;   // the first frame: in the first page, which is in use
        const uint64_t *first = m.at(offset);
        for (int i = 0; i < 12; i++) {
            const size_t step = (1 + rng() % (rng() % 3 ? 16 : 900)) * 16;
            const bool wild = rng() % 40 == 0;
            const size_t next = offset + step;
            if (next + 16 > 12 * kPage) {
                put_frame(m, offset, 0, rng());
                break;
            }
            put_frame(m, offset, wild ? rng() : reinterpret_cast<uintptr_t>(m.at(next)), rng());
            if (wild) break;
            offset = next;
            put_frame(m, offset, 0, rng());
            ++frames;
        }
        asked += compare(m, first, __LINE__);
    }
    std::printf("random chains: %u frames, %u questions\n", frames, asked);
}

}  // namespace

int main() {
    fixed_chains();
    long_chain();
    random_chains();
    std::printf(failures ? "caller walk: %d FAILURES\n" : "caller walk: ok\n", failures);
    return failures ? 1 : 0;
}
