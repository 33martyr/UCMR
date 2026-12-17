// per_game_test.cpp - each game's own Community DNS and RPCN account in the online library (no server needed):
//   per_game_test <u3_online library> [own-u2]
// The library runs with its own temporary settings folder, two saved logins whose passwords are no DPAPI blobs (nothing
// can sign in) and DNS addresses that are not community servers (their check answers at once, without the network).
// 1. first open: Uncharted 2 starts from the DNS it used before and the launcher gets it as u2mp_dns; the launcher's
//    older empty value, reported once more before it applied ours, does not empty the box;
// 2. a DNS picked on Uncharted 2's page changes only u2mp_dns and Uncharted 2's box;
// 3. an account picked on one game's page changes only that game's; the same pick on both share one login;
// 4. a login both games use, renamed on one page, moves both; deleted, both use the server's default again.
// own-u2: the launcher already has a DNS of Uncharted 2's own (u2mp_dns, kept from its setup or the launcher's
// migration): Uncharted 2's box starts from it, Uncharted 3's from the shared one.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "../json.h"

using json::Value;

static int failed = 0, checks = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        ++checks;                                                             \
        if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } \
    } while (0)

static char *(*call_fn)(const char *) = nullptr;
static void (*free_fn)(char *) = nullptr;
static void (*end_fn)(void) = nullptr;

static bool load(const char *path) {
#ifdef _WIN32
    HMODULE m = LoadLibraryA(path);
    auto sym = [&](const char *n) { return (void *)GetProcAddress(m, n); };
#else
    void *m = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    auto sym = [&](const char *n) { return dlsym(m, n); };
#endif
    if (!m) return false;
    call_fn = (char *(*)(const char *))sym("u3_online_call");
    free_fn = (void (*)(char *))sym("u3_online_free");
    end_fn = (void (*)(void))sym("u3_online_end");
    return call_fn && free_fn && end_fn;
}

static Value request(const Value &req) {
    char *r = call_fn(json::dump(req, false).c_str());
    Value out;
    if (r) json::parse(r, out);
    free_fn(r);
    return out;
}
static Value obj(std::initializer_list<std::pair<const char *, Value>> fields) {
    Value o = Value::object();
    for (auto &f : fields) o.set(f.first, f.second);
    return o;
}
static Value text(const std::string &s) { return Value::text(s); }

// the launcher's side: its two DNS settings, as the launcher would report them
static std::string launcher_u3 = "", launcher_u2 = "";
static Value host() {
    return obj({{"game_alive", Value::boolean(false)}, {"game", text("u3")}, {"dns", text(launcher_u3)},
                {"dns_u2", text(launcher_u2)}});
}
// a reply's launcher settings to change (as the launcher's online_apply takes them); `apply` false: not applied yet
static Value config_of(const Value &reply) {
    const Value *out = reply.get("out");
    const Value *c = out ? out->get("config") : nullptr;
    return c ? *c : Value::object();
}
static void apply(const Value &config) {
    if (const Value *v = config.get("u3mp_dns")) launcher_u3 = v->s;
    if (const Value *v = config.get("u2mp_dns")) launcher_u2 = v->s;
}
static Value tick(bool applied = true) {
    Value c = config_of(request(obj({{"op", text("tick")}, {"host", host()}})));
    if (applied) apply(c);
    return c;
}
static Value act(const std::string &game, const std::string &id, const std::string &kind, const Value &value) {
    Value c = config_of(request(obj({{"op", text("act")}, {"game", text(game)}, {"id", text(id)}, {"kind", text(kind)},
                                     {"value", value}, {"host", host()}})));
    apply(c);
    return c;
}

// the "v" of the node `id` on a game's page ("" if none)
static const Value *find(const Value &n, const std::string &id) {
    if (n.kind == Value::Object) {
        if (const Value *i = n.get("id"))
            if (i->kind == Value::String && i->s == id) return &n;
        for (auto &f : n.fields)
            if (const Value *r = find(f.second, id)) return r;
    } else if (n.kind == Value::Array) {
        for (auto &i : n.items)
            if (const Value *r = find(i, id)) return r;
    }
    return nullptr;
}
static std::string shown(const std::string &game, const std::string &id) {
    const Value page = request(obj({{"op", text("page")}, {"game", text(game)}}));
    const Value *out = page.get("out");
    const Value *n = out ? find(*out, id) : nullptr;
    const Value *v = n ? n->get("v") : nullptr;
    return v && v->kind == Value::String ? v->s : "";
}
static Value settings_file(const std::string &dir) {
    std::ifstream f(dir + "/u3-online.json", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    Value s;
    json::parse(ss.str(), s);
    return s;
}
static std::string picked(const Value &s, const char *game) {
    const Value *gl = s.get("game_logins");
    const Value *m = gl ? gl->get(game) : nullptr;
    const Value *u = m ? m->get("official") : nullptr;
    return u && u->kind == Value::String ? u->s : "";
}
static void wait_ticks(int n) {
    for (int i = 0; i < n; ++i) {
        tick();
#ifdef _WIN32
        Sleep(30);
#else
        usleep(30000);
#endif
    }
}

int main(int argc, char **argv) {
    const bool own_u2 = argc == 3 && std::string(argv[2]) == "own-u2";
    if (argc != 2 && !own_u2) {
        std::printf("usage: per_game_test <u3_online library> [own-u2]\n");
        return 2;
    }
#ifdef _WIN32
    char tmp[MAX_PATH];
    GetTempPathA(sizeof tmp, tmp);
    const std::string dir = std::string(tmp) + "per_game_test_" + std::to_string(GetCurrentProcessId());
    CreateDirectoryA(dir.c_str(), nullptr);
#else
    const std::string dir = "/tmp/per_game_test_" + std::to_string(getpid());
    mkdir(dir.c_str(), 0700);
#endif
    {   // two saved logins on the official server that never sign in, the shared DNS 10.0.0.1, both addresses saved
        std::ofstream f(dir + "/u3-online.json", std::ios::binary);
        f << "{\"version\":2,\"dns\":\"10.0.0.1\",\"dns_list\":[\"10.0.0.1\",\"10.0.0.2\"],\"connect\":false,"
             "\"logins\":{\"official\":{\"default\":\"alpha\",\"list\":["
             "{\"user\":\"alpha\",\"password\":\"dpapi:AAAA\",\"connect\":false},"
             "{\"user\":\"beta\",\"password\":\"dpapi:AAAA\",\"connect\":false}]}}}";
    }
    CHECK(load(argv[1]));
    launcher_u3 = "10.0.0.1";   // the launcher had only Uncharted 3's (u2mp_dns empty: Uncharted 2 used the shared one)
    if (own_u2) launcher_u2 = "10.0.0.2";   // or one of Uncharted 2's own
    Value st = obj({{"dns", text(launcher_u3)}, {"dns_u2", text(launcher_u2)}, {"direct", Value::boolean(false)}});
    {
        const Value r = request(obj({{"op", text("open")}, {"user_dir", text(dir)}, {"state", st}}));
        const Value *ok = r.get("ok");
        CHECK(ok && ok->kind == Value::Bool && ok->b);
    }

    if (own_u2) {   // Uncharted 2 keeps its own, the launcher is told nothing new, Uncharted 3 has the shared one
        const Value first = tick();
        CHECK(!first.get("u2mp_dns") && !first.get("u3mp_dns"));
        CHECK(shown("u2", "online:field:dns") == "10.0.0.2");
        CHECK(shown("u3", "online:field:dns") == "10.0.0.1");
        CHECK(settings_file(dir).get("dns_u2") && settings_file(dir).get("dns_u2")->s == "10.0.0.2");
        CHECK(settings_file(dir).get("dns") && settings_file(dir).get("dns")->s == "10.0.0.1");
        end_fn();
#ifdef _WIN32
        DeleteFileA((dir + "\\u3-online.json").c_str());
        RemoveDirectoryA(dir.c_str());
#endif
        std::printf("per-game online settings (own Uncharted 2 DNS): %d checks, %d failed\n", checks, failed);
        return failed ? 1 : 0;
    }

    // 1. the first tick hands the launcher Uncharted 2's own DNS; its old empty value, reported once more, changes nothing
    const Value first = tick(false);
    CHECK(first.get("u2mp_dns") && first.get("u2mp_dns")->s == "10.0.0.1");
    tick(false);   // the launcher has not applied it yet: it still says ""
    CHECK(shown("u2", "online:field:dns") == "10.0.0.1");
    apply(first);
    tick();
    CHECK(shown("u2", "online:field:dns") == "10.0.0.1");
    CHECK(shown("u3", "online:field:dns") == "10.0.0.1");
    CHECK(settings_file(dir).get("dns_u2") && settings_file(dir).get("dns_u2")->s == "10.0.0.1");

    // 2. another DNS for Uncharted 2 only
    const Value picked_dns = act("u2", "online:dns_saved", "dropdown", text("10.0.0.2"));
    CHECK(picked_dns.get("u2mp_dns") && picked_dns.get("u2mp_dns")->s == "10.0.0.2");
    CHECK(!picked_dns.get("u3mp_dns"));
    tick();
    CHECK(shown("u2", "online:field:dns") == "10.0.0.2");
    CHECK(shown("u3", "online:field:dns") == "10.0.0.1");
    CHECK(launcher_u3 == "10.0.0.1" && launcher_u2 == "10.0.0.2");
    {
        const Value s = settings_file(dir);
        CHECK(s.get("dns") && s.get("dns")->s == "10.0.0.1");
        CHECK(s.get("dns_u2") && s.get("dns_u2")->s == "10.0.0.2");
    }
    // the launcher's own Uncharted 3 box changes: only Uncharted 3's follows
    launcher_u3 = "10.0.0.2";
    tick();
    CHECK(shown("u3", "online:field:dns") == "10.0.0.2");
    CHECK(shown("u2", "online:field:dns") == "10.0.0.2");
    launcher_u3 = "10.0.0.1";
    tick();
    CHECK(shown("u3", "online:field:dns") == "10.0.0.1");
    CHECK(shown("u2", "online:field:dns") == "10.0.0.2");

    // 3. accounts: both start on the default; Uncharted 2 picks beta, Uncharted 3 keeps alpha
    CHECK(shown("u3", "online:account") == "alpha");
    CHECK(shown("u2", "online:account") == "alpha");
    act("u2", "online:account", "dropdown", text("beta"));
    CHECK(shown("u2", "online:account") == "beta");
    CHECK(shown("u3", "online:account") == "alpha");
    {
        const Value s = settings_file(dir);
        CHECK(picked(s, "u2") == "beta");
        CHECK(picked(s, "u3") == "alpha");   // pinned: a later default change does not move it
    }
    act("u3", "online:account", "dropdown", text("beta"));   // both on beta: one login
    CHECK(shown("u3", "online:account") == "beta");
    CHECK(shown("u2", "online:account") == "beta");

    // 4. beta renamed to gamma on Uncharted 3's page (edit form, password typed again): both games move with it
    act("u3", "online:account_edit", "button", Value::null());
    act("u3", "online:field:user", "entry", text("gamma"));
    act("u3", "online:field:pass", "entry", text("secret12"));
    act("u3", "online:save", "button", Value::null());
    for (int i = 0; i < 100 && shown("u3", "online:account") != "gamma"; ++i) wait_ticks(1);   // the password thread
    CHECK(shown("u3", "online:account") == "gamma");
    CHECK(shown("u2", "online:account") == "gamma");
    {
        const Value s = settings_file(dir);
        CHECK(picked(s, "u3") == "gamma");
        CHECK(picked(s, "u2") == "gamma");
    }
    // deleted on Uncharted 2's page (twice): both use the default, alpha, again
    act("u2", "online:account_delete", "button", Value::null());
    act("u2", "online:account_delete", "button", Value::null());
    CHECK(shown("u2", "online:account") == "alpha");
    CHECK(shown("u3", "online:account") == "alpha");
    {
        const Value s = settings_file(dir);
        CHECK(picked(s, "u3").empty());
        CHECK(picked(s, "u2").empty());
    }

    end_fn();
#ifdef _WIN32
    DeleteFileA((dir + "\\u3-online.json").c_str());
    RemoveDirectoryA(dir.c_str());
#endif
    std::printf("per-game online settings: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
