// caller_walk.h - the return addresses up a chain of stack frames, with as few questions to the system as possible.
// gow3 22 Dec 2026 (counter_wait_log.cpp): the record of a job's wait asked the system about every single frame.
#pragma once

#include <cstdint>

namespace u3fix {

// What one answer of the system covers: the addresses from lo up to hi can be read.
struct ReadableSpan {
    uintptr_t lo = 0;
    uintptr_t hi = 0;
};

// Up to max return addresses up the frame chain from f (a frame: the caller's frame pointer, then the return address).
// f is the frame of a function that runs right now, on the stack in use, so its page needs no question. For a frame
// outside what is known, ask(frame, span) says whether it can be read, and what else that answer covers.
template <typename Ask>
unsigned walk_callers(const uint64_t *f, uint64_t *callers, unsigned max, Ask &&ask) {
    constexpr uintptr_t kPage = 4096;
    ReadableSpan known;
    known.lo = reinterpret_cast<uintptr_t>(f) & ~(kPage - 1);
    known.hi = known.lo + kPage;
    unsigned n = 0;
    while (n < max) {
        const uintptr_t at = reinterpret_cast<uintptr_t>(f);
        if ((at < known.lo || at >= known.hi || known.hi - at < 16) && !ask(f, known)) break;
        callers[n++] = f[1];
        const uint64_t *next = reinterpret_cast<const uint64_t *>(f[0]);
        if (next <= f) break;
        f = next;
    }
    return n;
}

}  // namespace u3fix
