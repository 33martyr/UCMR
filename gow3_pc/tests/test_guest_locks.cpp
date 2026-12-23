// The game's mutexes and condition variables (src/runtime_mutex.cpp), through the functions the game calls: the answer
// of every type of mutex, what a wait returns and when, and that no wake is lost, with the list of sleepers
// (src/cond_sleepers.h, Windows) on, off and switched while threads wait. No game needed.

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <thread>
#include <vector>

#include "../gpu/shim/gow3_toggles.h"
#include "runtime.h"
#ifdef _WIN32
#include "cond_sleepers.h"
#include <mmsystem.h>
#endif

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

struct Time {
    int64_t sec, nsec;
};
template <typename... Args>
using Call = int32_t(ABI*)(Args...);
template <typename... Args>
Call<Args...> Get(const char* id) {
    const auto call = reinterpret_cast<Call<Args...>>(runtime_mutex_resolve(id));
    assert(call);
    return call;
}

const auto AttrInit = Get<void**>("F8bUHwAG284#libkernel");
const auto AttrType = Get<void**, int>("iMp8QpE+XO4#libkernel");
const auto AttrDestroy = Get<void**>("smWEktiyyG0#libkernel");
const auto MutexInit = Get<void**, void**, const char*>("cmo1RIYva9o#libkernel");
const auto Destroy = Get<void**>("2Of0f+3mhhE#libkernel");
const auto Lock = Get<void**>("9UK1vLZQft4#libkernel");
const auto TryLock = Get<void**>("upoVrzMHFeE#libkernel");
const auto TimedLock = Get<void**, uint32_t>("IafI2PxcPnQ#libkernel");
const auto Unlock = Get<void**>("tn3VlD0hG60#libkernel");
const auto CondInit = Get<void**, void**, const char*>("2Tb92quprl0#libkernel");
const auto CondDestroy = Get<void**>("g+PZd2hiacg#libkernel");
const auto Wait = Get<void**, void**>("WKAXJ4XBPQ4#libkernel");
const auto TimedWait = Get<void**, void**, uint32_t>("BmMjYxmew1w#libkernel");
const auto WaitUntil = Get<void**, void**, const Time*>("27bAgiJmOh0#libkernel");
const auto Signal = Get<void**>("kDh-NfxgMtE#libkernel");
const auto Broadcast = Get<void**>("JGgj7Uvrl+A#libkernel");

constexpr int32_t NotOwner = int32_t(0x80020001), Deadlock = int32_t(0x8002000b), Busy = int32_t(0x80020010),
                  Invalid = int32_t(0x80020016), TimedOut = int32_t(0x8002003c);
enum Type { ErrorCheck = 1, Recursive, Normal, Adaptive };

struct Mutex {
    void* handle = nullptr;
    explicit Mutex(int type) {
        void* attr = nullptr;
        assert(!AttrInit(&attr) && !AttrType(&attr, type) && !MutexInit(&handle, &attr, "test") && !AttrDestroy(&attr));
    }
    ~Mutex() {
        assert(!Destroy(&handle));
    }
    void** operator&() {
        return &handle;
    }
};
struct Cond {
    void* handle = nullptr;
    Cond() {
        assert(!CondInit(&handle, nullptr, "test"));
    }
    ~Cond() {
#ifdef _WIN32
        volatile int seq = 0;
        assert(!sleepers_on(handle).take(handle, seq, true)); // nobody was left behind in the list
#endif
        assert(!CondDestroy(&handle));
    }
    void** operator&() {
        return &handle;
    }
};

template <typename Body>
void OnAnotherThread(Body body) {
    std::thread{body}.join();
}
template <typename Condition>
void Until(Condition condition) {
    while (!condition()) {
        std::this_thread::yield(); // for ever if a wake is lost: main's watch ends the test
    }
}
void Spin(int microseconds) {
    const auto until = Clock::now() + std::chrono::microseconds(microseconds);
    while (Clock::now() < until) {
    }
}
/// A signal lets exactly one of the threads go that wait at that moment. (Without the list, a thread that is only
/// about to fall asleep goes on as well.)
bool OneForOne() {
#ifdef _WIN32
    return Gow3Ab::cond_list;
#else
    return false;
#endif
}

/// Every answer of a mutex, to its holder, to another thread and when it is free.
void Answers(int type) {
    const bool recursive = type == Recursive, normal = type == Normal;
    Mutex m{type};
    assert(!Lock(&m));
    assert(TryLock(&m) == (recursive ? 0 : Busy));
#ifdef __APPLE__
    const int32_t own = TimedOut; // tries until the time is up (src/host_linux_shared.cpp)
#else
    const int32_t own = normal ? TimedOut : Deadlock;
#endif
    assert(TimedLock(&m, 1000) == (recursive ? 0 : own));
    if (!normal) { // a second lock of a normal mutex never returns
        assert(Lock(&m) == (recursive ? 0 : Deadlock));
    }
    if (recursive) {
        assert(!Unlock(&m) && !Unlock(&m) && !Unlock(&m));
    }
    OnAnotherThread([&] {
        assert(TryLock(&m) == Busy);
        const auto start = Clock::now();
        assert(TimedLock(&m, 10000) == TimedOut && Clock::now() - start >= 8ms);
        if (!normal) {
            assert(Unlock(&m) == NotOwner);
        }
        assert(TryLock(&m) == Busy);
    });
    std::atomic<bool> has_it{false};
    std::thread later{[&] {
        assert(!Lock(&m));
        has_it = true;
        assert(!Unlock(&m));
    }};
    std::this_thread::sleep_for(5ms);
    assert(!has_it);
    assert(!Unlock(&m));
    later.join();
    if (!normal) {
        assert(Unlock(&m) == NotOwner);
    }
    assert(!TryLock(&m) && !Unlock(&m) && !TimedLock(&m, 1000) && !Unlock(&m));
}

/// Handles that the game never initialized (0 or 1) become a mutex once, also when many threads come at a time.
void StaticHandles() {
    for (uintptr_t start : {0, 1}) {
        void *mutex = reinterpret_cast<void*>(start), *cond = mutex;
        long count = 0;
        std::vector<std::thread> threads;
        for (int t = 0; t < 8; ++t) {
            threads.emplace_back([&] {
                assert(!Lock(&mutex));
                ++count;
                assert(Lock(&mutex) == Deadlock && !Broadcast(&cond) && !Unlock(&mutex));
            });
        }
        for (auto& thread : threads) {
            thread.join();
        }
        assert(count == 8 && !CondDestroy(&cond) && !Destroy(&mutex) && Lock(&mutex) == Invalid);
    }
}

/// Threads that wait once each; `Waiting` returns with the mutex held and every one of them in its wait.
struct Waiters {
    Mutex& mutex;
    Cond& cond;
    int in = 0; // guarded by the mutex
    std::atomic<int> out{0}, late{0};
    std::vector<std::thread> threads;
    Waiters(Mutex& mutex_, Cond& cond_, int count, uint32_t usec = 0) : mutex{mutex_}, cond{cond_} {
        for (int i = 0; i < count; ++i) {
            threads.emplace_back([this, usec] {
                assert(!Lock(&mutex));
                ++in;
                const int32_t e = usec ? TimedWait(&cond, &mutex, usec) : Wait(&cond, &mutex);
                assert(!e || (usec && e == TimedOut));
                late += e == TimedOut;
                ++out;
                OnAnotherThread([this] { assert(TryLock(&mutex) == Busy); }); // the wait gave the mutex back
                assert(!Unlock(&mutex));
            });
        }
    }
    void Waiting() {
        Until([this] {
            assert(!Lock(&mutex));
            if (in == static_cast<int>(threads.size())) {
                return true;
            }
            assert(!Unlock(&mutex));
            return false;
        });
    }
    ~Waiters() {
        for (auto& thread : threads) {
            thread.join();
        }
    }
};

void Wakes(int type) {
    Mutex m{type};
    Cond c, other;
    { // a broadcast by the holder: nobody gets out before the unlock, everybody after it
        Waiters waiters{m, c, 5};
        waiters.Waiting();
        assert(!Broadcast(&c));
        std::this_thread::sleep_for(5ms);
        assert(waiters.out == 0 && !Unlock(&m));
    }
    { // without the mutex
        Waiters waiters{m, c, 3};
        waiters.Waiting();
        assert(!Unlock(&m) && !Broadcast(&c));
    }
    { // one signal, one thread: by the holder and without the mutex
        Waiters waiters{m, c, 4};
        for (int i = 1; i <= 4; ++i) {
            i == 1 ? waiters.Waiting() : void(assert(!Lock(&m)));
            if (i % 2) {
                assert(!Signal(&c) && !Unlock(&m));
            } else {
                assert(!Unlock(&m) && !Signal(&c));
            }
            Until([&] { return waiters.out >= i; });
            std::this_thread::sleep_for(1ms);
            assert(waiters.out == i || !OneForOne());
        }
    }
    { // wakes on two variables under one lock, and the holder waits itself: it lets the mutex go too
        Waiters first{m, c, 2}, second{m, other, 2};
        first.Waiting();
        assert(!Unlock(&m));
        second.Waiting();
        assert(!Broadcast(&c) && !Signal(&other) && !Signal(&other) && !Broadcast(&c));
        const auto start = Clock::now();
        const int32_t e = TimedWait(&c, &m, 5000); // its own broadcast does not wake it
        assert(e == TimedOut || Clock::now() - start >= 3ms || !OneForOne());
        while (first.out + second.out < 4) {
            const int32_t answer = TimedWait(&c, &m, 1000);
            assert(!answer || answer == TimedOut);
        }
        assert(!Unlock(&m));
    }
}

void Timeouts(int type) {
    Mutex m{type};
    Cond c;
    assert(!Lock(&m));
    auto start = Clock::now();
    while (TimedWait(&c, &m, 10000) != TimedOut) { // a wait may also end a little early, with the answer of a wake
        start = Clock::now();
    }
    assert(Clock::now() - start >= 9ms);
    OnAnotherThread([&] { assert(TryLock(&m) == Busy); });
    const Time past{std::time(nullptr) - 10, 0}, wrong{past.sec, 1000000000};
    assert(WaitUntil(&c, &m, &past) == (TimedOut & 0xffff) && WaitUntil(&c, &m, &wrong) == (Invalid & 0xffff));
#ifndef __APPLE__
    if (type == Recursive) { // a wait gives up one level only
        assert(!Lock(&m));
        std::thread other{[&] {
            for (int i = 0; i < 5; ++i) {
                assert(TryLock(&m) == Busy);
                std::this_thread::sleep_for(1ms);
            }
        }};
        while (TimedWait(&c, &m, 10000) != TimedOut) {
        }
        other.join();
        assert(!Unlock(&m));
    }
#endif
    assert(!Unlock(&m));
#ifdef _WIN32
    while (TimedWait(&c, &m, 1000) != TimedOut) { // the thread has the mutex after a wait, also if not before it
    }
    assert(!Unlock(&m));
    void* gone = nullptr; // destroyed under a waiting thread: its time still runs out
    assert(!CondInit(&gone, nullptr, "gone"));
    std::atomic<bool> waits{false};
    std::thread waiter{[&] {
        void* mine = gone;
        assert(!Lock(&m));
        waits = true;
        const int32_t e = TimedWait(&mine, &m, 20000);
        assert((!e || e == TimedOut) && !Unlock(&m));
    }};
    Until([&] { return waits.load(); });
    assert(!Lock(&m) && !Unlock(&m) && !CondDestroy(&gone));
    waiter.join();
#endif
}

/// Threads whose time runs out after the broadcast and before the unlock were woken, not late.
void WokenInTime() {
    Mutex m{Normal};
    Cond c;
    const auto start = Clock::now();
    Waiters waiters{m, c, 3, 200000};
    waiters.Waiting();
    assert(!Broadcast(&c));
    const bool in_time = Clock::now() - start < 190ms;
    std::this_thread::sleep_for(250ms);
    assert((waiters.out == 0 || !in_time) && !Unlock(&m));
    Until([&] { return waiters.out == 3; });
    assert(waiters.late == 0 || !in_time);
}

/// Threads of both kinds wait, and every kind of wake reaches them all.
void SwitchedWhileAsleep() {
    Mutex m{ErrorCheck};
    Cond c;
    for (int i = 0; i < 4; ++i) {
        Gow3Ab::cond_list = true;
        Waiters listed{m, c, 2};
        listed.Waiting();
        assert(!Unlock(&m));
        Gow3Ab::cond_list = false;
        Waiters others{m, c, 2};
        others.Waiting();
        Gow3Ab::cond_list = i & 1;
        for (int n = i & 2 ? 4 : 1; n; --n) {
            assert(!(i & 2 ? Signal(&c) : Broadcast(&c)));
        }
        assert(!Unlock(&m));
    }
}

/// Threads count up two plain numbers under the lock, however they got it: none is lost, and they never differ.
void OneAtATime(int type, int rounds) {
    Mutex m{type};
    long first = 0, second = 0;
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < rounds; ++i) {
                switch ((i + t) % 4) {
                case 0:
                    while (TryLock(&m)) {
                        std::this_thread::yield();
                    }
                    break;
                case 1:
                    while (TimedLock(&m, 500)) {
                    }
                    break;
                default:
                    assert(!Lock(&m));
                }
                assert(first == second);
                ++first;
                if (i % 64 == 0) {
                    std::this_thread::yield();
                }
                ++second;
                assert(!Unlock(&m));
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    assert(first == 8l * rounds && second == first);
}

/// The way the game's job system works: jobs are counted under one lock, sleeping workers wait with another one, and a
/// job is pushed and broadcast with both held. Some workers wait without a time limit: a lost wake stops the test.
void Jobs(int type, int jobs, bool switch_around) {
    Mutex m{type}, idle{type == Normal ? Normal : ErrorCheck};
    Cond c;
    int ready = 0, asleep = 0; // guarded by m and idle
    std::atomic<int> done{0}, pushed{0};
    std::atomic<bool> stop{false};
    std::vector<std::thread> workers;
    for (int t = 0; t < 6; ++t) {
        workers.emplace_back([&, t] {
            for (;;) {
                assert(!Lock(&m));
                const bool mine = ready > 0;
                ready -= mine;
                assert(!Unlock(&m));
                if (mine) {
                    ++done;
                    continue;
                }
                assert(!Lock(&idle));
                if (stop) {
                    assert(!Unlock(&idle));
                    return;
                }
                if (done.load() == pushed.load()) {
                    ++asleep;
                    const int32_t e = t % 2 ? TimedWait(&c, &idle, 100 + 400 * t) : Wait(&c, &idle);
                    --asleep;
                    assert(!e || (t % 2 && e == TimedOut));
                }
                assert(!Unlock(&idle));
            }
        });
    }
    std::thread switches{[&] {
        for (int i = 0; switch_around && !stop; ++i) {
            Gow3Ab::cond_list = i & 1;
            std::this_thread::sleep_for(200us);
        }
    }};
    for (int i = 0; i < jobs; ++i) {
        assert(!Lock(&m));
        assert(!Lock(&idle)); // `pushed` changes under the sleepers' lock, so a worker sees it or gets the wake
        ++ready;
        ++pushed;
        if (i % 3) {
            assert(!Broadcast(&c));
        }
        assert(!Unlock(&idle));
        assert(!Unlock(&m));
        if (i % 3 == 0) {
            assert(!Broadcast(&c));
        }
        if (i % 4) { // give the workers time to fall asleep
            Until([&] { return done > i - 2; });
        }
    }
    Until([&] { return done == jobs; });
    assert(!Lock(&idle));
    stop = true;
    assert(!Broadcast(&c) && !Unlock(&idle));
    for (auto& worker : workers) {
        worker.join();
    }
    switches.join();
    assert(ready == 0 && asleep == 0);
}

/// Waits whose time runs out just when a wake comes: every one returns, and with one of the two answers.
void ShortWaits(int type) {
    Mutex m{type};
    Cond c;
    std::atomic<bool> stop{false};
    std::atomic<int> woken{0}, late{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            while (!stop) {
                assert(!Lock(&m));
                const int32_t e = TimedWait(&c, &m, 1000);
                assert(!Unlock(&m));
                assert(!e || e == TimedOut);
                ++(e ? late : woken);
            }
            assert(!Lock(&m)); // nobody wakes any more, and no wake of before is left over
            const auto start = Clock::now();
            const int32_t e = TimedWait(&c, &m, 5000);
            assert(e == TimedOut || Clock::now() - start >= 3ms || !OneForOne());
            assert(!Unlock(&m));
        });
    }
    for (int i = 0; i < 40; ++i) {
        assert(!Lock(&m));
        assert(!(i % 5 ? Broadcast(&c) : Signal(&c)));
        Spin(i * 370 % 1500);
        assert(!Unlock(&m));
        Spin(i * 530 % 900);
    }
    stop = true;
    for (auto& thread : threads) {
        thread.join();
    }
    assert(woken + late > 0);
}

/// Wakes at any moment by threads that do not hold the mutex, also while a thread is about to fall asleep.
void WakesWithoutTheMutex() {
    Mutex m{ErrorCheck};
    Cond c;
    std::atomic<bool> stop{false};
    std::atomic<int> waits{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            while (!stop) {
                assert(!Lock(&m));
                const int32_t e = TimedWait(&c, &m, 2000);
                assert((!e || e == TimedOut) && !Unlock(&m));
                ++waits;
            }
        });
    }
    for (int i = 0; waits < 4000; ++i) {
        assert(!(i % 3 ? Broadcast(&c) : Signal(&c)));
        if (i % 1024 == 0) {
            std::this_thread::yield();
        }
    }
    stop = true;
    for (auto& thread : threads) {
        thread.join();
    }
}

/// The list itself: the order of its threads, two variables that share one, and leaving it from every place.
void ListOrder() {
#ifdef _WIN32
    SleeperList list;
    const int a = 0, b = 0;
    volatile int seq = 0;
    Sleeper s[6];
    for (int i = 0; i < 6; ++i) {
        s[i] = {nullptr, i % 2 ? &b : &a, nullptr};
        assert(list.add(s[i], seq, 0));
    }
    Sleeper* taken = list.take(&a, seq, false);
    assert(taken == &s[0] && !taken->next && !list.remove(s[0]));
    assert(!list.add(s[0], seq, 0)); // that wake came since the look
    assert(list.remove(s[5]) && !list.remove(s[5]) && list.add(s[0], seq, 1));
    taken = list.take(&a, seq, true);
    assert(taken == &s[2] && s[2].next == &s[4] && s[4].next == &s[0] && !s[0].next && !list.take(&a, seq, true));
    taken = list.take(&b, seq, true);
    assert(taken == &s[1] && s[1].next == &s[3] && !s[3].next && !list.take(&b, seq, true));
#endif
}

/// A wake right after a thread's look at the variable's number, before, while or after the thread comes into the list:
/// it always goes on.
void LateWakes() {
#ifdef _WIN32
    SleeperList list;
    volatile int seq = 0;
    std::atomic<int> looked{0}, rounds{0};
    int late = 0;
    std::thread sleeper{[&] {
        SleepEvent event;
        for (int i = 1; i <= 20000; ++i) {
            const int seen = __atomic_load_n(&seq, __ATOMIC_ACQUIRE);
            looked = i;
            for (int n = i % 64; n; --n) {
                std::atomic_signal_fence(std::memory_order_seq_cst);
            }
            Sleeper me{nullptr, &list, &event};
            if (list.add(me, seq, seen)) {
                assert(event.wait(INFINITE)); // for ever if the wake missed it: main's watch ends the test
            } else {
                ++late;
            }
            rounds = i;
        }
    }};
    for (int i = 1; i <= 20000; ++i) {
        while (looked < i) {
        }
        wake_sleepers(list.take(&list, seq, i & 1));
        Until([&] { return rounds >= i; }); // more: the wake took the thread's next sleep
    }
    sleeper.join();
    assert(!list.take(&list, seq, true));
    std::printf("late wakes: %d of 20000 before the list\n", late);
#endif
}

} // namespace

int main() {
#ifdef _WIN32
    timeBeginPeriod(1); // as the runtime
#endif
    std::mutex lock;
    std::condition_variable finished;
    bool done = false;
    std::thread watch{[&] {
        std::unique_lock guard{lock};
        if (!finished.wait_for(guard, 120s, [&] { return done; })) {
            std::fputs("a thread still sleeps: a wake was lost\n", stderr);
            std::_Exit(1);
        }
    }};
    for (bool list : {false, true}) {
        Gow3Ab::cond_list = list;
        StaticHandles();
        WokenInTime();
        for (int type : {ErrorCheck, Recursive, Normal, Adaptive}) {
            Answers(type);
            Wakes(type);
            Timeouts(type);
            OneAtATime(type, 400);
            Jobs(type, 800, false);
            ShortWaits(type);
        }
        WakesWithoutTheMutex();
    }
    ListOrder();
    LateWakes();
    SwitchedWhileAsleep();
    for (int type : {ErrorCheck, Normal}) {
        Jobs(type, 5000, true);
    }
    {
        std::scoped_lock guard{lock};
        done = true;
    }
    finished.notify_one();
    watch.join();
#ifdef _WIN32
    std::puts("PASS: mutex answers, wakes, time limits and lost wakes, with the sleepers' list on, off and switched");
#else
    std::puts("PASS: mutex answers, wakes, time limits and lost wakes (the sleepers' list is for Windows only)");
#endif
}
