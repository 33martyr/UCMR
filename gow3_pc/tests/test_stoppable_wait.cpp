// Common::CondvarWaitStoppable (gpu/shadps4/common/polyfill_thread.h): the C++ library's own wait and the stand-in for
// libraries without stop tokens (Apple's older ones) answer the same.
#include "common/polyfill_thread.h"

#include <cassert>
#include <condition_variable>
#include <mutex>
#include <thread>

int main() {
    std::mutex mutex;
    std::condition_variable_any cv;

    // The condition holds at once: it is asked once, and what it would say afterwards does not matter.
    {
        std::unique_lock lock{mutex};
        std::stop_source stop;
        int asked = 0;
        assert(Common::CondvarWaitStoppable(cv, lock, stop.get_token(), [&] { return ++asked == 1; }));
        assert(asked == 1);
    }
    // It holds after a wake-up: the wait ends with that answer.
    {
        std::stop_source stop;
        bool ready = false;
        int held = 0;
        std::unique_lock lock{mutex};
        std::thread waker{[&] {
            {
                std::scoped_lock inner{mutex};
                ready = true;
            }
            cv.notify_all();
        }};
        assert(Common::CondvarWaitStoppable(cv, lock, stop.get_token(), [&] { return ready && ++held == 1; }));
        assert(held == 1);
        lock.unlock();
        waker.join();
    }
    // A stop ends the wait; the answer is the condition's then.
    for (const bool answer : {false, true}) {
        std::stop_source stop;
        std::unique_lock lock{mutex};
        std::thread stopper{[&] { stop.request_stop(); }};
        const auto token = stop.get_token();
        assert(Common::CondvarWaitStoppable(cv, lock, stop.get_token(),
                                            [&] { return answer && token.stop_requested(); }) == answer);
        lock.unlock();
        stopper.join();
    }
}
