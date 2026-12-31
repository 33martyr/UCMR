// u3_online_api.cpp - the entry points of the online library (private source): u3_online.dll on Windows, u3_online.so on
// Linux, u3_online.dylib on macOS. The launcher loads it into its own process (launcher-qt/native/core.cpp); the imports
// load it for the game-data downloads. It links u3_online.cpp (the account client), online_section.cpp (the online
// section), the downloads (fetch_*.cpp) and BearSSL (tls_bearssl.c).
//
// u3_online_call(request) takes one request, a JSON object (UTF-8), and returns its reply as a JSON text that the caller
// gives back with u3_online_free (which wipes it: hand-off replies carry secrets). A text that is not a JSON object, or
// names no known "op", gets {"error": "..."}.
//   {"op":"hello"}                                            -> {"abi":2,"games":["u3","u2","tlou"]}
//   {"op":"open","user_dir":"<utf-8 path>","state":{"dns":"...","direct":bool}}   -> {"ok":true} / {"ok":false}
//   {"op":"tick","host":{"game_alive":bool,"game":"u1"|"u2"|"u3"|"tlou"}}               -> {"out":{"config":{...}}}
//   {"op":"page","game":"u3"|"u2"|"tlou"}                            -> {"out":[...page nodes...]}
//   {"op":"act","game":"u3"|"u2"|"tlou","id":"online:...","kind":"...","value":<json>,"host":{...}}   -> {"out":{"config":{...}}}
//        game: the MULTIPLAYER page the action came from
//   {"op":"handoff","game":"u3"|"u2"|"tlou","host":{...}}            -> {"out":{"set":{...},"unset":[...]}}   (secret values)
// u3_online_end(): the launcher is closing (its window is gone). A game linked through a session's relay right now keeps
// its session: this keeps ticking (game_alive true) until no link is left, then ends every session and returns. With
// nothing linked it returns at once.
// u3_online_fetch(argc, argv, line, ctx): the imports' game-data download, argv[0] "--fetch-game-data" (Uncharted 3's PS3
// game data, fetch_data.cpp) or "--fetch-game-data-u2" (fetch_data_u2.cpp), then their arguments (UTF-8); every progress
// line goes to line(text, ctx); returns the download's exit code. Nothing here logs.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define U3O_EXPORT extern "C" __declspec(dllexport)
#else
#include "online_port.h"
#define U3O_EXPORT extern "C" __attribute__((visibility("default")))
#endif

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "fetch_data.h"
#include "json.h"
#include "online_section.h"

namespace {

using json::Value;

std::mutex g_m;                   // one request at a time
std::string g_last_game = "u3";   // the last "game" the launcher ticked with (for the ticks after it is gone)

// wipes every string in v (the hand-off's secrets)
void wipe_value(Value &v) {
    if (!v.s.empty()) SecureZeroMemory(&v.s[0], v.s.size());
    for (auto &i : v.items) wipe_value(i);
    for (auto &f : v.fields) wipe_value(f.second);
}

Value error(const char *text) {
    Value e = Value::object();
    e.set("error", Value::text(text));
    return e;
}
Value ok(bool v) {
    Value r = Value::object();
    r.set("ok", Value::boolean(v));
    return r;
}
Value out(Value v) {
    Value r = Value::object();
    r.set("out", std::move(v));
    return r;
}

std::string text(const Value &m, const char *key) {
    const Value *v = m.get(key);
    return v && v->kind == Value::String ? v->s : "";
}
const Value &field(const Value &m, const char *key) {
    static const Value none = Value::object();
    const Value *v = m.get(key);
    return v ? *v : none;
}

std::wstring wide(const std::string &s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

void note_game(const Value &host) {
    const std::string game = text(host, "game");
    if (!game.empty()) g_last_game = game;
}

// one request; *secret: the reply carries secrets
Value handle_request(const Value &m, bool *secret) {
    const std::string op = text(m, "op");
    if (op == "hello") {
        Value r = Value::object();
        r.set("abi", Value::integer(2));
        Value games;
        games.kind = Value::Array;
        games.items = {Value::text("u3"), Value::text("u2"), Value::text("tlou")};
        r.set("games", std::move(games));
        return r;
    }
    if (op == "open") return ok(online::open(wide(text(m, "user_dir")), field(m, "state")));
    if (op == "tick") {
        note_game(field(m, "host"));
        return out(online::tick(field(m, "host")));
    }
    if (op == "page") return out(online::page(text(m, "game")));
    if (op == "act") {
        note_game(field(m, "host"));
        const Value *value = m.get("value");
        return out(online::act(text(m, "game"), text(m, "id"), text(m, "kind"), value ? *value : Value::null(),
                               field(m, "host")));
    }
    if (op == "handoff") {
        note_game(field(m, "host"));
        *secret = true;
        return out(online::handoff(text(m, "game"), field(m, "host")));
    }
    return error("unknown op");
}

// Linux / macOS: a peer that closed its socket must not end the host process with SIGPIPE (a write fails instead)
void port_init() {
#ifndef _WIN32
    static std::once_flag once;
    std::call_once(once, [] { online_port_init(); });
#endif
}

// a reply as a C string the caller frees with u3_online_free
char *give(const Value &v) {
    std::string line = json::dump(v, false);
    char *r = (char *)std::malloc(line.size() + 1);
    if (r) std::memcpy(r, line.c_str(), line.size() + 1);
    if (!line.empty()) SecureZeroMemory(&line[0], line.size());
    return r;
}

}  // namespace

U3O_EXPORT char *u3_online_call(const char *request) {
    port_init();
    std::lock_guard<std::mutex> l(g_m);
    Value m;
    if (!request || !json::parse(request, m) || !m.is_object()) {
        wipe_value(m);
        return give(error("not a JSON object"));
    }
    bool secret = false;
    Value r = handle_request(m, &secret);   // typed passwords come in act requests
    wipe_value(m);
    char *reply = give(r);
    if (secret) wipe_value(r);
    return reply;
}

U3O_EXPORT void u3_online_free(char *reply) {
    if (!reply) return;
    SecureZeroMemory(reply, std::strlen(reply));
    std::free(reply);
}

U3O_EXPORT void u3_online_end(void) {
    std::lock_guard<std::mutex> l(g_m);
    // a linked game keeps its session until it leaves (a short grace covers a link being replaced)
    online::linger();
    Value host = Value::object();
    host.set("game_alive", Value::boolean(true));
    host.set("game", Value::text(g_last_game));
    long long unlinked_since = 0;
    while (online::linked()) {   // nothing linked: the end at once
        for (;;) {
            online::tick(host);
            const long long now = (long long)GetTickCount64();
            if (online::linked()) unlinked_since = 0;
            else if (!unlinked_since) unlinked_since = now;
            if (unlinked_since && now - unlinked_since >= 1000) break;
            Sleep(200);
        }
    }
    online::close();
}

U3O_EXPORT int u3_online_fetch(int argc, const char *const *argv, void (*line)(const char *, void *), void *ctx) {
    if (argc < 1 || !argv || !argv[0]) return 2;
    port_init();
    std::vector<std::wstring> w;
    for (int i = 0; i < argc; i++) w.push_back(wide(argv[i] ? argv[i] : ""));
    std::vector<wchar_t *> wv;
    for (auto &s : w) wv.push_back(s.empty() ? (wchar_t *)L"" : &s[0]);
    wv.push_back(nullptr);
    const std::string mode = argv[0];
    if (mode == "--fetch-game-data") return fetch_game_data(argc, wv.data(), line, ctx);
    if (mode == "--fetch-game-data-u2") return fetch_game_data_u2(argc, wv.data(), line, ctx);
    if (line) line("error unknown download", ctx);
    return 2;
}
