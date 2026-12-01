#include "gow3_toast.h"

#include <algorithm>
#include <cstdio>

#include "../../src/uncharted_toast.h"

namespace Gow3Toast {

static_assert(MaxBytes == UNCHARTED_TOAST_MAX_BYTES);

std::string Clean(std::string_view text) {
    std::string out;
    out.reserve(std::min(text.size(), MaxBytes));
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '\n' || c == '\r' || c == '\t') {
            out += ' ';
        } else if (byte >= 0x20 && byte != 0x7f) {
            out += c;
        }
    }
    // no spaces at the ends (a text of only line breaks is nothing to show)
    const std::size_t first = out.find_first_not_of(' ');
    if (first == std::string::npos) {
        return {};
    }
    out.erase(out.find_last_not_of(' ') + 1);
    out.erase(0, first);
    if (out.size() <= MaxBytes) {
        return out;
    }
    // room for "...", then back to the start of a UTF-8 code point
    std::size_t cut = MaxBytes - 3;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    out.resize(cut);
    out += "...";
    return out;
}

void Queue::Push(std::string_view text) {
    std::string clean = Clean(text);
    if (clean.empty()) {
        return;
    }
    std::scoped_lock lock{mutex};
    if (waiting.size() >= MaxWaiting) {
        waiting.pop_front();
    }
    waiting.push_back(std::move(clean));
}

std::vector<Shown> Queue::Current(Clock::time_point now) {
    std::scoped_lock lock{mutex};
    const auto age = [&](const Item& item) { return std::chrono::duration<float>(now - item.shown).count(); };
    while (!shown.empty() && age(shown.front()) >= ShowSeconds) {
        shown.pop_front();
    }
    while (shown.size() < MaxShown && !waiting.empty()) {
        shown.push_back(Item{std::move(waiting.front()), now});
        waiting.pop_front();
    }
    std::vector<Shown> out;
    out.reserve(shown.size());
    for (auto it = shown.rbegin(); it != shown.rend(); ++it) {
        const float t = age(*it);
        const float alpha = std::clamp(std::min(t / FadeInSeconds, (ShowSeconds - t) / FadeOutSeconds), 0.0f, 1.0f);
        out.push_back(Shown{it->text, alpha});
    }
    return out;
}

bool Queue::Active() {
    std::scoped_lock lock{mutex};
    return !shown.empty() || !waiting.empty();
}

Queue& Global() {
    static Queue queue;
    return queue;
}

} // namespace Gow3Toast

extern "C" UNCHARTED_TOAST_EXPORT void uncharted_toast(const char* utf8_text) {
    if (!utf8_text) {
        return;
    }
    const std::string text = Gow3Toast::Clean(utf8_text);
    if (text.empty()) {
        return;
    }
    std::printf("Toast: %s\n", text.c_str());
    std::fflush(stdout);
    Gow3Toast::Global().Push(text);
}
