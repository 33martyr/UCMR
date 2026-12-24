// Uncharted 3 1.02, 19 Nov 2026: report a job counter wait that does not end.
//
// The engine's counter wait (image 0xd97480; WaitForCounter in the job system) checks a counter object's value (at +0x20)
// against a target and, on threads that may not run jobs themselves, sleeps 1 ms between checks. In Syria co-op the game
// froze at stage 7 with the main thread and the sound driver thread both sleeping in this loop while all six job workers
// were idle: the job that should bring the counter to its target was never run. To find which job that is, the sleep
// call inside the loop now goes through a handler that sleeps the same 1 ms and, once a thread has waited 5 s on the same
// counter, prints the counter, its value and target, the guest return addresses up the frame chain and the counter
// object's first bytes. Nothing changes for waits that end. Found by its bytes.
#include "u3fix.h"
#include "u3fix_hook.h"
#include "caller_walk.h"
#include "../../gpu/shim/gow3_toggles.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace u3fix {

namespace {

const unsigned char *g_image = nullptr;
uint64_t g_size = 0;

bool in_image(uint64_t a) {
    const uint64_t base = reinterpret_cast<uint64_t>(g_image);
    return a >= base && a < base + g_size;
}

// whether n bytes at p can be read, and which addresses the same answer covers
bool readable(const void *p, size_t n, ReadableSpan &span) {
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION info;
    if (!p || !VirtualQuery(p, &info, sizeof info) || info.State != MEM_COMMIT) return false;
    if (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    span.lo = reinterpret_cast<uintptr_t>(info.BaseAddress);
    span.hi = span.lo + info.RegionSize;
    return reinterpret_cast<uintptr_t>(p) + n <= span.hi;
#else
    span.lo = 0;
    span.hi = UINTPTR_MAX;
    return p != nullptr && n > 0;
#endif
}

bool readable(const void *p, size_t n) {
    ReadableSpan span;
    return readable(p, n, span);
}

// one more return address on the text
void add_caller(char *chain, size_t size, size_t &used, uint64_t ret) {
    if (in_image(ret))
        used += std::snprintf(chain + used, size - used, " guest %#llx",
                              static_cast<unsigned long long>(ret - reinterpret_cast<uint64_t>(g_image)));
    else
        used += std::snprintf(chain + used, size - used, " %#llx", static_cast<unsigned long long>(ret));
}

// the guest return addresses up the frame chain, as text
void describe(char *chain, size_t size, const uint64_t *f) {
    size_t used = 0;
    chain[0] = 0;
    for (int i = 0; i < 8 && readable(f, 16) && used < size; i++) {
        add_caller(chain, size, used, f[1]);
        const uint64_t *next = reinterpret_cast<const uint64_t *>(f[0]);
        if (next <= f) break;
        f = next;
    }
}

// the counter, its value, the target, the mode (0: equal, 1: at most) and the wait function's frame pointer
// A counter below 0 has had more jobs finish than were started on it (Syria co-op, 20 Nov 2026: -1 and -36, with the
// jobs' queues empty and every worker idle). A wait for exactly 0 can never end then. Once it has stayed below 0 for
// 100 ms and no job counted on it is unfinished (job_trace.cpp), all its jobs are done: it is set to 0 and its waiting
// jobs released (stuck_counter.cpp), as the right count would have done. While a counted job is still to finish it is
// left alone: releasing the waiters then would let them go on before that job's work is done. (Before 22 Nov 2026 it
// was set to 0 at once, also while jobs on it were still to come, and parked jobs waiting on it were not released.)
// A parked job's wait on such a counter is settled by the checker below (stuck_counter.cpp).
//
// The value is read directly: the engine's loop read the same word just before calling the sleep. (Up to 0.86.008 it
// went through readable(), a VirtualQuery system call, and since a wait never counted as new - see below - that ran
// on every 1 ms poll of the main thread's job waits: about half of that thread's time, racing the renderer's page
// protection calls; h-173's 5060 Ti PC at 50-90 FPS with the job workers idle, 9 Dec 2026.)
bool settle_negative(const unsigned char *counter, int64_t seen, int64_t target, int mode, int64_t waited_ms,
                     const uint64_t *frame) {
    if (target != 0 || mode != 0 || waited_ms < 100 || seen >= 0 || pending_jobs(counter) != 0) return false;
    char chain[256];
    describe(chain, sizeof chain, frame);
    return settle_counter_now(const_cast<unsigned char *>(counter), seen, chain);
}

__attribute__((sysv_abi)) void counter_wait_sleep(const unsigned char *counter, int64_t target, int mode,
                                                  const uint64_t *frame) {
    settle_stuck_counters();   // the ones the checker below asked for: this thread holds no job system lock
    using clock = std::chrono::steady_clock;
    thread_local const unsigned char *waiting_on = nullptr;
    thread_local int64_t last_value = 0;
    thread_local clock::time_point since;
    thread_local bool reported = false;
    thread_local clock::time_point last;
    const auto now = clock::now();
    const int64_t value = __atomic_load_n(reinterpret_cast<const int64_t *>(counter + 0x20), __ATOMIC_ACQUIRE);
    // A new wait: another counter, the same (pooled) counter after a gap, or a counter whose value moved. The main
    // thread waits on the same counter every frame, often less than 100 ms apart: before 9 Dec 2026 only the first
    // two counted, so one wait seemed to last the whole session (a false "over 5 s" report in every log).
    if (counter != waiting_on || value != last_value || now - last > std::chrono::milliseconds(100)) {
        waiting_on = counter;
        since = now;
        reported = false;
    }
    last_value = value;
    last = now;
    const int64_t waited_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - since).count();
    if (settle_negative(counter, value, target, mode, waited_ms, frame)) return;   // the loop sees 0 and ends
    if (!reported && now - since >= std::chrono::seconds(5)) {
        reported = true;
        unsigned long thread = 0;
#ifdef _WIN32
        thread = GetCurrentThreadId();
#endif
        char chain[512];
        describe(chain, sizeof chain, frame);
        char bytes[3 * 0x40 + 1];
        bytes[0] = 0;
        if (readable(counter, 0x40))
            for (int i = 0; i < 0x40; i++) std::snprintf(bytes + 3 * i, 4, "%02x ", counter[i]);
        char queues[128], story[1200];
        job_queue_counts(queues, sizeof queues);
        counter_story(counter, story, sizeof story);
        std::printf("Uncharted 3: counter wait over 5 s on thread %lu: counter %p value %lld, waiting for %s %lld; "
                    "callers%s; counter bytes %s; jobs queued per priority: %s; history: %s\n",
                    thread, static_cast<const void *>(counter), static_cast<long long>(value),
                    mode == 1 ? "at most" : "exactly", static_cast<long long>(target), chain, bytes, queues, story);
        std::fflush(stdout);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));   // the 1 ms the loop sleeps (usleep(1000))
    // the time threads that run no jobs spend waiting for jobs (the slow 5 s report, videoout driver.cpp)
    Gow3Stats::guest_counter_wait_ns.fetch_add(
        std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - now).count(), std::memory_order_relaxed);
    Gow3Stats::guest_counter_waits.fetch_add(1, std::memory_order_relaxed);
}

// Jobs wait the other way: on a job worker the same loop calls the job system's wait (image 0xda84f0), which can park
// the job until its counter is reached, so a parked job has no thread to report from. Each such wait is recorded when
// it starts (counter, target, the job's callers); a checker thread reports, once, a wait whose counter is still short
// of its target after 3 s.
//
// A record belongs to one life of its counter (job_trace.cpp counts how often a counter was made). Counters come from a
// pool and the same few are handed out again within milliseconds, so up to 0.86.015 a record was found again by
// counter and target alone and kept the start time of the first wait, and was dropped only when the checker's
// once-a-second look found the counter at the target: in a slow stretch it found it busy with other users three times
// running and printed "job waiting over 3 s" (10 Dec 2026, a U3 custom game at about 10 FPS for 20 s: two reports on
// counter lives made 1-3 ms before by other code than the waiters, 0xf809f0 and 0xeed776, which each wait on a counter
// and then give it back themselves; a log could not tell such a stale record from a real wait). Now a record ends with
// the life it was made in: when that life was given back at the target, the wait had ended (the job system releases a wait
// once its counter reaches the target) and the record is dropped; given back short of its target, the waiting job may
// still be parked on a counter now used for other work: that is reported with the give-back, and the record stays (as
// one whose give-back was not kept) for the stuck-wait check and the 3 s report until its counter reaches the target or
// a new wait on it replaces it. A report over 3 s says which. GOW3_U3_JOB_WAIT_LIFE=0: records by counter and target,
// as before.
struct JobWait {
    const unsigned char *counter = nullptr;
    int64_t target = 0;
    int mode = 0;
    uint32_t life = 0;   // the counter's life when the wait began (0: not traced)
    int gone = 0;        // that life ended: 1 given back short of the target, 2 its give-back not kept
    std::chrono::steady_clock::time_point since;
    bool reported = false;
    bool raw = false;   // the callers are kept as addresses, not yet as text (Gow3Ab::job_wait_direct)
    unsigned raw_count = 0;
    uint64_t raw_callers[8] = {};
    char chain[256] = {};
};
JobWait g_job_waits[128];
unsigned g_job_next = 0;
std::atomic_flag g_job_waits_lock = ATOMIC_FLAG_INIT;

bool g_by_life = true;
std::atomic<unsigned> g_dropped{0};     // the checker found its life given back at the target: the wait had ended
std::atomic<unsigned> g_short{0};       // its life was given back short of the target: reported
std::atomic<unsigned> g_unknown{0};     // its life ended and its give-back was not kept (watched again since)

void lock_waits() { while (g_job_waits_lock.test_and_set(std::memory_order_acquire)) std::this_thread::yield(); }
void unlock_waits() { g_job_waits_lock.clear(std::memory_order_release); }

bool reached(const unsigned char *counter, int64_t target, int mode, int64_t &value) {
    value = 0;
    if (!readable(counter + 0x20, 8)) return true;
    std::memcpy(&value, counter + 0x20, 8);
    return mode == 1 ? value <= target : value == target;
}

// the record's callers as text, made when a report first needs it (waits locked)
const char *callers_text(JobWait &w) {
    if (w.raw) {
        size_t used = 0;
        w.chain[0] = 0;
        for (unsigned i = 0; i < w.raw_count && used < sizeof w.chain; i++)
            add_caller(w.chain, sizeof w.chain, used, w.raw_callers[i]);
        w.raw = false;
    }
    return w.chain;
}

uint32_t life_of(const unsigned char *counter) {
    uint32_t life = 0;
    counter_trouble(counter, &life);
    return life;
}

// The life the record was made in has ended (waits locked): see JobWait. Returns true when the record was dropped
// (given back at the target). at_checker: found by the checker, where the record would have been kept before (counted).
bool life_ended(JobWait &w, bool at_checker) {
    CounterGiveBack back{};
    if (!counter_life_given_back(w.counter, w.life, &back)) {
        g_unknown.fetch_add(1, std::memory_order_relaxed);
        w.gone = 2;
        return false;
    }
    if (w.mode == 1 ? back.value <= w.target : back.value == w.target) {
        if (at_checker) g_dropped.fetch_add(1, std::memory_order_relaxed);
        w.counter = nullptr;
        return true;
    }
    w.gone = 1;
    const unsigned n = g_short.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 20 || n % 100 == 0) {
        const long long waited = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - w.since).count();
        char queues[128], story[1200];
        job_queue_counts(queues, sizeof queues);
        counter_story(w.counter, story, sizeof story);
        std::printf("Uncharted 3: job wait on a counter given back short of its target (%u): counter %p life %u, "
                    "waited on for %s %lld from %lld ms ago; given back %u ms ago by guest %#llx at %lld with %llu "
                    "jobs unfinished; now life %u; callers%s; jobs queued per priority: %s; history: %s\n",
                    n, static_cast<const void *>(w.counter), w.life, w.mode == 1 ? "at most" : "exactly",
                    static_cast<long long>(w.target), waited, back.ms_ago, static_cast<unsigned long long>(back.who),
                    static_cast<long long>(back.value), static_cast<unsigned long long>(back.unfinished),
                    life_of(w.counter), callers_text(w), queues, story);
        std::fflush(stdout);
    }
    return false;
}

// The wait is recorded; the stub always goes on to the job system's wait (a counter below 0 is settled by the checker,
// stuck_counter.cpp, once no job counted on it is left). Returns 1 only to skip that wait, which nothing asks for now.
// gow3 22 Dec 2026: the job workers come here thousands of times a second, and up to nine VirtualQuery system calls
// and the callers' text, most of it under the records' lock, took 2-3 % of every worker. Now the counter is read
// directly (the engine's loop, the caller, read the same word just before), the callers are walked before the lock with
// a query or none and kept as addresses, and their text is made when a report needs it. GOW3_JOB_WAIT_DIRECT=0: as before.
__attribute__((sysv_abi)) int job_counter_wait(const unsigned char *counter, int64_t target, int mode,
                                               const uint64_t *frame) {
    int64_t value = 0;
    uint64_t callers[8] = {};
    unsigned caller_count = 0;
    const bool direct = Gow3Ab::job_wait_direct.load(std::memory_order_relaxed);
    if (direct) {
        value = __atomic_load_n(reinterpret_cast<const int64_t *>(counter + 0x20), __ATOMIC_ACQUIRE);
        if (mode == 1 ? value <= target : value == target) return 0;
        caller_count = walk_callers(frame, callers, 8, [](const uint64_t *f, ReadableSpan &span) {
            return readable(f, 16, span);
        });
    } else if (reached(counter, target, mode, value)) {
        return 0;
    }
    const uint32_t life = g_by_life ? life_of(counter) : 0;
    lock_waits();
    JobWait *slot = nullptr, *ended = nullptr;
    for (JobWait &w : g_job_waits)
        if (w.counter == counter && w.target == target) { slot = &w; break; }
    if (slot && g_by_life && slot->life != life) {   // a wait in an earlier life of this counter: replaced
        if (!slot->gone) life_ended(*slot, false);
        ended = slot;
        slot = nullptr;
    }
    if (!slot) {   // a new wait: the ended record's place, else the next slot round the ring
        slot = ended ? ended : &g_job_waits[g_job_next++ % 128];
        slot->counter = counter;
        slot->target = target;
        slot->mode = mode;
        slot->life = g_by_life ? watch_counter_life(counter) : 0;
        slot->gone = 0;
        slot->since = std::chrono::steady_clock::now();
        slot->reported = false;
        slot->raw = direct;
        if (direct) {
            slot->raw_count = caller_count;
            std::memcpy(slot->raw_callers, callers, sizeof callers);
        } else {
            describe(slot->chain, sizeof slot->chain, frame);
        }
    }
    unlock_waits();
    return 0;
}

void check_job_waits() {
    unsigned shown[3] = {};
    auto last_count = std::chrono::steady_clock::now();
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const auto now = std::chrono::steady_clock::now();
        lock_waits();
        for (JobWait &w : g_job_waits) {
            if (!w.counter) continue;
            int64_t value = 0;
            if (reached(w.counter, w.target, w.mode, value)) { w.counter = nullptr; continue; }
            if (g_by_life && !w.gone && life_of(w.counter) != w.life && life_ended(w, true)) continue;
            // a wait that can never end is settled (stuck_counter.cpp), after the report below
            consider_stuck_wait(w.counter, w.target, w.mode, value,
                                std::chrono::duration_cast<std::chrono::milliseconds>(now - w.since).count(),
                                callers_text(w));
            if (w.reported || now - w.since < std::chrono::seconds(3)) continue;
            w.reported = true;
            char queues[128], story[1200];
            job_queue_counts(queues, sizeof queues);
            counter_story(w.counter, story, sizeof story);
            char life[96] = "";
            if (g_by_life && w.life)
                std::snprintf(life, sizeof life,
                              w.gone == 1   ? "; its life %u was given back short of the target (reported above)"
                              : w.gone == 2 ? "; its life %u ended, its give-back not kept"
                                            : "; not given back since the wait began (life %u)",
                              w.life);
            std::printf("Uncharted 3: job waiting over 3 s: counter %p value %lld, waiting for %s %lld%s; callers%s; "
                        "jobs queued per priority: %s; history: %s\n",
                        static_cast<const void *>(w.counter), static_cast<long long>(value),
                        w.mode == 1 ? "at most" : "exactly", static_cast<long long>(w.target), life, callers_text(w), queues,
                        story);
            std::fflush(stdout);
        }
        unlock_waits();
        // once a minute, when it changed: how often a record ended with its counter's life
        const unsigned counts[3] = {g_dropped.load(), g_short.load(), g_unknown.load()};
        if (now - last_count >= std::chrono::seconds(60) &&
            (counts[0] != shown[0] || counts[1] != shown[1] || counts[2] != shown[2])) {
            last_count = now;
            std::memcpy(shown, counts, sizeof shown);
            std::printf("Uncharted 3: job wait records ended with their counter's life: %u dropped by the checker "
                        "(given back at the target: the wait had ended), %u given back short of the target (reported), "
                        "%u with no give-back kept (GOW3_U3_JOB_WAIT_LIFE=0: off)\n",
                        counts[0], counts[1], counts[2]);
            std::fflush(stdout);
        }
    }
}

// mov rdi,r15; mov rsi,r14; mov edx,ebx; call wait; mov rax,[r15+0x20]; cmp ebx,1; jne +0x0a; cmp ...
constexpr unsigned char kJobSite[] = {0x4c, 0x89, 0xff, 0x4c, 0x89, 0xf6, 0x89, 0xda, 0xe8, 0xb3, 0x0f, 0x01,
                                      0x00, 0x49, 0x8b, 0x47, 0x20, 0x83, 0xfb, 0x01, 0x75, 0x0a, 0x4c, 0x39};
constexpr unsigned kJobCall = 8;

// mov edi,1000; call usleep; mov rax,[r15+0x20]; cmp ebx,1; jne +0x0d; cmp rax,r14
constexpr unsigned char kSite[] = {0xbf, 0xe8, 0x03, 0x00, 0x00, 0xe8, 0x96, 0x54, 0x60, 0x00, 0x49, 0x8b,
                                   0x47, 0x20, 0x83, 0xfb, 0x01, 0x75, 0x0d, 0x4c, 0x39, 0xf0};
constexpr unsigned kLength = 10;   // mov edi + call

}  // namespace

bool install_counter_wait_log(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;
    // the waits that sleep at once (cond_sleepers.h): their gain is known for the job workers of this game only
    if (!std::getenv("GOW3_COND_LIST")) Gow3Ab::cond_list = true;
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    g_image = image;
    g_size = size;
    unsigned n = 0;
    const unsigned char code[] = {
        0x4c, 0x89, 0xff,         // mov rdi,r15 (the counter)
        0x4c, 0x89, 0xf6,         // mov rsi,r14 (the target)
        0x89, 0xda,               // mov edx,ebx (the mode)
        0x48, 0x89, 0xe9,         // mov rcx,rbp (the wait function's frame)
        0x48, 0x83, 0xec, 0x08,   // sub rsp,8 (aligned for the call)
        0x48, 0xb8};              // mov rax, handler
    std::memcpy(stub, code, sizeof code);
    n = sizeof code;
    const uint64_t handler = reinterpret_cast<uint64_t>(&counter_wait_sleep);
    std::memcpy(stub + n, &handler, 8);
    n += 8;
    const unsigned char tail[] = {0xff, 0xd0, 0x48, 0x83, 0xc4, 0x08, 0xc3};   // call rax; add rsp,8; ret
    std::memcpy(stub + n, tail, sizeof tail);
    if (!finish_stub(stub)) return false;
    // the loop's "mov edi,1000; call usleep" becomes "call stub" and nops
    const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                          static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + at + 5));
    if (delta < INT32_MIN || delta > INT32_MAX) return false;
    const int32_t rel = static_cast<int32_t>(delta);
    image[at] = 0xe8;
    std::memcpy(image + at + 1, &rel, 4);
    std::memset(image + at + 5, 0x90, kLength - 5);
    std::printf("Uncharted 3: counter waits over 5 s are reported (%#llx)\n", static_cast<unsigned long long>(at));

    // the jobs' wait: the call goes to a stub that reports, then jumps on to the original wait
    const uint64_t job_at = find_unique(image, size, kJobSite, sizeof(kJobSite));
    if (job_at != kNotFound) {
        unsigned char *call = image + job_at + kJobCall;
        int32_t old_rel = 0;
        std::memcpy(&old_rel, call + 1, 4);
        const uint64_t wait = reinterpret_cast<uint64_t>(call + 5) + static_cast<int64_t>(old_rel);
        unsigned char *js = stub_page_near(image, size);
        if (js) {
            unsigned m = 0;
            const unsigned char head[] = {0x57, 0x56, 0x52,         // push rdi; push rsi; push rdx (aligned now)
                                          0x48, 0x89, 0xe9,         // mov rcx,rbp (the waiting job's frame)
                                          0x48, 0xb8};              // mov rax, handler
            std::memcpy(js, head, sizeof head);
            m = sizeof head;
            const uint64_t h = reinterpret_cast<uint64_t>(&job_counter_wait);
            std::memcpy(js + m, &h, 8);
            m += 8;
            const unsigned char mid[] = {0xff, 0xd0,                // call rax
                                         0x5a, 0x5e, 0x5f,          // pop rdx; pop rsi; pop rdi
                                         0x85, 0xc0, 0x74, 0x01,    // test eax,eax; je: wait as before
                                         0xc3,                      // ret: the counter was settled
                                         0xff, 0x25, 0, 0, 0, 0};   // jmp [rip]: the original wait
            std::memcpy(js + m, mid, sizeof mid);
            m += sizeof mid;
            std::memcpy(js + m, &wait, 8);
            const int64_t d = static_cast<int64_t>(reinterpret_cast<uintptr_t>(js)) -
                              static_cast<int64_t>(reinterpret_cast<uintptr_t>(call + 5));
            if (finish_stub(js) && d >= INT32_MIN && d <= INT32_MAX) {
                g_by_life = !switched_off("GOW3_U3_JOB_WAIT_LIFE");
                const int32_t rel2 = static_cast<int32_t>(d);
                std::memcpy(call + 1, &rel2, 4);
                std::thread(check_job_waits).detach();
                std::printf("Uncharted 3: job waits over 3 s are reported (%#llx)%s\n",
                            static_cast<unsigned long long>(job_at + kJobCall),
                            g_by_life ? "; a wait's record ends with its counter's life (GOW3_U3_JOB_WAIT_LIFE=0: off)"
                                      : "");
            }
        }
    }
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
