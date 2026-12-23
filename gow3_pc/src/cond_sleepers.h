#pragma once
/* gow3 22 Dec 2026: the threads that sleep on the game's condition variables on Windows, each on an event of its own
 * (Linux and macOS have the thread library's condition variables, which do not spin). WaitOnAddress tries for about
 * 6 us before it really sleeps, which cost each of Uncharted 3's job workers 6 % of its time (~10,000 waits a second);
 * an event sleeps at once. A wake takes the threads that wait at that moment out of the list and sets their events.
 * Only a wait that ends within those 6 us costs more this way: it now sleeps too, and its wake is a system call. */
#ifdef _WIN32
#include <atomic>
#include <cstdint>
#include <mutex>
#include <windows.h>

/* Every set() lets one wait() of the thread go, also a wait that only starts later. */
class SleepEvent {
public:
    SleepEvent() : event(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
    ~SleepEvent() { if (event) CloseHandle(event); }
    SleepEvent(const SleepEvent &) = delete;
    SleepEvent &operator=(const SleepEvent &) = delete;
    bool ready() const { return event != nullptr; }
    void set() { SetEvent(event); }
    bool wait(DWORD ms) { return WaitForSingleObject(event, ms) == WAIT_OBJECT_0; }
private:
    HANDLE event;
};

struct Sleeper {
    Sleeper *next;
    const void *cond;   /* only compared: a condition variable may be destroyed while threads still sleep on it */
    SleepEvent *event;
};

class alignas(64) SleeperList {
public:
    /* False: a wake has changed `seq` since the thread read `seen` there, so it goes on at once and is not in the list.
     * `count` goes up before the look at `seq`, and take() changes `seq` before it looks at `count`: one of the two
     * sees the other, and no wake is missed. */
    bool add(Sleeper &me, const volatile int &seq, int seen) {
        std::lock_guard guard(lock);
        count.store(count.load(std::memory_order_relaxed) + 1);
        if (__atomic_load_n(&seq, __ATOMIC_SEQ_CST) != seen) {
            count.store(count.load(std::memory_order_relaxed) - 1);
            return false;
        }
        me.next = nullptr;
        *end = &me; end = &me.next;
        return true;
    }
    /* False: a wake has taken the thread already, so its event is set or will be. */
    bool remove(Sleeper &me) {
        std::lock_guard guard(lock);
        for (Sleeper **at = &first; *at; at = &(*at)->next)
            if (*at == &me) { unlink(at); return true; }
        return false;
    }
    /* A wake: takes the first or all of the threads that sleep on `cond` out of the list, in the order they came. */
    Sleeper *take(const void *cond, volatile int &seq, bool all) {
        __atomic_add_fetch(&seq, 1, __ATOMIC_SEQ_CST);
        if (!count.load()) return nullptr;
        std::lock_guard guard(lock);
        Sleeper *taken = nullptr, **last = &taken;
        for (Sleeper **at = &first; *at;) {
            Sleeper *s = *at;
            if (s->cond != cond) { at = &s->next; continue; }
            unlink(at);
            *last = s; last = &s->next;
            if (!all) break;
        }
        return taken;
    }
private:
    void unlink(Sleeper **at) {
        Sleeper *s = *at;
        *at = s->next; s->next = nullptr;
        if (!*at) end = at;
        count.store(count.load(std::memory_order_relaxed) - 1);
    }
    std::mutex lock;
    std::atomic<int> count{0};              /* changed under the lock */
    Sleeper *first = nullptr, **end = &first;
};
inline SleeperList g_sleeper_lists[64];
inline SleeperList &sleepers_on(const void *cond) { return g_sleeper_lists[(uintptr_t)cond / 16 % 64]; }

inline void wake_sleepers(Sleeper *chain) {
    while (chain) {
        Sleeper *s = chain;
        chain = s->next;                    /* first: the thread and `s` may be gone once its event is set */
        s->event->set();
    }
}
#endif
