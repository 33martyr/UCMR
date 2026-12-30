// per_game_test.cpp - the online library plays on one server only, and each game has its own RPCN account there (no server
// needed):
//   per_game_test <u3_online library>
// The library runs with its own temporary settings folder, two saved logins whose passwords are no DPAPI blobs (nothing
// can sign in) and DNS addresses that are not community servers (their check answers at once, without the network).
// 1. the settings of a launcher that played on other servers (its own DNS list, server list, servers and logins there):
//    none of it is used, the page offers no way to another server, and the requests that did are ignored;
// 2. an account picked on one game's page changes only that game's; the same pick on both share one login;
// 3. a login both games use, renamed on one page, moves both; deleted, both use the server's default again.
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
#include "../reloaded_server.h"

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

// the launcher's side: the DNS it names for each game
static const std::string launcher_u3 = "10.0.0.1", launcher_u2 = "10.0.0.2";
static const std::string SERVER = std::string(RELOADED_SERVER_IP) + ":" + std::to_string(RELOADED_RPCN_PORT);
static Value host() {
    return obj({{"game_alive", Value::boolean(false)}, {"game", text("u3")}, {"dns", text(launcher_u3)},
                {"dns_u2", text(launcher_u2)}});
}
// a reply's launcher settings to change: the library never changes the launcher's DNS
static void check_config(const Value &reply) {
    const Value *out = reply.get("out");
    const Value *c = out ? out->get("config") : nullptr;
    CHECK(c && c->is_object() && c->fields.empty());
}
static void tick() { check_config(request(obj({{"op", text("tick")}, {"host", host()}}))); }
static void act(const std::string &game, const std::string &id, const std::string &kind, const Value &value) {
    check_config(request(obj({{"op", text("act")}, {"game", text(game)}, {"id", text(id)}, {"kind", text(kind)},
                              {"value", value}, {"host", host()}})));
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
static bool on_page(const std::string &game, const std::string &id) {
    const Value page = request(obj({{"op", text("page")}, {"game", text(game)}}));
    const Value *out = page.get("out");
    return out && find(*out, id);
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
    const Value *u = m ? m->get(SERVER) : nullptr;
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
    if (argc != 2) {
        std::printf("usage: per_game_test <u3_online library>\n");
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
    {   // two saved logins on our server, and what a launcher on other servers left there
        std::ofstream f(dir + "/u3-online.json", std::ios::binary);
        f << "{\"version\":2,\"dns\":\"10.0.0.8\",\"dns_u2\":\"10.0.0.9\",\"dns_list\":[\"10.0.0.8\",\"10.0.0.9\"],"
             "\"user\":\"foreign\",\"password\":\"dpapi:AAAA\",\"connect\":false,"
             "\"server_list\":[{\"name\":\"Other\",\"host\":\"192.0.2.1\"}],\"servers\":{\"u3\":\"192.0.2.1\",\"u2\":\"192.0.2.1\"},"
             "\"accounts\":{\"" << SERVER << "\":{\"connect\":false}},"
             "\"logins\":{\"official\":{\"default\":\"foreign\",\"list\":[{\"user\":\"foreign\",\"password\":\"dpapi:AAAA\"}]},"
             "\"192.0.2.1:31313\":{\"default\":\"other\",\"list\":[{\"user\":\"other\",\"password\":\"dpapi:AAAA\"}]},"
             "\"" << SERVER << "\":{\"default\":\"alpha\",\"list\":["
             "{\"user\":\"alpha\",\"password\":\"dpapi:AAAA\",\"connect\":false},"
             "{\"user\":\"beta\",\"password\":\"dpapi:AAAA\",\"connect\":false}]}}}";
    }
    CHECK(load(argv[1]));
    Value st = obj({{"dns", text(launcher_u3)}, {"dns_u2", text(launcher_u2)}, {"direct", Value::boolean(false)}});
    {
        const Value r = request(obj({{"op", text("open")}, {"user_dir", text(dir)}, {"state", st}}));
        const Value *ok = r.get("ok");
        CHECK(ok && ok->kind == Value::Bool && ok->b);
    }

    // 1. only our server: the accounts are the ones there, nothing on the page leads to another server or DNS, and the
    //    requests of the pages before change nothing
    tick();
    act("u2", "online:dns_saved", "dropdown", text("10.0.0.9"));
    act("u3", "online:field:dns", "entry", text("10.0.0.9"));
    act("u3", "online:field:dns", "enter", Value::null());
    act("u3", "online:server", "dropdown", text("192.0.2.1:31313"));
    act("u3", "online:field:server_host", "entry", text("192.0.2.1"));
    act("u3", "online:server_save", "button", Value::null());
    act("u3", "online:server_import_go", "button", Value::null());
    tick();
    for (const char *game : {"u3", "u2"}) {
        CHECK(on_page(game, "online:status:dns"));
        for (const char *id : {"online:field:dns", "online:dns_saved", "online:dns_save", "online:server", "online:server_add",
                               "online:server_import"})
            CHECK(!on_page(game, id));
    }

    // 2. accounts: both start on the default; Uncharted 2 picks beta, Uncharted 3 keeps alpha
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

    // 3. beta renamed to gamma on Uncharted 3's page (edit form, password typed again): both games move with it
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
        // the logins of other servers stay in the file, untouched
        const Value *l = s.get("logins");
        CHECK(l && l->get("official") && l->get("192.0.2.1:31313"));
        CHECK(s.get("user") && s.get("user")->s == "foreign");
    }

    end_fn();
#ifdef _WIN32
    DeleteFileA((dir + "\\u3-online.json").c_str());
    RemoveDirectoryA(dir.c_str());
#endif
    std::printf("per-game online settings: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
