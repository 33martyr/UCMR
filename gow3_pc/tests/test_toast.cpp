// The notification queue (gpu/shim/gow3_toast.h): show time and fade, at most three at once with the newest on
// top, waiting ones, cut texts, and uncharted_toast reaching the runtime's queue. No window or ImGui needed:
// ninja -C out/gpu toast-test
#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>

#include "gow3_toast.h"
#include "../src/uncharted_toast.h"

using namespace std::chrono_literals;
using Gow3Toast::Clock;

int main() {
    // texts: control bytes, line breaks, the cut at a UTF-8 boundary
    assert(Gow3Toast::Clean("Nate\nis online\x01") == "Nate is online");
    assert(Gow3Toast::Clean(std::string(Gow3Toast::MaxBytes, 'a')).size() == Gow3Toast::MaxBytes);
    {
        std::string long_text;
        while (long_text.size() < 400) long_text += "\xc3\xa9"; // é, two bytes each
        const std::string cut = Gow3Toast::Clean(long_text);
        assert(cut.size() <= Gow3Toast::MaxBytes);
        assert(cut.size() >= Gow3Toast::MaxBytes - 4);
        assert(cut.substr(cut.size() - 3) == "...");
        assert((cut.size() - 3) % 2 == 0); // no half code point before the dots
    }

    Gow3Toast::Queue q;
    const Clock::time_point t0{};
    assert(!q.Active() && q.Current(t0).empty());
    q.Push("");
    q.Push("\n");
    assert(!q.Active()); // nothing to show is not queued

    // max three at once, newest on top, the others wait
    for (const char* name : {"one", "two", "three", "four", "five"}) q.Push(name);
    auto shown = q.Current(t0);
    assert(shown.size() == 3 && shown[0].text == "three" && shown[1].text == "two" && shown[2].text == "one");
    assert(shown[0].alpha == 0.0f); // fading in
    shown = q.Current(t0 + 1s);
    assert(shown.size() == 3 && shown[0].alpha == 1.0f);
    // the fade at the end
    shown = q.Current(t0 + 4800ms);
    assert(shown.size() == 3 && shown[0].alpha > 0.0f && shown[0].alpha < 1.0f);
    // after 5 s they leave and the waiting ones take their places, their time starting now
    shown = q.Current(t0 + 5s);
    assert(shown.size() == 2 && shown[0].text == "five" && shown[1].text == "four" && shown[0].alpha == 0.0f);
    q.Push("six");
    shown = q.Current(t0 + 6s);
    assert(shown.size() == 3 && shown[0].text == "six" && shown[2].text == "four" && shown[2].alpha == 1.0f);
    shown = q.Current(t0 + 10s);
    assert(shown.size() == 1 && shown[0].text == "six");
    assert(q.Current(t0 + 11s).empty() && !q.Active());

    // a burst: at most MaxWaiting wait, the oldest are dropped
    for (int i = 0; i < 100; ++i) q.Push(std::to_string(i));
    shown = q.Current(t0 + 20s);
    assert(shown.size() == 3 && shown[2].text == std::to_string(100 - Gow3Toast::MaxWaiting));

    // the C entry point fills the runtime's queue
    uncharted_toast(nullptr);
    assert(!Gow3Toast::Global().Active());
    uncharted_toast("Elena is online");
    assert(Gow3Toast::Global().Active());
    shown = Gow3Toast::Global().Current(Clock::now());
    assert(shown.size() == 1 && shown[0].text == "Elena is online");

    std::puts("toast-test ok");
    return 0;
}
