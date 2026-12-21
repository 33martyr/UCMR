// online_section.cpp - part of u3_online.dll (private source): the online section of the launcher's MULTIPLAYER
// pages, all of it here (until 0.10.70 it was u3_online.py, a Tk section; until the separate program, u3_online.dll's
// u3o_section_*). The launcher draws the page tree this returns (the same nodes as its other native pages) and sends
// each click and typed text back; it ticks about every 200 ms and asks for the game's environment before PLAY.
// u3_online_api.cpp turns the launcher's requests into the calls of online_section.h.
//
// Servers, as RPCS3's RPCN dialog has them: a list of servers (the Official RPCN Server, u3o_default_server, plus the
// player's own, added, deleted or imported from RPCS3's rpcn.yml). Each game (Uncharted 3, Uncharted 2) picks one. Games
// on the same server (host:port) share one account: one session (u3_online.cpp client), one sign-in, one friends list,
// one relay. A game on another server has its own session.
// Accounts: each server keeps any number of saved logins and a default one. The one picked on the page signs in (the
// default one when the launcher starts).
//
// Settings: <user_dir>/u3-online.json. dns, user names and connect in clear; the password in RPCN's derived form and the
// token only as Windows DPAPI blobs ("dpapi:" + base64; current user, the same entropy as u3_online.py).
//   "server_list": [{"name", "host": "host[:port]"}]        the player's servers (the official one is not stored)
//   "servers":     {"u3": "host[:port]", "u2": ...}          a game's server (missing = the official one)
//   "logins":      {"official" | "host:port": {"default": user, "list": [{"user", "password", "token"}]}}
//   "rpcs3_dir":   the folder the last RPCS3 import read (a path, nothing secret)
//   "dns_list":    ["a.b.c.d", ...] the player's saved DNS servers (picking one fills the DNS box, like an account)
//   "dns_names":   {"a.b.c.d": "name"} a saved DNS server's name, as the player called it (optional, like a server's)
// The old layout stays written for older launchers: the official server's default login at the top level (user /
// password / token, plus connect), any other server's in "accounts"["host:port"] (same keys). Loading merges those into
// "logins" first (an older launcher may have changed them), so a file written by either version reads right in both.
//
// One instance at a time per Windows user (a named mutex): a newer instance waits with every sign-in until an older
// one (kept alive for a running game after its launcher closed) has ended.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#else
#include "online_port.h"
#endif

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "json.h"
#include "online_section.h"
#include "fetch_common.h"   // fetchc::read_file (recent_path)
#include "recent_players.h"
#include "../../launcher-qt/native/sha256.h"   // the server set id (recent_path)
#include "u3_online.h"

namespace {

using json::Value;

const char *const SETTINGS_NAME = "u3-online.json";
const char ENTROPY[] = "U3MP launcher online settings v1";
const char *const HANDOFF_VAR = "U3MP_HANDOFF";              // read by the helper (v7.59 rp_handoff)
const char *const RELAY_VAR = "U3MP_RELAY";                  // read by the helper (v7.89 rp_relay)
const char *const U2_RELAY_VAR = "UNCHARTED_U2MP_RELAY";     // read by Uncharted 2's u2_online.dll
const char *const U2_HOST_VAR = "UNCHARTED_U2MP_RPCN_HOST";  // u2_online.dll: the server's UDP address server host
const char *const U2_RECENT_VAR = "UNCHARTED_U2MP_RECENT";    // u2_online.dll: where it notes the players met
const int RECENT_ROWS = 20;         // "Recently played" shows the newest this many
const int SIGNOUT_WAIT_MS = 4000;   // the launcher's Terminate must reach RPCN before the game signs in
const int RPCN_PORT = 31313;        // a typed server without a port
const wchar_t *const INSTANCE_MUTEX = L"Local\\uncharted_online_instance_v1";
const char *const WAIT_INSTANCE = "Waiting for the running game's online session to end";

// the launcher's colours (a section card: page parts on CARD, framed parts on FIELD, friend rows on PANEL)
const char *const CARD = "#151519", *const FIELD = "#222228", *const PANEL = "#141417";
const char *const TEXT = "#f2efe8", *const MUTED = "#a3a09a", *const DIM = "#6c6a70", *const GOLD = "#e8b23e";
const char *const GREEN = "#6abf5e", *const RED = "#d0553f";

long long now_ms() { return (long long)GetTickCount64(); }

std::string strip(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

bool valid_name(const std::string &n) {   // ^[A-Za-z0-9_-]{3,16}$
    if (n.size() < 3 || n.size() > 16) return false;
    for (unsigned char c : n)
        if (!std::isalnum(c) && c != '_' && c != '-') return false;
    return true;
}

bool valid_ipv4(const std::string &s) {   // as Python's ipaddress.IPv4Address: four decimal octets, no leading zeros
    int parts = 0;
    size_t at = 0;
    while (true) {
        size_t end = s.find('.', at);
        const std::string p = s.substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (p.empty() || p.size() > 3 || (p.size() > 1 && p[0] == '0')) return false;
        for (unsigned char c : p) if (!std::isdigit(c)) return false;
        if (std::atoi(p.c_str()) > 255) return false;
        ++parts;
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return parts == 4;
}

std::string lower(std::string s) {
    for (auto &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

void wipe(std::string &s) {
    if (!s.empty()) SecureZeroMemory(&s[0], s.size());
    s.clear();
}

// ---------------------------------------------------------------------------------------------- DPAPI and settings

bool dpapi(const std::string &in, bool protect, std::string &out) {
    DATA_BLOB data{(DWORD)in.size(), (BYTE *)in.data()}, entropy{(DWORD)(sizeof ENTROPY - 1), (BYTE *)ENTROPY}, result{};
    const BOOL ok = protect ? CryptProtectData(&data, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &result)
                            : CryptUnprotectData(&data, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &result);
    if (!ok) return false;
    out.assign((const char *)result.pbData, result.cbData);
    SecureZeroMemory(result.pbData, result.cbData);
    LocalFree(result.pbData);
    return true;
}

const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string base64(const std::string &in) {
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const unsigned v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8 | (unsigned char)in[i + 2];
        out += B64[v >> 18]; out += B64[v >> 12 & 63]; out += B64[v >> 6 & 63]; out += B64[v & 63];
    }
    if (i + 1 == in.size()) {
        const unsigned v = (unsigned char)in[i] << 16;
        out += B64[v >> 18]; out += B64[v >> 12 & 63]; out += "==";
    } else if (i + 2 == in.size()) {
        const unsigned v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8;
        out += B64[v >> 18]; out += B64[v >> 12 & 63]; out += B64[v >> 6 & 63]; out += '=';
    }
    return out;
}
bool unbase64(const std::string &in, std::string &out) {
    out.clear();
    unsigned v = 0;
    int bits = 0;
    for (char c : in) {
        if (c == '=') break;
        const char *p = std::strchr(B64, c);
        if (!p || !c) return false;
        v = v << 6 | (unsigned)(p - B64);
        bits += 6;
        if (bits >= 8) { bits -= 8; out += (char)(v >> bits & 0xff); }
    }
    return true;
}

std::string protect(const std::string &text) {   // "" for "" (and the caller treats a failure as "not saved")
    if (text.empty()) return "";
    std::string blob;
    if (!dpapi(text, true, blob)) throw std::runtime_error("DPAPI");
    return "dpapi:" + base64(blob);
}
std::string unprotect(const Value *v) {
    if (!v || v->kind != Value::String || v->s.compare(0, 6, "dpapi:") != 0) return "";
    std::string raw, text;
    if (!unbase64(v->s.substr(6), raw) || !dpapi(raw, false, text)) return "";
    return text;
}

std::wstring g_user_dir;
std::wstring settings_path() { return g_user_dir + L"\\" + std::wstring(SETTINGS_NAME, SETTINGS_NAME + std::strlen(SETTINGS_NAME)); }

Value load_settings() {
    Value v = Value::object();
    HANDLE f = CreateFileW(settings_path().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return v;
    std::string text;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof buf, &got, nullptr) && got) text.append(buf, got);
    CloseHandle(f);
    Value parsed;
    if (json::parse(text, parsed) && parsed.is_object()) return parsed;
    return v;
}

bool save_settings(const Value &v) {   // through a temporary file
    CreateDirectoryW(g_user_dir.c_str(), nullptr);
    const std::wstring path = settings_path(), temporary = path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    const std::string text = json::dump(v);
    HANDLE f = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(f, text.data(), (DWORD)text.size(), &written, nullptr) && written == text.size();
    CloseHandle(f);
    if (!ok || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    return true;
}

std::string text_of(const Value *v) { return v && v->kind == Value::String ? v->s : ""; }
bool truthy(const Value *v) { return v && v->truthy(); }

// ---------------------------------------------------------------------------------------------- account servers

// a typed server: a host name (letters, digits and '-', dot-separated labels of 1 to 63) and an optional ":port"
// (1 to 65535; RPCN's 31313 without one). Empty is not a host: the caller treats an empty box as the default server.
bool parse_server(const std::string &typed, std::string &host, int &port) {
    const std::string t = strip(typed);
    const size_t colon = t.find(':');
    std::string h = colon == std::string::npos ? t : t.substr(0, colon);
    int p = RPCN_PORT;
    if (colon != std::string::npos) {
        const std::string ps = t.substr(colon + 1);
        if (ps.empty() || ps.size() > 5) return false;
        for (unsigned char c : ps) if (!std::isdigit(c)) return false;
        p = std::atoi(ps.c_str());
        if (p < 1 || p > 65535) return false;
    }
    if (h.empty() || h.size() > 253) return false;
    size_t at = 0;
    while (true) {
        const size_t dot = h.find('.', at);
        const std::string label = h.substr(at, dot == std::string::npos ? std::string::npos : dot - at);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        for (unsigned char c : label) if (!std::isalnum(c) && c != '-') return false;
        if (dot == std::string::npos) break;
        at = dot + 1;
    }
    host = lower(h);
    port = p;
    return true;
}
std::string server_key(const std::string &host, int port) { return lower(host) + ":" + std::to_string(port); }
std::string server_text(const std::string &host, int port) {
    return port == RPCN_PORT ? host : host + ":" + std::to_string(port);
}

const char *game_name(const std::string &game) { return game == "u2" ? "Uncharted 2" : "Uncharted 3"; }
std::string other_game(const std::string &game) { return game == "u2" ? "u3" : "u2"; }
std::string game_of(const std::string &game) { return game == "u2" ? "u2" : "u3"; }

// ---------------------------------------------------------------------------------------------- the section

const char *const OFFICIAL = "official";                 // the official server: its value in the list and in "logins"
const char *const OFFICIAL_NAME = "Official RPCN Server";
const size_t SERVER_NAME_MAX = 40;                              // a server's name in the list

Value array() { Value a; a.kind = Value::Array; return a; }

std::wstring wide(const std::string &s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
std::string narrow(const std::wstring &w) {
    if (w.empty()) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

// a server's name as the list shows it: printable, no '|' (RPCS3's separator), at most SERVER_NAME_MAX bytes of whole characters
std::string clean_name(const std::string &typed) {
    std::string o;
    for (unsigned char c : strip(typed))
        if (c >= 0x20 && c != 0x7f && c != '|') o += (char)c;
    if (o.size() > SERVER_NAME_MAX) {
        o.resize(SERVER_NAME_MAX);
        while (!o.empty() && ((unsigned char)o.back() & 0xc0) == 0x80) o.pop_back();   // a cut character's tail
        if (!o.empty() && (unsigned char)o.back() >= 0xc0) o.pop_back();               // and its lead byte
    }
    return strip(o);
}

struct Derived { std::string id, game, user, derived, token, edit; bool has_derived; };

// One login on one server and its session (the client), the page's fields for it and what the page shows. Each game
// picks its server and its login there ("game_logins"); games on the same server with the same login share this
// session (RPCN refuses a second sign-in of one account), a game with another login has a session of its own.
struct Account {
    std::string id;            // the key in g.accounts: account_id(key, current)
    std::string op_game;       // the game whose page started the account operation (create / token)
    std::string key, host;
    int port = 0;
    bool is_default = false;   // the official server
    U3oClient *client = nullptr;
    std::string current;       // the saved login in use (signs in); the default one at start
    std::string user, pass, token, add, new_user, new_pass, new_pass2, new_email;   // the fields
    bool form_open = false;    // the login fields (adding or editing a saved login)
    std::string form_edit;     // the saved login being edited ("" = a new one)
    std::string confirm_delete;   // Delete pressed once for this login
    bool active = false;       // a session was started and not stopped
    bool paused = false;       // stopped while Uncharted 3 runs
    bool held = false;         // a sign-in waits for an older instance of this program to end
    bool game_seen = false;
    bool handed_off = false;   // PLAY gave the game this account: paused while that process runs
    bool shared = false;       // the game uses this session (relay): the launcher stays signed in
    bool busy = false;         // SAVE pressed: "..." until the account line changes
    std::string op;            // "create" / "token" while an account operation runs
    std::string acc_state = "idle", acc_text, me;
    std::string said, friend_said, create_said;
    bool said_error = false, friend_error = false, create_error = false;
    Value friends;             // null (not signed in) or [{"name", "state"}]
    long long resume_at = 0;
};

// what one game's page shows of the server list
struct GamePage {
    bool add_open = false, import_open = false;
    std::string name, host, rpcs3;     // the fields
    std::string said, confirm_delete;
    bool error = false;
};

// One game's Community DNS: the box, its name field, the launcher's setting as last seen or shared (u3mp_dns /
// u2mp_dns), the check's result and the saved list's message. Each game has its own (2026-12-03, owner).
struct DnsBox {
    std::string dns, name, launcher;
    std::string state = "idle", text;
    std::string said, confirm_delete;   // the saved DNS servers' message; Delete pressed once for one
    bool said_error = false;
    std::string reported;               // the launcher's value in its last report
    bool sent = false;                  // `launcher` went to the launcher, which still reports its older value
};

struct Section {
    bool open = false, alive = false, direct = false, lingering = false;
    Value settings = Value::object();
    std::map<std::string, DnsBox> dns;                    // per game ("u3", "u2")
    std::string dns_checking;                             // "<game> <address>" being checked now (one at a time)
    std::vector<std::string> dns_queue;                   // checks waiting ("<game> <address>")
    std::string default_key, default_host;
    int default_port = RPCN_PORT;
    std::map<std::string, std::unique_ptr<Account>> accounts;   // by account_id(server key, login); kept until the end
    std::map<std::string, GamePage> pages;                // per game
    bool u3_relayed = false;   // Uncharted 3 got a relay at its last PLAY (its game process still runs)
    long long auto_start_at = 0, next_watch = 0;
    Value config = Value::object();   // launcher settings to change (drained by the tick / act)
    std::mutex m;
    std::vector<Derived> derived;     // from the password threads
    HANDLE instance = nullptr;        // the named mutex
    bool owner = false;               // this instance holds it (no older one runs)
} g;

bool game_alive = false;
std::string chosen_game;

// ---- the server list: the official server first, then the player's ("server_list")
struct Server { std::string key, name, text; };   // key "host:port"; text "host[:port]" as typed back

std::vector<Server> server_list(const Value &s) {
    std::vector<Server> out{{g.default_key, OFFICIAL_NAME, server_text(g.default_host, g.default_port)}};
    const Value *list = s.get("server_list");
    if (!list || list->kind != Value::Array) return out;
    for (auto &e : list->items) {
        std::string host;
        int port;
        if (!e.is_object() || !parse_server(text_of(e.get("host")), host, port)) continue;
        const std::string key = server_key(host, port);
        bool known = false;
        for (auto &o : out) known = known || o.key == key;
        if (known) continue;
        std::string name = clean_name(text_of(e.get("name")));
        out.push_back({key, name.empty() ? server_text(host, port) : name, server_text(host, port)});
    }
    return out;
}
std::vector<Server> server_list() { return server_list(g.settings); }
const Server *find_server(const std::vector<Server> &list, const std::string &key) {
    for (auto &s : list) if (s.key == key) return &s;
    return nullptr;
}
std::string server_label(const Server &s) {
    return s.key == g.default_key || s.name == s.text ? s.name : s.name + " (" + s.text + ")";
}

// ---- the settings of one account's server switch ("connect"): the top level for the official server, "accounts"[key]
const Value *store_of(const Value &s, const Account &a) {
    if (a.is_default) return &s;
    const Value *accounts = s.get("accounts");
    const Value *v = accounts && accounts->is_object() ? accounts->get(a.key) : nullptr;
    return v && v->is_object() ? v : nullptr;
}
Value &store_in(Value &s, const Account &a) {
    if (a.is_default) return s;
    Value *accounts = s.get("accounts");
    if (!accounts || !accounts->is_object()) accounts = &s.set("accounts", Value::object());
    Value *v = accounts->get(a.key);
    if (!v || !v->is_object()) v = &accounts->set(a.key, Value::object());
    return *v;
}
const Value *setting(const Account &a, const char *name) {
    const Value *st = store_of(g.settings, a);
    return st ? st->get(name) : nullptr;
}

// ---- saved logins: "logins"[lk] = {"default": user, "list": [{"user", "password", "token"}]}
std::string login_key(const std::string &skey) { return skey == g.default_key ? OFFICIAL : skey; }

const Value *logins_of(const Value &s, const std::string &skey) {
    const Value *l = s.get("logins");
    const Value *v = l && l->is_object() ? l->get(login_key(skey)) : nullptr;
    return v && v->is_object() ? v : nullptr;
}
Value &logins_in(Value &s, const std::string &skey) {
    Value *l = s.get("logins");
    if (!l || !l->is_object()) l = &s.set("logins", Value::object());
    Value *v = l->get(login_key(skey));
    if (!v || !v->is_object()) v = &l->set(login_key(skey), Value::object());
    const Value *list = v->get("list");
    if (!list || list->kind != Value::Array) v->set("list", array());
    return *v;
}
void drop_logins_if_empty(Value &s, const std::string &skey) {
    Value *l = s.get("logins");
    if (!l || !l->is_object()) return;
    const Value *v = l->get(login_key(skey));
    const Value *list = v ? v->get("list") : nullptr;
    if (v && (!list || list->items.empty())) l->remove(login_key(skey));
    if (l->fields.empty()) s.remove("logins");
}
const Value *login_entry(const Value &s, const std::string &skey, const std::string &user) {
    const Value *ls = logins_of(s, skey);
    const Value *list = ls ? ls->get("list") : nullptr;
    if (!list || list->kind != Value::Array || user.empty()) return nullptr;
    for (auto &e : list->items)
        if (e.is_object() && lower(text_of(e.get("user"))) == lower(user)) return &e;
    return nullptr;
}
Value *login_entry_in(Value &ls, const std::string &user) {   // ls: from logins_in
    for (auto &e : ls.get("list")->items)
        if (e.is_object() && lower(text_of(e.get("user"))) == lower(user)) return &e;
    return nullptr;
}
std::vector<std::string> saved_users(const Value &s, const std::string &skey) {
    std::vector<std::string> out;
    const Value *ls = logins_of(s, skey);
    const Value *list = ls ? ls->get("list") : nullptr;
    if (list && list->kind == Value::Array)
        for (auto &e : list->items) if (e.is_object() && valid_name(text_of(e.get("user")))) out.push_back(text_of(e.get("user")));
    return out;
}
std::string default_user(const Value &s, const std::string &skey) {
    const Value *ls = logins_of(s, skey);
    if (!ls) return "";
    const Value *e = login_entry(s, skey, text_of(ls->get("default")));
    if (e) return text_of(e->get("user"));
    const std::vector<std::string> users = saved_users(s, skey);
    return users.empty() ? "" : users.front();
}

// the old layout, for older launchers: the server's default login at the top level (the official server) or in
// "accounts"[key] (any other); "connect" stays there as the server's switch
void write_mirror(Value &s, const std::string &skey) {
    const std::string user = default_user(s, skey);
    Value entry = Value::object();
    if (const Value *e = login_entry(s, skey, user)) entry = *e;
    Value *m = &s;
    if (skey != g.default_key) {
        Value *accounts = s.get("accounts");
        if (!accounts || !accounts->is_object()) {
            if (user.empty()) return;
            accounts = &s.set("accounts", Value::object());
        }
        m = &accounts->setdefault(skey, Value::object());
        if (!m->is_object()) *m = Value::object();
    }
    for (const char *k : {"user", "password", "token"}) {
        const Value *v = entry.get(k);
        if (v && v->truthy()) m->set(k, *v);
        else m->remove(k);
    }
    if (skey != g.default_key && user.empty()) {   // no login left there: the old entry goes
        Value *accounts = s.get("accounts");
        accounts->remove(skey);
        if (accounts->fields.empty()) s.remove("accounts");
    }
}

// a file of either layout to this one, in memory only (written at the next change): every old-layout login is in its
// server's list and is its default (an older launcher may have changed it); servers a game or an old account names are
// in the server list
void migrate(Value &s) {
    if (!s.is_object()) s = Value::object();
    // 1. the server list: valid entries, one per server, never the official one
    Value list = array();
    std::vector<std::string> keys{g.default_key};
    auto add = [&](const std::string &name, const std::string &typed) {
        std::string host;
        int port;
        if (!parse_server(typed, host, port)) return;
        const std::string key = server_key(host, port);
        if (std::find(keys.begin(), keys.end(), key) != keys.end()) return;
        keys.push_back(key);
        Value e = Value::object();
        const std::string n = clean_name(name);
        e.set("name", Value::text(n.empty() ? server_text(host, port) : n));
        e.set("host", Value::text(server_text(host, port)));
        list.items.push_back(std::move(e));
    };
    if (const Value *old = s.get("server_list"))
        if (old->kind == Value::Array)
            for (auto &e : old->items) if (e.is_object()) add(text_of(e.get("name")), text_of(e.get("host")));
    if (const Value *servers = s.get("servers"))
        if (servers->is_object())
            for (const char *game : {"u3", "u2"}) add(text_of(servers->get(game)), text_of(servers->get(game)));
    std::vector<std::pair<std::string, Value>> old_accounts;   // copies: s changes below
    if (const Value *accounts = s.get("accounts"))
        if (accounts->is_object())
            for (auto &f : accounts->fields) {
                std::string host;
                int port;
                if (!parse_server(f.first, host, port) || !f.second.is_object()) continue;
                const std::string key = server_key(host, port);
                if (key != g.default_key) add(server_text(host, port), server_text(host, port));
                old_accounts.push_back({key, f.second});
            }
    if (list.items.empty()) s.remove("server_list");
    else s.set("server_list", std::move(list));
    // 2. the old layout's logins into the lists
    auto merge = [&](const std::string &skey, const Value &m) {
        const std::string user = text_of(m.get("user"));
        if (!valid_name(user)) return;
        Value &ls = logins_in(s, skey);
        Value *e = login_entry_in(ls, user);
        if (!e) {
            ls.get("list")->items.push_back(Value::object());
            e = &ls.get("list")->items.back();
        }
        e->set("user", Value::text(user));
        for (const char *k : {"password", "token"}) {
            const Value *v = m.get(k);
            if (v && v->truthy()) e->set(k, *v);
            else e->remove(k);
        }
        ls.set("default", Value::text(user));
    };
    const Value top = s;   // a copy: logins_in adds to s
    merge(g.default_key, top);
    for (auto &a : old_accounts) merge(a.first, a.second);
    // 3. each server's list: valid logins, one per name, a default that is in it
    if (Value *l = s.get("logins")) {
        if (!l->is_object()) {
            s.remove("logins");
        } else {
            std::vector<std::string> empty;
            for (auto &f : l->fields) {
                if (!f.second.is_object()) { empty.push_back(f.first); continue; }
                Value kept = array();
                std::vector<std::string> names;
                if (const Value *items = f.second.get("list"))
                    for (auto &e : items->items) {
                        const std::string user = e.is_object() ? text_of(e.get("user")) : "";
                        if (!valid_name(user) || std::find(names.begin(), names.end(), lower(user)) != names.end()) continue;
                        names.push_back(lower(user));
                        kept.items.push_back(e);
                    }
                if (kept.items.empty()) { empty.push_back(f.first); continue; }
                std::string def = text_of(f.second.get("default"));
                if (std::find(names.begin(), names.end(), lower(def)) == names.end()) def = text_of(kept.items.front().get("user"));
                Value v = Value::object();
                v.set("default", Value::text(def));
                v.set("list", std::move(kept));
                f.second = std::move(v);
            }
            for (auto &k : empty) l->remove(k);
            if (l->fields.empty()) s.remove("logins");
        }
    }
    // 4. the old layout again from the lists (the same values when nothing was out of step)
    std::vector<std::string> skeys;
    if (const Value *l = s.get("logins"))
        for (auto &f : l->fields) {
            if (f.first == OFFICIAL) { skeys.push_back(g.default_key); continue; }
            std::string host;
            int port;
            if (parse_server(f.first, host, port)) skeys.push_back(server_key(host, port));
        }
    for (auto &k : skeys) write_mirror(s, k);
}

// the login in use on this account's server
const Value *current_login(const Account &a) { return login_entry(g.settings, a.key, a.current); }
bool has_login(const Account &a) {
    const Value *e = current_login(a);
    return e && truthy(e->get("user")) && truthy(e->get("password"));
}

// ---- the server of each game
void server_of(const std::string &game, std::string &host, int &port) {
    const Value *servers = g.settings.get("servers");
    const std::string typed = servers && servers->is_object() ? text_of(servers->get(game)) : "";
    if (strip(typed).empty() || !parse_server(typed, host, port)) { host = g.default_host; port = g.default_port; }
}
std::string key_of(const std::string &game) {
    std::string host;
    int port;
    server_of(game, host, port);
    return server_key(host, port);
}

// ---- the login each game uses on its server: "game_logins"[game][login key] = user; none (or one no longer saved) =
// the server's default login
std::string picked_user(const Value &s, const std::string &game, const std::string &skey) {
    const Value *gl = s.get("game_logins");
    const Value *m = gl && gl->is_object() ? gl->get(game_of(game)) : nullptr;
    const std::string user = m && m->is_object() ? text_of(m->get(login_key(skey))) : "";
    if (const Value *e = login_entry(s, skey, user)) return text_of(e->get("user"));
    return default_user(s, skey);
}
void set_picked(Value &s, const std::string &game, const std::string &skey, const std::string &user) {   // "": the default
    Value *gl = s.get("game_logins");
    if (!gl || !gl->is_object()) gl = &s.set("game_logins", Value::object());
    Value *m = gl->get(game_of(game));
    if (!m || !m->is_object()) m = &gl->set(game_of(game), Value::object());
    if (user.empty()) m->remove(login_key(skey));
    else m->set(login_key(skey), Value::text(user));
    if (m->fields.empty()) gl->remove(game_of(game));
    if (gl->fields.empty()) s.remove("game_logins");
}
// `game` now uses `user` on its server; the other game, when it plays on the same server, keeps the login it has in
// `s` (the settings being changed: a rename there already moved it)
void pick_login(Value &s, const std::string &game, const std::string &skey, const std::string &user) {
    const std::string other = other_game(game);
    if (key_of(other) == skey) set_picked(s, other, skey, picked_user(s, other, skey));
    set_picked(s, game, skey, user);
}
// a login's own switch: DISCONNECT turns it off for that login only (the server's "connect" stays for older launchers)
void set_login_connect(Value &s, const std::string &skey, const std::string &user, bool on) {
    if (user.empty()) return;
    Value &ls = logins_in(s, skey);
    if (Value *e = login_entry_in(ls, user)) {
        if (on) e->remove("connect");
        else e->set("connect", Value::boolean(false));
    }
}
std::string account_id(const std::string &skey, const std::string &user) { return skey + "|" + lower(user); }
std::string id_of(const std::string &game) { return account_id(key_of(game), picked_user(g.settings, game, key_of(game))); }

Account &account_for(const std::string &key, const std::string &host, int port, const std::string &user) {
    const std::string id = account_id(key, user);
    auto it = g.accounts.find(id);
    if (it != g.accounts.end()) return *it->second;
    std::unique_ptr<Account> a(new Account);
    a->id = id;
    a->key = key;
    a->host = host;
    a->port = port;
    a->is_default = key == g.default_key;
    a->client = u3o_client(host, port);
    a->current = user;
    a->acc_text = has_login(*a) ? "Not connected" : "Not configured";
    a->friends = Value::null();
    Account &r = *a;
    g.accounts[id] = std::move(a);
    return r;
}
Account &acct(const std::string &game) {
    std::string host;
    int port;
    server_of(game_of(game), host, port);
    const std::string key = server_key(host, port);
    return account_for(key, host, port, picked_user(g.settings, game, key));
}
Account *find_account(const std::string &id) {
    auto it = g.accounts.find(id);
    return it == g.accounts.end() ? nullptr : it->second.get();
}
bool in_use(const Account &a) { return a.id == id_of("u3") || a.id == id_of("u2"); }
bool same_server() { return key_of("u3") == key_of("u2"); }
bool same_account() { return id_of("u3") == id_of("u2"); }
// the login Uncharted 3 signs in with by itself (to the official server, without a relay): its own pick there when it
// plays on the official server, otherwise that server's default login
std::string u3_self_login() {
    return key_of("u3") == g.default_key ? picked_user(g.settings, "u3", g.default_key) : default_user(g.settings, g.default_key);
}

void set_account(Account &a, const std::string &state, const std::string &text) {
    a.acc_state = state;
    a.acc_text = text;
    a.busy = false;
}
DnsBox &dns_of(const std::string &game) { return g.dns[game_of(game)]; }
const char *dns_config_key(const std::string &game) { return game_of(game) == "u2" ? "u2mp_dns" : "u3mp_dns"; }
const char *dns_setting_key(const std::string &game) { return game_of(game) == "u2" ? "dns_u2" : "dns"; }
void set_dns(const std::string &game, const std::string &state, const std::string &text) {
    DnsBox &b = dns_of(game);
    b.state = state;
    b.text = text;
}
void say(Account &a, const std::string &text, bool error = false) { a.said = text; a.said_error = error; }
void friend_say(Account &a, const std::string &text, bool error = false) { a.friend_said = text; a.friend_error = error; }
void create_say(Account &a, const std::string &text, bool error = false) { a.create_said = text; a.create_error = error; }
void show_friends(Account &a, const Value &f) { a.friends = f; }
void server_say(const std::string &game, const std::string &text, bool error = false) {
    g.pages[game].said = text;
    g.pages[game].error = error;
}

void share_dns(const std::string &game) {   // a game's box is also the launcher's setting of that game (u3mp_dns / u2mp_dns)
    DnsBox &b = dns_of(game);
    b.launcher = strip(b.dns);
    b.sent = b.launcher != b.reported;   // its next report may still be the older value
    g.config.set(dns_config_key(game), Value::text(b.launcher));
}

// The game has this account (it runs from the launcher): Uncharted 3 signs in by itself, to the default server only
// (unless it uses a relay) and with its own login there, and a handed-off game has the account it was given. A game
// linked through this account's relay (shared) never has it: the launcher signs in, out and in again as the player
// likes, and the game follows.
bool game_running(const Account &a) {
    return game_alive && !a.shared &&
           ((chosen_game == "u3" && a.is_default && !g.u3_relayed && lower(a.current) == lower(u3_self_login())) ||
            a.handed_off);
}

// The DNS checks: one at a time (the library keeps one result). Each game's box asks for that game's own server, as
// the game looks it up: Uncharted 3 its game server, Uncharted 2 its live-data host (fetch_data_u2.cpp). A check is
// "<game> <address>"; its answer goes to that game's box when it still holds the address.
std::string dns_check_key(const std::string &game, const std::string &ip) { return game_of(game) + " " + ip; }
void dns_answer(const std::string &key, const std::string &state, const std::string &text) {
    for (auto &p : g.dns)
        if (dns_check_key(p.first, strip(p.second.dns)) == key) { p.second.state = state; p.second.text = text; }
}
void next_dns_check() {
    while (g.dns_checking.empty() && !g.dns_queue.empty()) {
        const std::string key = g.dns_queue.front();
        g.dns_queue.erase(g.dns_queue.begin());
        const size_t space = key.find(' ');
        const std::string game = key.substr(0, space), ip = key.substr(space + 1);
        const bool started = game == "u2" ? u3o_check_dns_for(ip.c_str(), u2_live_host(), U2_LIVE_PORT) != 0
                                          : u3o_check_dns(ip.c_str()) != 0;
        if (started) { g.dns_checking = key; return; }
        dns_answer(key, "error", "Check failed");
    }
}
void dns_result(const std::string &state, const std::string &text) {   // the running check's state, from a poll
    if (g.dns_checking.empty() || state == "busy" || state == "idle") return;
    dns_answer(g.dns_checking, state, text);
    g.dns_checking.clear();
    next_dns_check();
}
void check_dns(const std::string &game) {
    const std::string server = strip(dns_of(game).dns);
    if (server.empty()) { set_dns(game, "idle", "Not set"); return; }
    if (!valid_ipv4(server)) { set_dns(game, "error", "Not a valid IPv4 address"); return; }
    set_dns(game, "busy", "Checking...");
    const std::string key = dns_check_key(game, server);
    if (key != g.dns_checking && std::find(g.dns_queue.begin(), g.dns_queue.end(), key) == g.dns_queue.end())
        g.dns_queue.push_back(key);
    next_dns_check();
}
// an account may sign in when a game that uses it has a Community DNS (any server) in its box
bool account_dns_ok(const Account &a) {
    bool used = false;
    for (const char *game : {"u3", "u2"}) {
        if (id_of(game) != a.id) continue;
        used = true;
        if (!strip(dns_of(game).dns).empty()) return true;
    }
    return !used && !strip(dns_of("u3").dns).empty();
}

void stop_session(Account &a) {
    a.active = false;
    a.held = false;
    u3o_disconnect(a.client);
}

void start_session(Account &a, std::string password = "", std::string token = "", bool token_given = false) {
    if (!g.owner) {   // an older instance still runs a game's session: sign in once it has ended
        wipe(password);
        wipe(token);
        a.held = true;
        a.paused = false;
        set_account(a, "idle", WAIT_INSTANCE);
        return;
    }
    a.held = false;
    if (!account_dns_ok(a)) {   // any Community DNS will do; without one there is no game server to reach
        wipe(password);
        wipe(token);
        set_account(a, "error", U3O_DNS_UNREACHABLE);
        return;
    }
    const Value *e = current_login(a);
    const std::string user = e ? text_of(e->get("user")) : "";
    if (password.empty() && e) password = unprotect(e->get("password"));
    if (!token_given && e) token = unprotect(e->get("token"));
    if (user.empty() || password.empty()) {
        wipe(password);
        wipe(token);
        set_account(a, "error", user.empty() ? "No saved account" : "The saved password could not be read; press Edit and type it");
        return;
    }
    a.paused = false;
    a.active = u3o_connect(a.client, user.c_str(), password.c_str(), token.c_str()) != 0;
    wipe(password);
    wipe(token);
    if (a.active) set_account(a, "busy", "Signing in...");
    else set_account(a, "error", "Could not start the sign-in");
}

// signs the account's current login in now, or waits while Uncharted 3 signs in itself
void sign_in_now(Account &a) {
    if (game_running(a)) {
        u3o_disconnect(a.client);
        a.active = false;
        a.paused = true;
        set_account(a, "idle", "Waiting: Uncharted 3 is running and signs in itself");
        return;
    }
    start_session(a);
}

bool save_quietly() {   // only when there is something to keep (no file for an untouched section)
    for (auto &f : g.settings.fields)
        if (f.first != "version" && f.second.truthy()) return save_settings(g.settings);
    return true;
}

void drop_unused();

// ---- the login fields: SAVE stores the typed login (the password in RPCS3's derived form, on a thread) and signs it in
void open_form(Account &a, bool edit) {
    a.form_open = true;
    a.form_edit = edit ? a.current : "";
    a.user = edit ? a.current : "";
    wipe(a.pass);
    wipe(a.token);
    say(a, "");
}
void close_form(Account &a) {
    a.form_open = false;
    a.form_edit.clear();
    wipe(a.pass);
    wipe(a.token);
}

void save_login(const std::string &game, Account &a) {
    const std::string user = strip(a.user), typed_pass = a.pass, typed_token = strip(a.token);
    if (!valid_name(user)) {
        say(a, "Enter your RPCN username (3 to 16 letters, digits, - or _).", true);
        return;
    }
    const Value *saved = login_entry(g.settings, a.key, user);
    if (typed_pass.empty() && !(saved && truthy(saved->get("password")))) {
        say(a, "Enter your RPCN password.", true);
        return;
    }
    bool printable = true;
    for (unsigned char c : typed_token) if (c < 0x20 || c == 0x7f) printable = false;
    if (typed_token.size() > 64 || !printable) {
        say(a, "That token does not look right.", true);
        return;
    }
    if (a.shared && lower(user) != lower(a.current)) {
        say(a, "A game plays online through " + a.current + "'s sign-in right now; save another account after it ends.", true);
        return;
    }
    say(a, "Saving...");
    a.busy = true;
    std::thread([id = a.id, game = game_of(game), user, pw = std::string(typed_pass), typed_token, edit = a.form_edit]() mutable {
        Derived d{id, game, user, "", typed_token, edit, false};
        if (!pw.empty()) {
            char out[65] = {};
            if (u3o_derive_password(pw.c_str(), out)) { d.derived = out; d.has_derived = true; }
            SecureZeroMemory(out, sizeof out);
            SecureZeroMemory(&pw[0], pw.size());
        }
        std::lock_guard<std::mutex> l(g.m);
        g.derived.push_back(std::move(d));
    }).detach();
    wipe(a.pass);
    wipe(a.token);
}

// The saved login is the one the page's game uses from now on (the other game keeps its own).
void finish_save(Account &a, Derived &d) {
    Value s = g.settings;
    s.set("version", Value::integer(2));
    std::string note;
    {
        Value &ls = logins_in(s, a.key);
        Value &list = *ls.get("list");
        // renamed in the edit form: the old login goes (its password and token are not the new name's); a game that
        // used it uses the new name
        if (!d.edit.empty() && lower(d.edit) != lower(d.user)) {
            for (size_t n = 0; n < list.items.size(); ++n)
                if (lower(text_of(list.items[n].get("user"))) == lower(d.edit)) { list.items.erase(list.items.begin() + n); break; }
            if (lower(text_of(ls.get("default"))) == lower(d.edit)) ls.set("default", Value::text(d.user));
            for (const char *gm : {"u3", "u2"})
                if (lower(picked_user(g.settings, gm, a.key)) == lower(d.edit)) set_picked(s, gm, a.key, d.user);
        }
        Value *e = login_entry_in(ls, d.user);
        if (!e) {
            list.items.push_back(Value::object());
            e = &list.items.back();
        }
        e->set("user", Value::text(d.user));
        try {
            if (d.has_derived) e->set("password", Value::text(protect(d.derived)));
            if (!d.token.empty()) e->set("token", Value::text(protect(d.token)));
        } catch (...) {
            note = " (could not encrypt the login on this system, so it is not saved)";
            e->remove("password");
            e->remove("token");
        }
        if (!login_entry_in(ls, text_of(ls.get("default")))) ls.set("default", Value::text(d.user));
    }
    if (key_of(d.game) == a.key) pick_login(s, d.game, a.key, d.user);
    set_login_connect(s, a.key, d.user, true);
    write_mirror(s, a.key);
    store_in(s, a).set("connect", Value::boolean(true));
    if (!save_settings(s)) note = " (the settings could not be saved)";
    g.settings = s;
    Account &b = key_of(d.game) == a.key ? acct(d.game) : a;   // the session of the saved login
    const bool same = &b == &a;
    a.confirm_delete.clear();
    close_form(a);
    if (!same) { say(a, ""); drop_unused(); }   // a: ends when no game uses that login any more
    b.user = d.user;
    b.confirm_delete.clear();
    close_form(b);
    say(b, "Saved " + d.user + "." + note, !note.empty());
    std::string password = d.has_derived ? d.derived : "";
    std::string token = d.token;
    const bool token_given = !token.empty();
    if (!has_login(b)) {
        wipe(password);
        wipe(token);
        set_account(b, "error", "The saved password could not be read; press Edit and type it");
        return;
    }
    if (game_running(b) || (!same && (b.active || b.held || b.paused))) {   // the game has it, or the other game signs it in
        wipe(password);
        wipe(token);
        if (game_running(b)) sign_in_now(b);
        return;
    }
    if (!token_given) wipe(token);
    start_session(b, password, token, token_given);
}

void disconnect(Account &a) {
    stop_session(a);
    a.paused = false;
    set_login_connect(g.settings, a.key, a.current, false);   // this login only: another game's login stays on
    save_quietly();
    set_account(a, "idle", "Disconnected");
    show_friends(a, Value::null());
}

// CONNECT: the login picked on the page signs in
void connect(Account &a) {
    if (a.current.empty()) { open_form(a, false); say(a, "Save an account first.", true); return; }
    if (!has_login(a)) { say(a, a.current + " has no saved password: press Edit and type it.", true); return; }
    store_in(g.settings, a).set("connect", Value::boolean(true));
    set_login_connect(g.settings, a.key, a.current, true);
    save_quietly();
    say(a, "");
    sign_in_now(a);
}

// another saved login for this page's game: it signs in for that game (the other game keeps its own login; a login no
// game uses any more signs out)
void switch_account(const std::string &game, Account &a, const std::string &picked) {
    const Value *e = login_entry(g.settings, a.key, picked);
    if (!e) return;
    const std::string user = text_of(e->get("user"));
    if (lower(user) == lower(a.current)) return;
    if (a.shared) {
        say(a, "A game plays online through " + a.current + "'s sign-in right now; switch after it ends.", true);
        return;
    }
    Value s = g.settings;
    s.set("version", Value::integer(2));
    pick_login(s, game, a.key, user);
    store_in(s, a).set("connect", Value::boolean(true));
    set_login_connect(s, a.key, user, true);
    const bool saved = save_settings(s);
    g.settings = s;
    close_form(a);
    say(a, "");
    drop_unused();
    Account &b = acct(game);
    b.confirm_delete.clear();
    if (!has_login(b)) {
        set_account(b, "error", "No saved password");
        say(b, user + " has no saved password: press Edit and type it.", true);
        return;
    }
    say(b, std::string(game_name(game)) + " now uses " + user + "." + (saved ? "" : " (the settings could not be saved)"),
        !saved);
    if (!(b.active || b.held || b.paused)) sign_in_now(b);   // signed in already: the other game uses it too
}

void make_default(Account &a) {
    if (a.current.empty() || !current_login(a)) return;
    Value s = g.settings;
    s.set("version", Value::integer(2));
    logins_in(s, a.key).set("default", Value::text(a.current));
    write_mirror(s, a.key);
    const bool saved = save_settings(s);
    g.settings = s;
    say(a, saved ? a.current + " is now the default: it signs in when the launcher starts." : "The settings could not be saved.",
        !saved);
}

// Delete, pressed twice: the saved login goes from this launcher (the RPCN account itself stays); the games that used it
// use the server's default login
void delete_login(const std::string &game, Account &a) {
    if (a.current.empty() || !current_login(a)) return;
    if (lower(a.confirm_delete) != lower(a.current)) {
        a.confirm_delete = a.current;
        say(a, "Press Delete again to delete the saved login of " + a.current + " (the RPCN account itself stays).");
        return;
    }
    if (a.shared) {
        say(a, "A game plays online through " + a.current + "'s sign-in right now; delete it after the game ends.", true);
        return;
    }
    const std::string gone = a.current;
    const bool was_on = a.active || a.paused || a.held;
    Value s = g.settings;
    s.set("version", Value::integer(2));
    {
        Value &ls = logins_in(s, a.key);
        Value &list = *ls.get("list");
        for (size_t n = 0; n < list.items.size(); ++n)
            if (lower(text_of(list.items[n].get("user"))) == lower(gone)) {
                Value &e = list.items[n];
                for (auto &f : e.fields) if (f.second.kind == Value::String) wipe(f.second.s);
                list.items.erase(list.items.begin() + n);
                break;
            }
        if (lower(text_of(ls.get("default"))) == lower(gone)) {
            if (list.items.empty()) ls.remove("default");
            else ls.set("default", Value::text(text_of(list.items.front().get("user"))));
        }
    }
    std::vector<std::string> users_of;   // the games that used it
    for (const char *gm : {"u3", "u2"})
        if (key_of(gm) == a.key && lower(picked_user(g.settings, gm, a.key)) == lower(gone)) {
            users_of.push_back(gm);
            set_picked(s, gm, a.key, "");
        }
    drop_logins_if_empty(s, a.key);
    write_mirror(s, a.key);
    if (a.is_default && default_user(s, a.key).empty()) s.set("connect", Value::boolean(false));
    const bool saved = save_settings(s);
    g.settings = s;
    a.confirm_delete.clear();
    stop_session(a);
    a.paused = false;
    show_friends(a, Value::null());
    a.me.clear();
    close_form(a);
    say(a, "");
    set_account(a, "idle", "Not configured");
    drop_unused();
    Account &b = acct(game);
    say(b, "Deleted the saved login of " + gone + "." + (saved ? "" : " (the settings could not be saved)"), !saved);
    for (auto &gm : users_of) {
        Account &c = acct(gm);
        if (c.current.empty()) { set_account(c, "idle", "Not configured"); continue; }
        if (was_on && has_login(c) && !(c.active || c.held || c.paused)) sign_in_now(c);
        else if (!(c.active || c.held || c.paused)) set_account(c, "idle", has_login(c) ? "Not connected" : "Not configured");
    }
}

void add_friend_named(Account &a, const std::string &name) {
    if (!valid_name(name)) { friend_say(a, "Type the RPCN name of the player to add.", true); return; }
    if (!a.active || a.friends.kind != Value::Array) { friend_say(a, "Sign in first.", true); return; }
    if (lower(name) == lower(a.me)) { friend_say(a, "That is your own name.", true); return; }
    if (u3o_add_friend(a.client, name.c_str())) {
        a.add.clear();
        friend_say(a, "Adding " + name + "...");
    }
}

void remove_friend_named(Account &a, const std::string &name) {
    if (a.active && u3o_remove_friend(a.client, name.c_str())) friend_say(a, "Removing " + name + "...");
}

// account creation: u3_online.cpp does the field checks, the password hashing and the RPCN request
template <typename Start> void account_op(const std::string &game, Account &a, const char *kind, Start start) {
    if (!a.op.empty()) return;
    a.op_game = game_of(game);
    if (game_running(a)) { create_say(a, "Close Uncharted 3 first.", true); return; }
    if (a.shared) { create_say(a, "A game plays online through this server's sign-in right now; try after it ends.", true); return; }
    stop_session(a);
    char msg[256] = {};
    if (!start(msg, (int)sizeof msg)) { create_say(a, msg, true); return; }
    a.op = kind;
    a.active = true;
    create_say(a, "Connecting to RPCN...");
}

void create_account(const std::string &game, Account &a) {
    const std::string user = strip(a.new_user), email = strip(a.new_email);
    account_op(game, a, "create", [&](char *msg, int cap) {
        return u3o_create_account(a.client, user.c_str(), a.new_pass.c_str(), a.new_pass2.c_str(), email.c_str(), msg, cap);
    });
}

void resend_token(const std::string &game, Account &a) {
    std::string user = strip(a.new_user);
    if (user.empty()) user = a.form_open ? strip(a.user) : a.current;
    std::string password = !a.new_pass.empty() ? a.new_pass : a.pass;
    if (password.empty())
        if (const Value *e = login_entry(g.settings, a.key, user)) password = unprotect(e->get("password"));
    account_op(game, a, "token", [&](char *msg, int cap) { return u3o_send_token(a.client, user.c_str(), password.c_str(), msg, cap); });
    wipe(password);
}

void account_op_done(Account &a, const std::string &state, const std::string &text) {
    a.op.clear();
    create_say(a, text, state == "error");
    if (state == "created") {
        char out[65] = {};
        const int n = u3o_take_login(a.client, out, sizeof out);
        std::string derived = n == 64 ? std::string(out) : "";
        SecureZeroMemory(out, sizeof out);
        const std::string user = strip(a.new_user);
        Value s = g.settings;
        s.set("version", Value::integer(2));
        {
            Value &ls = logins_in(s, a.key);
            Value *e = login_entry_in(ls, user);
            if (!e) {
                ls.get("list")->items.push_back(Value::object());
                e = &ls.get("list")->items.back();
            }
            e->set("user", Value::text(user));
            e->remove("token");
            try {
                if (!derived.empty()) e->set("password", Value::text(protect(derived)));
            } catch (...) {
            }
            if (!login_entry_in(ls, text_of(ls.get("default")))) ls.set("default", Value::text(user));
        }
        const std::string game = a.op_game.empty() ? std::string("u3") : a.op_game;
        if (key_of(game) == a.key) pick_login(s, game, a.key, user);   // the new account is the one this page's game uses
        write_mirror(s, a.key);
        store_in(s, a).set("connect", Value::boolean(true));
        save_settings(s);
        wipe(derived);
        g.settings = s;
        Account &b = key_of(game) == a.key ? acct(game) : a;
        if (&b != &a) {   // the page shows the new account's session now: the creation's state goes with it
            b.new_user = a.new_user;
            b.create_said = a.create_said;
            b.create_error = a.create_error;
            close_form(a);
            drop_unused();
        }
        wipe(a.new_pass);
        wipe(a.new_pass2);
        open_form(b, true);   // the token from the email goes into the login fields
        say(b, "Account created: type the token from your email in RPCN Token and press SAVE.");
        set_account(b, "idle", "Waiting for the token from your email");
    }
    if (state == "token_sent") set_account(a, "idle", "Waiting for the token from your email");
}

// signs in (or waits) when the account has a saved login that is meant to connect
void auto_connect(Account &a) {
    if (a.active || a.paused || a.held || !a.op.empty()) return;
    const Value *connect_v = setting(a, "connect");
    const Value *login = current_login(a);
    const Value *login_on = login ? login->get("connect") : nullptr;   // the login's own switch (none: on)
    if (has_login(a) && (!connect_v || connect_v->truthy()) && (!login_on || login_on->truthy())) {
        if (game_running(a)) {
            a.paused = true;
            set_account(a, "idle", "Waiting: Uncharted 3 is running and signs in itself");
        } else {
            start_session(a);
        }
    }
}

void auto_start() {
    for (const char *game : {"u3", "u2"})
        if (!strip(dns_of(game).dns).empty()) check_dns(game);
    for (const char *game : {"u3", "u2"}) auto_connect(acct(game));
}

void pause_account(Account &a, const char *text) {
    if (a.active || a.held) {
        stop_session(a);
        a.paused = true;
        set_account(a, "idle", text);
        show_friends(a, Value::null());
    }
}

void pause_for_game(Account &a) {   // the game gets the account; the session closes now (the caller waits for its sign-out)
    a.handed_off = true;
    pause_account(a, "Paused: Uncharted 3 is running and signs in itself");
}

// an account no game uses any more: its session ends (not while a game is linked through it; its connect setting stays,
// so it signs in again when a game is set to that server)
void drop_unused() {
    for (auto &p : g.accounts) {
        Account &a = *p.second;
        if (in_use(a) || a.shared || !a.op.empty()) continue;
        if (a.active || a.held || a.paused) {
            stop_session(a);
            a.paused = false;
            set_account(a, "idle", has_login(a) ? "Not connected" : "Not configured");
            show_friends(a, Value::null());
        }
    }
}

// RPCN refuses a second sign-in of one account: while Uncharted 3 runs from the launcher (and does not use this
// session), the game has the account; the session closes and comes back a few seconds after the game ends.
// Uncharted 2's NP ticket for its server's ticket check (fetch_data_u2.cpp): while Uncharted 2 runs and its account is
// signed in, RPCN is asked for a fresh one about every 4 minutes and the newest is kept in <user_dir>/u2-ticket.bin, which
// the game's server sync (u2import --ticket) hands to the check before it downloads. The file goes when the game ends.
const char U2_TICKET_SERVICE[] = "UP9000-BCUS98123_00";
const long long U2_TICKET_EVERY_MS = 4 * 60 * 1000;
std::wstring u2_ticket_path() { return g_user_dir + L"\\u2-ticket.bin"; }
void u2_ticket() {
    static long long asked = 0;
    static std::string written;
    // a ticket left by an earlier launcher run (closed while Uncharted 2 ran, or ended) may be another server's: gone
    // before anything here can hand it to a sync
    static const bool cleared = (DeleteFileW(u2_ticket_path().c_str()), true);
    (void)cleared;
    Account *a = game_alive && chosen_game == "u2" ? find_account(id_of("u2")) : nullptr;
    if (!a || !a->client || a->acc_state != "ok") {
        if (asked) DeleteFileW(u2_ticket_path().c_str());
        if (!written.empty()) SecureZeroMemory(&written[0], written.size());
        asked = 0;
        written.clear();
        return;
    }
    const long long now = now_ms();
    if (!asked || now - asked >= U2_TICKET_EVERY_MS) {
        u3o_ask_ticket(a->client, U2_TICKET_SERVICE);
        asked = now;
    }
    std::string t(1024, '\0');
    const int n = u3o_ticket(a->client, (unsigned char *)&t[0], (int)t.size());
    t.resize(n > 0 ? (size_t)n : 0);
    if (!t.empty() && t != written) {
        CreateDirectoryW(g_user_dir.c_str(), nullptr);
        HANDLE f = CreateFileW(u2_ticket_path().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD w = 0;
        if (f != INVALID_HANDLE_VALUE) {
            if (WriteFile(f, t.data(), (DWORD)t.size(), &w, nullptr) && w == t.size()) written = t;
            CloseHandle(f);
        }
    }
    if (!t.empty()) SecureZeroMemory(&t[0], t.size());
}

void watch_game() {
    if (!game_alive) g.u3_relayed = false;
    for (auto &p : g.accounts) {
        Account &a = *p.second;
        if (!game_alive && a.shared) {   // the game that got this account's relay has ended
            a.shared = false;
            u3o_relay_close(a.client);
        }
        const bool running = game_running(a);
        if (!running) a.handed_off = false;
        if (running && (a.active || a.held) && !a.shared) {
            pause_account(a, "Paused: Uncharted 3 is running and signs in itself");
        } else if (!running && a.paused && !a.active) {
            // one more tick first, then the sign-in 4 s later; armed once (tick clears it when it is due): re-arming it
            // at every second tick pushed it 4 s ahead each time, so a paused account never signed in again and a game
            // linking through its relay heard "signed out" until the launcher was restarted
            if (!a.game_seen) a.game_seen = true;
            else if (!a.resume_at) a.resume_at = now_ms() + 4000;
        }
    }
    u2_ticket();
    drop_unused();
}

void pump_account(Account &a, bool &dns_done) {
    std::string text(16384, '\0');
    int n = u3o_poll(a.client, &text[0], (int)text.size());
    if (n < 0) {
        text.assign(-n + 4096, '\0');
        n = u3o_poll(a.client, &text[0], (int)text.size());
    }
    if (n <= 0) return;
    text.resize(n);
    Value state;
    if (!json::parse(text, state) || !state.is_object()) return;
    if (!dns_done) {
        dns_done = true;
        if (const Value *dns = state.get("dns")) dns_result(text_of(dns->get("state")), text_of(dns->get("text")));
    }
    if (!a.active) return;
    const Value *acc = state.get("account");
    if (!acc) return;
    a.me = text_of(acc->get("name"));
    const bool ended = truthy(acc->get("ended"));
    if (ended) a.active = false;   // wrong login details: stays off until the player changes them
    if (!a.op.empty()) {           // an account operation: its texts go under the creation fields
        if (ended) account_op_done(a, text_of(acc->get("state")), text_of(acc->get("text")));
        else create_say(a, text_of(acc->get("text")));
        return;
    }
    set_account(a, text_of(acc->get("state")), text_of(acc->get("text")));
    if (const Value *f = state.get("friends")) show_friends(a, *f);
    if (const Value *ops = state.get("ops"))
        for (auto &op : ops->items) friend_say(a, text_of(op.get("text")), !truthy(op.get("ok")));
}

void pump() {
    std::vector<Derived> done;
    {
        std::lock_guard<std::mutex> l(g.m);
        done.swap(g.derived);
    }
    for (auto &d : done) {
        auto it = g.accounts.find(d.id);
        if (it != g.accounts.end() && !g.lingering) finish_save(*it->second, d);
        wipe(d.derived);
        wipe(d.token);
    }
    bool dns_done = false;
    for (auto &p : g.accounts) pump_account(*p.second, dns_done);
}

// a game's DNS box: kept in the settings ("dns" Uncharted 3's, which older launchers read; "dns_u2") and checked
// (Enter or CHECK)
void apply_dns(const std::string &game) {
    share_dns(game);
    const std::string dns = strip(dns_of(game).dns);
    if (dns.empty() || valid_ipv4(dns)) {
        const Value *old = g.settings.get(dns_setting_key(game));
        if (!old || text_of(old) != dns) {
            g.settings.set(dns_setting_key(game), Value::text(dns));
            save_quietly();
        }
    }
    check_dns(game);
}

// ---- saved DNS servers: "dns_list" (valid IPv4 only, one each); the box's value is the one in use
std::vector<std::string> saved_dns() {
    std::vector<std::string> out;
    if (const Value *l = g.settings.get("dns_list"))
        if (l->kind == Value::Array)
            for (auto &e : l->items) {
                const std::string d = strip(text_of(&e));
                if (valid_ipv4(d) && std::find(out.begin(), out.end(), d) == out.end()) out.push_back(d);
            }
    return out;
}
void dns_say(const std::string &game, const std::string &text, bool error = false) {
    DnsBox &b = dns_of(game);
    b.said = text;
    b.said_error = error;
}
std::string dns_name_of(const std::string &dns) {
    const Value *names = g.settings.get("dns_names");
    return names && names->is_object() ? strip(text_of(names->get(dns))) : std::string();
}
void set_dns_name(const std::string &dns, const std::string &name) {   // empty: no name
    Value *names = g.settings.get("dns_names");
    if (!names || !names->is_object()) names = &g.settings.set("dns_names", Value::object());
    if (name.empty()) names->remove(dns);
    else names->set(dns, Value::text(name));
    if (names->fields.empty()) g.settings.remove("dns_names");
}
// how a list shows a saved DNS server: its name with the address, or the address alone
std::string dns_label(const std::string &dns) {
    const std::string name = dns_name_of(dns);
    return name.empty() ? dns : name + " (" + dns + ")";
}
void store_dns_list(const std::vector<std::string> &list) {
    Value l = array();
    for (auto &d : list) l.items.push_back(Value::text(d));
    if (list.empty()) g.settings.remove("dns_list");
    else g.settings.set("dns_list", std::move(l));
    save_quietly();
}
// The saved DNS servers are one list for both games; each game picks its own from it.
void save_dns(const std::string &game) {   // the box's address joins the list with the name typed for it; saved already: its name changes
    DnsBox &b = dns_of(game);
    const std::string dns = strip(b.dns), name = strip(b.name);
    if (!valid_ipv4(dns)) { dns_say(game, dns.empty() ? "Type a DNS server first." : "Not a valid IPv4 address.", true); return; }
    std::vector<std::string> list = saved_dns();
    if (std::find(list.begin(), list.end(), dns) != list.end()) {
        if (name == dns_name_of(dns)) { dns_say(game, dns_label(dns) + " is already saved."); return; }
        set_dns_name(dns, name);
        store_dns_list(list);
        for (auto &p : g.dns) if (strip(p.second.dns) == dns) p.second.name = name;   // the other game's box shows it too
        dns_say(game, name.empty() ? "Removed the name of " + dns + "." : "Renamed " + dns + " to " + name + ".");
        return;
    }
    list.push_back(dns);
    set_dns_name(dns, name);
    store_dns_list(list);
    apply_dns(game);
    dns_say(game, "Saved " + dns_label(dns) + ".");
}
void pick_dns(const std::string &game, const std::string &dns) {   // switch: the picked one goes into the game's box and setting
    DnsBox &b = dns_of(game);
    if (dns.empty() || strip(dns) == strip(b.dns)) return;
    b.dns = strip(dns);
    b.name = dns_name_of(b.dns);
    apply_dns(game);
    dns_say(game, std::string(game_name(game)) + " now uses " + dns_label(b.dns) + ".");
}
void delete_dns(const std::string &game) {   // the one in the box leaves the list (second press); the box keeps it until another is picked
    DnsBox &b = dns_of(game);
    const std::string dns = strip(b.dns);
    std::vector<std::string> list = saved_dns();
    auto it = std::find(list.begin(), list.end(), dns);
    if (it == list.end()) { dns_say(game, "The DNS server in the box is not saved.", true); return; }
    const std::string shown = dns_label(dns);
    if (b.confirm_delete != dns) { b.confirm_delete = dns; dns_say(game, "Press Delete again to remove " + shown + "."); return; }
    b.confirm_delete.clear();
    list.erase(it);
    set_dns_name(dns, "");
    store_dns_list(list);
    dns_say(game, "Removed " + shown + ".");
}

void read_host(const Value &st) {
    if (!st.is_object()) return;
    game_alive = truthy(st.get("game_alive"));
    chosen_game = text_of(st.get("game"));
    // the launcher's own u3mp_dns / u2mp_dns (each game's multiplayer setup has the same box): a change there comes
    // into that game's box here
    for (const char *game : {"u3", "u2"}) {
        const Value *d = st.get(std::string(game) == "u2" ? "dns_u2" : "dns");
        DnsBox &b = dns_of(game);
        if (!d || d->kind != Value::String) continue;
        b.reported = strip(d->s);
        if (b.sent) {   // our own change has not reached the launcher yet: its older value is no change of the player's
            if (b.reported == b.launcher) b.sent = false;
            continue;
        }
        if (b.reported == b.launcher) continue;
        b.launcher = strip(d->s);
        if (b.launcher != strip(b.dns)) {
            b.dns = b.launcher;
            b.name = dns_name_of(b.dns);
            if (g.alive) apply_dns(game);
        }
    }
}

// the other instance: true once this one holds the mutex (and then signs in what waited)
void claim_instance() {
    if (g.owner || !g.instance) return;
    const DWORD r = WaitForSingleObject(g.instance, 0);
    if (r != WAIT_OBJECT_0 && r != WAIT_ABANDONED) return;
    g.owner = true;
    if (g.lingering) return;
    for (auto &p : g.accounts) {
        Account &a = *p.second;
        if (!a.held) continue;
        a.held = false;
        if (!in_use(a)) { set_account(a, "idle", has_login(a) ? "Not connected" : "Not configured"); continue; }
        if (game_running(a)) {
            a.paused = true;
            set_account(a, "idle", "Waiting: Uncharted 3 is running and signs in itself");
        } else {
            start_session(a);
        }
    }
}

// ---- the server list on a game's page

std::string server_name(const std::string &key) {
    const auto list = server_list();
    const Server *s = find_server(list, key);
    if (s) return s->name;
    std::string host;
    int port;
    return parse_server(key, host, port) ? server_text(host, port) : key;
}

// the game plays on this server (a key in the list; "official" = the official one)
void pick_server(const std::string &game, const std::string &value, const std::string &before = "") {
    const std::string key = value == OFFICIAL ? g.default_key : value;
    const auto list = server_list();
    const Server *srv = find_server(list, key);
    if (!srv) { server_say(game, "That server is not in the list.", true); return; }
    if (key == key_of(game)) { if (!before.empty()) server_say(game, before); return; }
    Value s = g.settings;
    s.set("version", Value::integer(2));
    Value *servers = s.get("servers");
    if (!servers || !servers->is_object()) servers = &s.set("servers", Value::object());
    if (key == g.default_key) servers->remove(game);
    else servers->set(game, Value::text(srv->text));
    if (servers->fields.empty()) s.remove("servers");
    const bool saved = save_settings(s);
    g.settings = s;
    std::string text = before + std::string(game_name(game)) + " now plays on " + srv->name;
    text += same_account()  ? std::string(", the same server and account as ") + game_name(other_game(game)) + ": one sign-in for both."
            : same_server() ? std::string(", the same server as ") + game_name(other_game(game)) + ", with its own account."
                            : std::string(", with its own sign-in.");
    if (!saved) text += " (the settings could not be saved)";
    server_say(game, text, !saved);
    drop_unused();
    Account &a = acct(game);
    if (!g.lingering) auto_connect(a);
}

void add_server(const std::string &game) {
    GamePage &pg = g.pages[game];
    const std::string typed = strip(pg.host), name = clean_name(pg.name);
    std::string host;
    int port;
    if (typed.empty()) { server_say(game, "Type the server's host name or IPv4 address.", true); return; }
    if (!parse_server(typed, host, port)) {
        server_say(game, "That is not a host name or IPv4 address (add :port when it is not 31313, like name.example.org:31314).", true);
        return;
    }
    const std::string key = server_key(host, port);
    const auto list = server_list();
    if (key == g.default_key) { server_say(game, "That is the official server; it is always in the list.", true); return; }
    if (const Server *known = find_server(list, key)) { server_say(game, "Already in the list as " + known->name + ".", true); return; }
    Value s = g.settings;
    s.set("version", Value::integer(2));
    Value *l = s.get("server_list");
    if (!l || l->kind != Value::Array) l = &s.set("server_list", array());
    Value e = Value::object();
    e.set("name", Value::text(name.empty() ? server_text(host, port) : name));
    e.set("host", Value::text(server_text(host, port)));
    l->items.push_back(std::move(e));
    if (!save_settings(s)) { server_say(game, "The settings could not be saved.", true); return; }
    g.settings = s;
    pg.add_open = false;
    pg.name.clear();
    pg.host.clear();
    pick_server(game, key, "Added " + (name.empty() ? server_text(host, port) : name) + ". ");
}

// Delete server, pressed twice: the game's server leaves the list with its saved logins; games on it go to the official one
void delete_server(const std::string &game) {
    GamePage &pg = g.pages[game];
    const std::string key = key_of(game);
    if (key == g.default_key) return;
    const std::string name = server_name(key);
    const size_t logins = saved_users(g.settings, key).size();
    if (pg.confirm_delete != key) {
        pg.confirm_delete = key;
        std::string t = "Press Delete server again to delete " + name;
        if (logins) t += " and its " + std::to_string(logins) + (logins == 1 ? " saved login" : " saved logins");
        server_say(game, t + ".");
        return;
    }
    pg.confirm_delete.clear();
    std::vector<Account *> on_it;   // the sessions of this server's logins
    for (auto &p : g.accounts)
        if (p.second->key == key) on_it.push_back(p.second.get());
    for (Account *x : on_it)
        if (x->shared) {
            server_say(game, "A game plays online through this server right now; delete it after the game ends.", true);
            return;
        }
    Value s = g.settings;
    s.set("version", Value::integer(2));
    if (Value *l = s.get("server_list")) {
        if (l->kind == Value::Array)
            for (size_t n = 0; n < l->items.size(); ++n) {
                std::string host;
                int port;
                if (parse_server(text_of(l->items[n].get("host")), host, port) && server_key(host, port) == key) {
                    l->items.erase(l->items.begin() + n);
                    break;
                }
            }
        if (l->kind != Value::Array || l->items.empty()) s.remove("server_list");
    }
    if (Value *l = s.get("logins")) {
        l->remove(key);
        if (l->fields.empty()) s.remove("logins");
    }
    if (Value *accounts = s.get("accounts")) {
        accounts->remove(key);
        if (accounts->fields.empty()) s.remove("accounts");
    }
    for (const char *gm : {"u3", "u2"}) set_picked(s, gm, key, "");
    std::vector<std::string> moved;
    if (Value *servers = s.get("servers")) {
        for (const char *gm : {"u3", "u2"}) {
            std::string host;
            int port;
            if (parse_server(text_of(servers->get(gm)), host, port) && server_key(host, port) == key) {
                servers->remove(gm);
                moved.push_back(gm);
            }
        }
        if (servers->fields.empty()) s.remove("servers");
    }
    const bool saved = save_settings(s);
    g.settings = s;
    for (Account *x : on_it) {
        Account &a = *x;
        stop_session(a);
        a.paused = false;
        close_form(a);
        show_friends(a, Value::null());
        set_account(a, "idle", "Not configured");
    }
    std::string t = "Deleted " + name + ".";
    for (auto &gm : moved) t += std::string(" ") + game_name(gm) + " now plays on the " + OFFICIAL_NAME + ".";
    if (!saved) t += " (the settings could not be saved)";
    server_say(game, t, !saved);
    for (auto &gm : moved) if (gm != game) server_say(gm, t, !saved);
    drop_unused();
    if (!g.lingering) for (auto &gm : moved) auto_connect(acct(gm));
}

// ---- Import from RPCS3: its config/rpcn.yml "Hosts" line, "name|host|||name|host..." (RPCS3's rpcn_config). Only that
// line is read; the file's login lines are never kept.
bool read_small(const std::wstring &path, std::string &out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(f, buf, sizeof buf, &got, nullptr) && got && out.size() < (1u << 20)) out.append(buf, got);
    SecureZeroMemory(buf, sizeof buf);
    CloseHandle(f);
    return true;
}

std::string hosts_line(std::string &text) {   // the value of "Hosts:", unquoted; wipes text
    std::string value;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = strip(text.substr(at, end - at));
        if (line.compare(0, 6, "Hosts:") == 0) {
            value = strip(line.substr(6));
            break;
        }
        at = end + 1;
    }
    if (!text.empty()) SecureZeroMemory(&text[0], text.size());
    text.clear();
    if (value.size() >= 2 && value.front() == '\'' && value.back() == '\'') {
        std::string v;
        for (size_t i = 1; i + 1 < value.size(); ++i) {
            v += value[i];
            if (value[i] == '\'' && i + 2 < value.size() && value[i + 1] == '\'') ++i;
        }
        value = v;
    } else if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        std::string v;
        for (size_t i = 1; i + 1 < value.size(); ++i) {
            if (value[i] == '\\' && i + 2 < value.size()) ++i;
            v += value[i];
        }
        value = v;
    }
    return value;
}

void import_rpcs3(const std::string &game) {
    GamePage &pg = g.pages[game];
    std::string dir = strip(pg.rpcs3);
    if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = strip(dir.substr(1, dir.size() - 2));
    while (dir.size() > 3 && (dir.back() == '\\' || dir.back() == '/')) dir.pop_back();
    if (dir.empty()) { server_say(game, "Type the RPCS3 folder (the one with rpcs3.exe).", true); return; }
    std::vector<std::string> tries;
    if (lower(dir).size() > 4 && lower(dir).compare(dir.size() - 4, 4, ".yml") == 0) tries.push_back(dir);
    else tries = {dir + "\\config\\rpcn.yml", dir + "\\rpcn.yml"};
    std::string text;
    bool found = false;
    for (auto &t : tries)
        if (read_small(wide(t), text)) { found = true; break; }
    if (!found) { server_say(game, "No rpcn.yml there (looked for config\\rpcn.yml in that folder).", true); return; }
    const std::string hosts = hosts_line(text);
    if (hosts.empty()) { server_say(game, "RPCS3's rpcn.yml has no server list.", true); return; }
    Value s = g.settings;
    s.set("version", Value::integer(2));
    Value *l = s.get("server_list");
    if (!l || l->kind != Value::Array) l = &s.set("server_list", array());
    std::vector<std::string> keys;
    for (auto &srv : server_list(s)) keys.push_back(srv.key);
    int added = 0, known = 0, bad = 0;
    size_t at = 0;
    while (at <= hosts.size()) {
        size_t end = hosts.find("|||", at);
        if (end == std::string::npos) end = hosts.size();
        const std::string pair = hosts.substr(at, end - at);
        at = end + 3;
        if (strip(pair).empty()) continue;
        const size_t cut = pair.find('|');
        const std::string name = cut == std::string::npos ? "" : pair.substr(0, cut);
        const std::string typed = cut == std::string::npos ? pair : pair.substr(cut + 1);
        std::string host;
        int port;
        if (!parse_server(typed, host, port)) { ++bad; continue; }
        const std::string key = server_key(host, port);
        if (std::find(keys.begin(), keys.end(), key) != keys.end()) { ++known; continue; }
        keys.push_back(key);
        Value e = Value::object();
        const std::string n = clean_name(name);
        e.set("name", Value::text(n.empty() ? server_text(host, port) : n));
        e.set("host", Value::text(server_text(host, port)));
        l->items.push_back(std::move(e));
        ++added;
    }
    if (l->items.empty()) s.remove("server_list");
    s.set("rpcs3_dir", Value::text(dir));
    const bool saved = save_settings(s);
    g.settings = s;
    std::string t = added ? "Imported " + std::to_string(added) + (added == 1 ? " server" : " servers") + " from RPCS3"
                          : std::string("No new servers in RPCS3's list");
    if (known) t += ", " + std::to_string(known) + " already in the list";
    if (bad) t += ", " + std::to_string(bad) + " not usable here";
    t += added ? ". Pick one above." : ".";
    if (!saved) t += " (the settings could not be saved)";
    server_say(game, t, !saved);
    pg.import_open = !saved;
}

void open_import(const std::string &game) {
    GamePage &pg = g.pages[game];
    pg.import_open = !pg.import_open;
    pg.add_open = false;
    if (pg.import_open && strip(pg.rpcs3).empty()) {
        pg.rpcs3 = text_of(g.settings.get("rpcs3_dir"));
        if (pg.rpcs3.empty()) {   // RPCS3's own override of its config folder
            wchar_t buf[MAX_PATH] = {};
            const DWORD n = GetEnvironmentVariableW(L"RPCS3_CONFIG_DIR", buf, MAX_PATH);
            if (n > 0 && n < MAX_PATH) {
                std::string d = narrow(std::wstring(buf, n));
                if (!d.empty() && d.back() != '\\' && d.back() != '/') d += '\\';
                pg.rpcs3 = d + "rpcn.yml";
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------- the page

Value packed(Value v, const char *side, const char *fill, bool expand) {
    v.set("side", Value::text(side));
    v.set("fill", Value::text(fill));
    v.set("expand", Value::boolean(expand));
    return v;
}

Value label(const std::string &id, const std::string &text, const char *fg, const char *bg, int size, bool bold) {
    Value l = Value::object();
    l.set("t", Value::text("label"));
    l.set("id", Value::text(id));
    l.set("text", Value::text(text));
    l.set("fg", Value::text(fg));
    l.set("bg", Value::text(bg));
    l.set("size", Value::integer(size));
    l.set("bold", Value::boolean(bold));
    l.set("serif", Value::boolean(false));
    l.set("image", Value::text(""));
    l.set("click", Value::boolean(false));
    l.set("rclick", Value::boolean(false));
    l.set("mono", Value::boolean(false));
    l.set("slot", Value::boolean(false));
    return l;
}

Value box(const std::string &id, const char *dir, Value items, const char *bg) {
    Value b = Value::object();
    b.set("t", Value::text("box"));
    b.set("dir", Value::text(dir));
    b.set("id", Value::text(id));
    b.set("items", std::move(items));
    b.set("bg", Value::text(bg));
    return b;
}

Value button(const std::string &id, const std::string &text, const char *kind) {
    Value b = Value::object();
    b.set("t", Value::text("button"));
    b.set("id", Value::text(id));
    b.set("text", Value::text(text));
    b.set("kind", Value::text(kind));
    return b;
}

Value dot(const std::string &id, const char *color) {
    Value d = Value::object();
    d.set("t", Value::text("dot"));
    d.set("id", Value::text(id));
    d.set("color", Value::text(color));
    return d;
}

Value sep(const std::string &id) {
    Value s = Value::object();
    s.set("t", Value::text("sep"));
    s.set("id", Value::text(id));
    return s;
}

Value dropdown(const std::string &id, const std::string &v, const std::vector<std::pair<std::string, std::string>> &opts) {
    Value d = Value::object();
    d.set("t", Value::text("dropdown"));
    d.set("id", Value::text(id));
    d.set("v", Value::text(v));
    std::string shown = v;
    Value list = array();
    for (auto &o : opts) {
        if (o.first == v) shown = o.second;
        Value pair = array();
        pair.items = {Value::text(o.first), Value::text(o.second)};
        list.items.push_back(std::move(pair));
    }
    d.set("label", Value::text(shown));
    d.set("opts", std::move(list));
    return d;
}

Value entry(const std::string &key, const std::string &v, bool secret) {
    Value e = Value::object();
    e.set("t", Value::text("entry"));
    e.set("id", Value::text("online:field:" + key));
    e.set("v", Value::text(v));
    e.set("secret", Value::boolean(secret));
    return e;
}

// a row: title, hint, and a framed text box (with a button at its end when given)
Value field_row(const std::string &key, const std::string &title, const std::string &hint, const std::string &v, bool secret,
                const Value *with_button = nullptr) {
    Value r = Value::object();
    r.set("t", Value::text("row"));
    r.set("id", Value::text("online:row:" + key));
    r.set("title", Value::text(title));
    r.set("hint", Value::text(hint));
    Value items = array();
    Value e = packed(entry(key, v, secret), "top", "x", true);
    if (with_button) e.set("button", *with_button);
    items.items.push_back(std::move(e));
    r.set("control", box("online:well:" + key, "v", std::move(items), CARD));
    r.set("extra", array());
    return r;
}

// a row with a control of its own (a dropdown)
Value control_row(const std::string &key, const std::string &title, const std::string &hint, Value control) {
    Value r = Value::object();
    r.set("t", Value::text("row"));
    r.set("id", Value::text("online:row:" + key));
    r.set("title", Value::text(title));
    r.set("hint", Value::text(hint));
    r.set("control", std::move(control));
    r.set("extra", array());
    return r;
}

Value heading(const std::string &id, const std::string &text) {
    return packed(label(id, text, DIM, CARD, 8, true), "top", "x", false);
}

const char *state_color(const std::string &state) { return state == "ok" ? GREEN : state == "error" ? RED : DIM; }

Value status_line(const std::string &key, const char *title, const std::string &state, const std::string &text) {
    Value items = array();
    items.items.push_back(packed(dot("online:dot:" + key, state_color(state)), "left", "none", false));
    items.items.push_back(packed(label("online:title:" + key, title, TEXT, FIELD, 10, true), "left", "none", false));
    items.items.push_back(packed(label("online:status:" + key, text, state == "ok" || state == "error" ? TEXT : MUTED, FIELD, 10,
                                       false), "left", "x", true));
    return packed(box("online:line:" + key, "h", std::move(items), FIELD), "top", "x", false);
}

Value message(const std::string &id, const std::string &text, bool error) {
    return packed(label(id, text, error ? RED : MUTED, CARD, 9, false), "left", "x", true);
}

// a line of buttons (packed left) with a message after them
Value bar(const std::string &id, std::vector<Value> buttons, const std::string &msg_id = "", const std::string &msg = "",
          bool error = false) {
    Value items = array();
    for (auto &b : buttons) items.items.push_back(packed(std::move(b), "left", "none", false));
    if (!msg.empty()) items.items.push_back(message(msg_id, msg, error));
    return packed(box(id, "h", std::move(items), CARD), "top", "x", false);
}

Value friends_box(const Account &a) {
    Value items = array();
    if (a.friends.kind != Value::Array) {
        items.items.push_back(packed(label("online:friends:none", "Sign in to see your friends.", MUTED, FIELD, 9, false),
                                     "top", "x", false));
        return packed(box("online:friends", "v", std::move(items), FIELD), "top", "x", false);
    }
    struct Kind { int order; const char *state, *color; std::vector<std::pair<const char *, const char *>> buttons; };
    auto kind_of = [](const std::string &s, Kind &k) {
        if (s == "received") k = {0, "Wants to be your friend", GOLD, {{"accept", "Accept"}, {"decline", "Decline"}}};
        else if (s == "online") k = {1, "Online", GREEN, {{"remove", "Remove"}}};
        else if (s == "offline") k = {2, "Offline", DIM, {{"remove", "Remove"}}};
        else if (s == "sent") k = {3, "Request sent", DIM, {{"cancel", "Cancel"}}};
        else return false;
        return true;
    };
    struct Row { Kind k; std::string name; };
    std::vector<Row> rows;
    for (auto &f : a.friends.items) {
        Kind k;
        if (kind_of(text_of(f.get("state")), k)) rows.push_back({k, text_of(f.get("name"))});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row &x, const Row &y) {
        return x.k.order != y.k.order ? x.k.order < y.k.order : lower(x.name) < lower(y.name);
    });
    if (rows.empty()) {
        items.items.push_back(packed(label("online:friends:none", "No friends yet. Add one by RPCN name above.", MUTED, FIELD, 9,
                                           false), "top", "x", false));
        return packed(box("online:friends", "v", std::move(items), FIELD), "top", "x", false);
    }
    for (auto &r : rows) {
        const std::string p = "online:friend:" + r.name;
        Value line = array();
        line.items.push_back(packed(dot(p + ":dot", r.k.color), "left", "none", false));
        line.items.push_back(packed(label(p + ":name", r.name, TEXT, PANEL, 10, true), "left", "none", false));
        line.items.push_back(packed(label(p + ":state", r.k.state, MUTED, PANEL, 9, false), "left", "none", false));
        for (auto &b : r.k.buttons)
            line.items.push_back(packed(button("online:friend_" + std::string(b.first) + ":" + r.name, b.second, "secondary"),
                                        "right", "none", false));
        items.items.push_back(packed(box(p, "h", std::move(line), PANEL), "top", "x", false));
    }
    return packed(box("online:friends", "v", std::move(items), FIELD), "top", "x", false);
}

// ---- Recently played: the players met in online matches (recent_players.h) who are not friends, newest first.
// Uncharted 3's helper writes u3-recent-players.txt, u2_online.dll u2-recent-players.txt (its path comes with the
// hand-off). A page lists its own game's players, and the other game's too when both play on one server (one account,
// one friends list). Each community server keeps its own lists, so players met on one never show on another: in the
// folder of the set id of the game's DNS (the importers' and games' name, "s" + 10 hex digits of its SHA-256), which
// is where Uncharted 3's runtime puts its helper's file (gow3_pc runtime_file.cpp); the shared files without a DNS.
std::string server_set_id(const std::string &game) {
    std::string dns = strip(text_of(g.config.get(dns_config_key(game))));
    // Uncharted 3 without a DNS in the box: the dns= line of the game's own RPCN settings, as the launcher takes it
    std::string cfg;
    if (dns.empty() && game != "u2" && fetchc::read_file(g_user_dir + L"\\data\\u3-rpcn.cfg", cfg))
        for (size_t a = 0; a < cfg.size();) {
            size_t b = cfg.find('\n', a);
            if (b == std::string::npos) b = cfg.size();
            if (cfg.compare(a, 4, "dns=") == 0) dns = strip(cfg.substr(a + 4, b - a - 4));
            a = b + 1;
        }
    if (dns.empty()) return "";
    sha256::Hash h;
    h.update(dns.data(), dns.size());
    return "s" + h.hex().substr(0, 10);
}
std::wstring recent_path(const std::string &game) {
    const std::wstring id = wide(server_set_id(game));
    if (game == "u2") return g_user_dir + (id.empty() ? L"\\u2-recent-players.txt" : L"\\u2mp\\servers\\" + id + L"\\u2-recent-players.txt");
    return g_user_dir + (id.empty() ? L"\\data\\u3-recent-players.txt" : L"\\data\\servers\\" + id + L"\\u3-recent-players.txt");
}

// how long ago a file time ("YYYY-MM-DDTHH:MM:SSZ", UTC) was: "just now", "5 minutes ago", ..., else the date
std::string when_text(const std::string &t) {
    SYSTEMTIME st{};
    unsigned y, mo, d, h, mi, s;
    if (t.size() != 20 || std::sscanf(t.c_str(), "%4u-%2u-%2uT%2u:%2u:%2uZ", &y, &mo, &d, &h, &mi, &s) != 6) return "";
    st.wYear = WORD(y); st.wMonth = WORD(mo); st.wDay = WORD(d); st.wHour = WORD(h); st.wMinute = WORD(mi); st.wSecond = WORD(s);
    FILETIME then, now;
    if (!SystemTimeToFileTime(&st, &then)) return "";
    GetSystemTimeAsFileTime(&now);
    auto ticks = [](const FILETIME &f) { return (long long)(((unsigned long long)f.dwHighDateTime << 32) | f.dwLowDateTime); };
    const long long ago = (ticks(now) - ticks(then)) / 10000000;
    auto count = [](long long n, const char *unit) {
        return std::to_string(n) + " " + unit + (n == 1 ? "" : "s") + " ago";
    };
    if (ago < 60) return "just now";
    if (ago < 3600) return count(ago / 60, "minute");
    if (ago < 86400) return count(ago / 3600, "hour");
    if (ago < 2 * 86400) return "yesterday";
    if (ago < 30 * 86400) return count(ago / 86400, "day");
    return t.substr(0, 10);
}

Value recent_box(const std::string &game, const Account &a) {
    Value items = array();
    auto note = [&](const char *text) {
        items.items.push_back(packed(label("online:recent:none", text, MUTED, FIELD, 9, false), "top", "x", false));
        return packed(box("online:recent", "v", std::move(items), FIELD), "top", "x", false);
    };
    if (a.friends.kind != Value::Array) return note("Sign in to see the players you met.");
    // not listed: friends (any state: a request sent or received is in the friends list) and this account itself
    std::vector<std::string> skip;
    for (auto &f : a.friends.items) skip.push_back(lower(text_of(f.get("name"))));
    skip.push_back(lower(a.me));
    if (const Value *e = current_login(a)) skip.push_back(lower(text_of(e->get("user"))));
    struct Row { std::string time, name, game; };
    std::vector<Row> rows;
    std::vector<std::string> games{game};
    if (same_server()) games.push_back(other_game(game));
    for (const std::string &gm : games)
        for (auto &e : recent_players::read(recent_path(gm))) rows.push_back({e.time, e.name, gm});
    std::stable_sort(rows.begin(), rows.end(), [](const Row &x, const Row &y) { return x.time > y.time; });
    int shown = 0;
    for (auto &r : rows) {
        const std::string key = lower(r.name);
        if (std::find(skip.begin(), skip.end(), key) != skip.end()) continue;
        skip.push_back(key);   // a player met in both games or twice: the newest line only
        if (shown++ == RECENT_ROWS) break;
        const std::string p = "online:recent:" + r.name;
        std::string when = when_text(r.time);
        Value line = array();
        line.items.push_back(packed(label(p + ":name", r.name, TEXT, PANEL, 10, true), "left", "none", false));
        line.items.push_back(packed(label(p + ":when", std::string(game_name(r.game)) + (when.empty() ? "" : ", " + when),
                                          MUTED, PANEL, 9, false), "left", "none", false));
        line.items.push_back(packed(button("online:recent_add:" + r.name, "Add friend", "secondary"), "right", "none", false));
        items.items.push_back(packed(box(p, "h", std::move(line), PANEL), "top", "x", false));
    }
    if (items.items.empty()) return note("No one yet. The players of your online matches show here.");
    return packed(box("online:recent", "v", std::move(items), FIELD), "top", "x", false);
}

std::string intro_text(const std::string &game, const Account &a) {
    if (game == "u2")
        return "The launcher keeps you signed in, so your friends show here, and Uncharted 2 plays online through this sign-in.";
    if (a.is_default)
        return "The launcher keeps you signed in, so your friends show here, and Uncharted 3 signs in with this account by itself.";
    return "The launcher keeps you signed in, so your friends show here, and Uncharted 3 plays online through this sign-in.";
}

// which server this page's game plays on, and whether the other game shares it
std::string where_text(const std::string &game) {
    const std::string other = game_name(other_game(game));
    std::string t = std::string(game_name(game)) + " plays on " + server_name(key_of(game));
    if (same_account()) t += ". " + other + " plays there too, with the same account: one sign-in and one friends list for both.";
    else if (same_server()) t += ". " + other + " plays there too, with its own account.";
    else t += ". " + other + " plays on " + server_name(key_of(other_game(game))) + ", with its own sign-in.";
    return t;
}

std::string server_hint(const std::string &game, const Account &a) {
    std::string h = std::string("The server ") + game_name(game) + " signs in to. Each game picks its own server and account; "
                    "games with the same server and account share one sign-in.";
    if (game == "u3" && !a.is_default)
        h += " Uncharted 3 signs in to the official server by itself: on this one it plays online only while you are signed "
             "in here, otherwise LAN only.";
    return h;
}

Value page(const std::string &game_in) {
    const std::string game = game_of(game_in);
    Account &a = acct(game);
    GamePage &pg = g.pages[game];
    const auto servers = server_list();
    const std::string skey = key_of(game);
    const std::vector<std::string> users = saved_users(g.settings, a.key);
    const std::string def = default_user(g.settings, a.key);
    DnsBox &db = dns_of(game);
    Value frame = array();

    // 1. the status: what the launcher does, the DNS and account lines, and which server this game is on
    Value about = array();
    about.items.push_back(packed(label("online:intro", intro_text(game, a), MUTED, FIELD, 9, false), "top", "x", false));
    about.items.push_back(status_line("dns", "Community DNS", db.state, db.text));
    about.items.push_back(status_line("account", "RPCN account", a.acc_state, a.acc_text));
    about.items.push_back(packed(label("online:where", where_text(game), MUTED, FIELD, 9, false), "top", "x", false));
    Value banner_items = array();
    banner_items.items.push_back(packed(box("online:about", "v", std::move(about), FIELD), "left", "both", true));
    frame.items.push_back(packed(box("online:banner", "h", std::move(banner_items), FIELD), "top", "x", false));

    // 2. the server: the DNS box first (2026-11-12, owner's order), then this game's pick from the list and Add / Delete /
    //    Import from RPCS3
    frame.items.push_back(heading("online:server_title", std::string("SERVER: ") + game_name(game)));
    {
        const Value check = button("online:dns_check", "CHECK", "primary");
        frame.items.push_back(packed(field_row("dns", "Community DNS", "The community server's address (IPv4), for " +
                                               std::string(game_name(game)) + "'s game servers and its game data. Each game "
                                               "has its own, the same as in its multiplayer setup.",
                                               db.dns, false, &check), "top", "x", false));
        frame.items.push_back(packed(field_row("dns_name", "DNS name", "Optional: how the saved list shows this server "
                                               "(e.g. the community's name). Save keeps it.", db.name, false),
                                     "top", "x", false));
        // the saved DNS servers, as the saved accounts: pick one to switch, Save adds the box's one, Delete removes it
        const std::vector<std::string> dns_list = saved_dns();
        const std::string in_box = strip(db.dns);
        if (!dns_list.empty()) {
            std::vector<std::pair<std::string, std::string>> opts;
            const bool listed = std::find(dns_list.begin(), dns_list.end(), in_box) != dns_list.end();
            if (!listed) opts.push_back({"", in_box.empty() ? "(none)" : in_box + "  (typed, not saved)"});
            for (auto &d : dns_list) opts.push_back({d, dns_label(d)});
            frame.items.push_back(packed(control_row("dns_saved", "Saved DNS servers",
                                                     "Pick one to switch to it. Save adds the address in the box.",
                                                     dropdown("online:dns_saved", listed ? in_box : "", opts)), "top", "x", false));
        }
        std::vector<Value> b;
        const bool saved_here = std::find(dns_list.begin(), dns_list.end(), in_box) != dns_list.end();
        b.push_back(button("online:dns_save", saved_here && strip(db.name) != dns_name_of(in_box) ? "Save name" : "Save DNS",
                           "secondary"));
        if (saved_here)
            b.push_back(button("online:dns_delete", db.confirm_delete == in_box ? "Delete: sure?" : "Delete DNS", "secondary"));
        frame.items.push_back(bar("online:dns_bar", std::move(b), "online:dns_message", db.said, db.said_error));
    }
    std::vector<std::pair<std::string, std::string>> server_opts;
    for (auto &s : servers) server_opts.push_back({s.key == g.default_key ? OFFICIAL : s.key, server_label(s)});
    frame.items.push_back(packed(control_row("server", std::string(game_name(game)) + "'s RPCN server", server_hint(game, a),
                                             dropdown("online:server", skey == g.default_key ? OFFICIAL : skey, server_opts)),
                                 "top", "x", false));
    {
        std::vector<Value> b;
        b.push_back(button("online:server_add", pg.add_open ? "Close" : "Add server", "secondary"));
        if (skey != g.default_key) b.push_back(button("online:server_delete", "Delete server", "secondary"));
        b.push_back(button("online:server_import", pg.import_open ? "Close import" : "Import from RPCS3", "secondary"));
        frame.items.push_back(bar("online:server_bar", std::move(b), "online:server_message", pg.said, pg.error));
    }
    if (pg.add_open) {
        Value form = array();
        form.items.push_back(packed(field_row("server_name", "Server name", "How the list shows it (empty: the host).", pg.name, false),
                                    "top", "x", false));
        form.items.push_back(packed(field_row("server_host", "Host", "A host name or IPv4 address, with :port when it is not 31313.",
                                              pg.host, false), "top", "x", false));
        std::vector<Value> b;
        b.push_back(button("online:server_save", "ADD SERVER", "primary"));
        b.push_back(button("online:server_cancel", "Cancel", "secondary"));
        form.items.push_back(bar("online:server_form_bar", std::move(b)));
        frame.items.push_back(packed(box("online:server_form", "v", std::move(form), CARD), "top", "x", false));
    }
    if (pg.import_open) {
        const Value go = button("online:server_import_go", "IMPORT", "primary");
        frame.items.push_back(packed(field_row("rpcs3", "RPCS3 folder", "The folder with rpcs3.exe (or its rpcn.yml). Only RPCS3's "
                                               "server list is read, never its login.", pg.rpcs3, false, &go),
                                     "top", "x", false));
    }
    frame.items.push_back(sep("online:sep_server"));

    // 3. the account: the saved logins of this server, the one in use, and the login fields only to add or edit one
    frame.items.push_back(heading("online:account_title", "ACCOUNT ON " + server_name(skey)));
    const bool form = a.form_open || users.empty();
    if (!users.empty()) {
        std::vector<std::pair<std::string, std::string>> opts;
        for (auto &u : users) opts.push_back({u, lower(u) == lower(def) ? u + "  (default)" : u});
        frame.items.push_back(packed(control_row("account", "RPCN account",
                                                 "The account " + std::string(game_name(game)) + " signs in with; the other "
                                                 "game keeps its own. A game that never picked one uses the default. Logins are "
                                                 "stored encrypted for your Windows user.",
                                                 dropdown("online:account", a.current, opts)), "top", "x", false));
        std::vector<Value> b;
        b.push_back(button("online:connect", a.busy ? "..." : (a.active || a.paused || a.held ? "DISCONNECT" : "CONNECT"), "primary"));
        b.push_back(button("online:account_add", "Add account", "secondary"));
        b.push_back(button("online:account_edit", "Edit", "secondary"));
        if (lower(a.current) != lower(def)) b.push_back(button("online:account_default", "Make default", "secondary"));
        b.push_back(button("online:account_delete", lower(a.confirm_delete) == lower(a.current) && !a.current.empty()
                                                        ? "Delete: sure?" : "Delete", "secondary"));
        frame.items.push_back(bar("online:account_bar", std::move(b), "online:message", form ? "" : a.said, a.said_error));
    }
    if (form) {
        Value f = array();
        const std::string title = !a.form_edit.empty() ? "EDIT " + a.form_edit
                                : users.empty() ? "SIGN IN WITH YOUR RPCN ACCOUNT" : "ADD AN ACCOUNT";
        f.items.push_back(heading("online:login_title", title));
        const Value *saved = login_entry(g.settings, a.key, strip(a.user));
        const bool pass_saved = saved && truthy(saved->get("password")), token_saved = saved && truthy(saved->get("token"));
        f.items.push_back(packed(field_row("user", "RPCN Username", "As in RPCS3.", a.user, false), "top", "x", false));
        f.items.push_back(packed(field_row("pass", "RPCN Password", pass_saved ? "Saved (encrypted). Leave blank to keep it, or type a new one."
                                                                                : "Stored encrypted for your Windows user, never in plain text.",
                                           a.pass, true), "top", "x", false));
        f.items.push_back(packed(field_row("token", "RPCN Token", token_saved ? "Saved (encrypted). Leave blank to keep it."
                                                                               : "Only if your RPCN account has a token (RPCN emails it). Stored encrypted.",
                                           a.token, true), "top", "x", false));
        std::vector<Value> b;
        b.push_back(button("online:save", a.busy ? "..." : "SAVE", "primary"));
        if (!users.empty()) b.push_back(button("online:form_cancel", "Cancel", "secondary"));
        f.items.push_back(bar("online:login_bar", std::move(b), "online:message", a.said, a.said_error));
        frame.items.push_back(packed(box("online:login_box", "v", std::move(f), CARD), "top", "x", false));
    }

    // 4. a new RPCN account (folded away until opened)
    {
        Value create = array();
        create.items.push_back(packed(label("online:create_where", "The account is made on " + server_name(skey) + ".", MUTED, CARD, 9,
                                            false), "top", "x", false));
        create.items.push_back(packed(field_row("new_user", "New Username", "3 to 16 letters, digits, - or _. Your name online.",
                                                a.new_user, false), "top", "x", false));
        create.items.push_back(packed(field_row("new_pass", "New Password", "6 to 64 characters.", a.new_pass, true),
                                      "top", "x", false));
        create.items.push_back(packed(field_row("new_pass2", "Confirm Password", "The same password again.", a.new_pass2, true),
                                      "top", "x", false));
        create.items.push_back(packed(field_row("new_email", "Email", "Your token is emailed here (needed for the first sign-in).",
                                                a.new_email, false), "top", "x", false));
        std::vector<Value> b;
        b.push_back(button("online:create", "CREATE ACCOUNT", "primary"));
        b.push_back(button("online:resend", "Email my token again", "secondary"));
        create.items.push_back(bar("online:create_bar", std::move(b), "online:create_message", a.create_said, a.create_error));
        Value group = Value::object();
        group.set("t", Value::text("group"));
        group.set("id", Value::text("online:create_group"));
        group.set("title", Value::text("No RPCN account yet? Create one"));   // a fixed title: the window remembers folds by it
        group.set("folded", Value::boolean(true));
        group.set("items", std::move(create));
        frame.items.push_back(packed(std::move(group), "top", "x", false));
    }
    frame.items.push_back(sep("online:sep_friends"));

    // 5. friends: the count, Add friend, the list
    int count = 0;
    if (a.friends.kind == Value::Array)
        for (auto &f : a.friends.items) {
            const std::string st = text_of(f.get("state"));
            if (st == "online" || st == "offline") ++count;
        }
    frame.items.push_back(heading("online:friends_title", count ? "FRIENDS (" + std::to_string(count) + ")" : "FRIENDS"));
    {
        Value add = array();
        Value add_entry = packed(entry("add", a.add, false), "left", "x", true);
        add_entry.set("button", packed(button("online:add", "ADD", "primary"), "left", "none", false));
        add_entry.set("wide", Value::boolean(true));
        add.items.push_back(packed(label("online:add_title", "Add friend", TEXT, CARD, 10, true), "left", "none", false));
        add.items.push_back(std::move(add_entry));
        if (!a.friend_said.empty()) add.items.push_back(message("online:friend_message", a.friend_said, a.friend_error));
        frame.items.push_back(packed(box("online:add_box", "h", std::move(add), CARD), "top", "x", false));
    }
    frame.items.push_back(friends_box(a));

    // 6. recently played: the players met in online matches who are not friends yet, each with Add friend
    frame.items.push_back(sep("online:sep_recent"));
    frame.items.push_back(heading("online:recent_title", "RECENTLY PLAYED"));
    frame.items.push_back(recent_box(game, a));

    Value section_items = array();
    section_items.items.push_back(box("online:frame", "v", std::move(frame), CARD));
    Value section = Value::object();
    section.set("t", Value::text("section"));
    section.set("id", Value::text("online:section"));
    section.set("title", Value::text("RPCN online play"));
    section.set("note", Value::text(""));
    section.set("items", std::move(section_items));
    section.set("column", Value::text("right"));
    Value out = array();
    out.items.push_back(std::move(section));
    return out;
}

// the launcher settings to change, as {"config": {...}}
Value drained() {
    Value out = Value::object();
    out.set("config", g.config);
    g.config = Value::object();
    return out;
}

}  // namespace

namespace online {

bool open(const std::wstring &user_dir, const Value &st) {
    try {
        if (g.open) return true;
        g_user_dir = user_dir.empty() ? L"." : user_dir;
        g.direct = truthy(st.get("direct"));
        u3o_default_server(g.default_host, g.default_port);
        g.default_host = lower(g.default_host);
        g.default_key = server_key(g.default_host, g.default_port);
        g.settings = load_settings();
        migrate(g.settings);
        // each game's DNS: its own setting, else what the launcher has for it. Uncharted 2 had none of its own before
        // 2026-12-03 (it used its launcher setting u2mp_dns when set, else the shared one): it starts from that.
        for (const char *game : {"u3", "u2"}) {
            DnsBox &b = dns_of(game);
            const Value *from_launcher = st.get(std::string(game) == "u2" ? "dns_u2" : "dns");
            b.launcher = strip(text_of(from_launcher));
            b.reported = b.launcher;
            b.dns = text_of(g.settings.get(dns_setting_key(game)));
            if (std::string(game) == "u2" && !g.settings.get("dns_u2") && b.launcher.empty())
                b.dns = text_of(g.settings.get("dns")).empty() ? text_of(st.get("dns")) : text_of(g.settings.get("dns"));
            if (b.dns.empty()) b.dns = b.launcher;
            b.name = dns_name_of(strip(b.dns));
            if (!strip(b.dns).empty() && b.launcher.empty() && from_launcher) share_dns(game);   // as before: fill an empty one
            b.state = "idle";
            b.text = strip(b.dns).empty() ? "Not set" : "Not checked yet";
        }
        if (!g.settings.get("dns_u2") && valid_ipv4(strip(dns_of("u2").dns))) {
            g.settings.set("dns_u2", Value::text(strip(dns_of("u2").dns)));
            save_quietly();
        }
        for (const char *game : {"u3", "u2"}) acct(game);
        g.instance = CreateMutexW(nullptr, FALSE, INSTANCE_MUTEX);
        claim_instance();
        if (!g.instance) g.owner = true;   // no mutex on this system: nothing to wait for
        g.open = g.alive = true;
        const long long now = now_ms();
        g.next_watch = now + 1000;
        g.auto_start_at = g.direct ? 0 : now + 1200;
        return true;
    } catch (...) {
        return false;
    }
}

Value tick(const Value &host) {
    try {
        if (g.alive) {
            read_host(host);
            claim_instance();
            const long long now = now_ms();
            if (g.auto_start_at && now >= g.auto_start_at) {
                g.auto_start_at = 0;
                auto_start();
            }
            if (now >= g.next_watch) {
                g.next_watch = now + 1000;
                watch_game();
            }
            for (auto &p : g.accounts) {   // a game linking while signed out hears so, and why (the account's state text)
                const std::string &t = p.second->acc_text;
                u3o_relay_reason(p.second->client, t.empty() || t.compare(0, 9, "Signed in") == 0 ? std::string("Not signed in") : t);
                u3o_relay_refuse(p.second->client);
            }
            for (auto &p : g.accounts) {
                Account &a = *p.second;
                if (a.resume_at && now >= a.resume_at) {
                    a.resume_at = 0;
                    a.game_seen = false;
                    if (a.paused && !a.active && !game_running(a) && !g.lingering && in_use(a)) start_session(a);
                }
            }
            pump();
        }
        return drained();
    } catch (...) {
        return drained();
    }
}

Value page(const std::string &game) {
    try {
        return ::page(game);
    } catch (...) {
        return array();
    }
}

Value act(const std::string &game_in, const std::string &i, const std::string &k, const Value &value, const Value &host) {
    try {
        read_host(host);
        const std::string game = game_of(game_in);
        Account &a = acct(game);
        GamePage &pg = g.pages[game];
        // a Delete pressed once waits for the second press only until anything else happens
        if (i != "online:server_delete") pg.confirm_delete.clear();
        if (i != "online:account_delete") a.confirm_delete.clear();
        DnsBox &db = dns_of(game);
        if (i != "online:dns_delete") db.confirm_delete.clear();
        const std::string field = "online:field:";
        const std::string typed = value.kind == Value::String ? value.s : "";
        if (g.alive && i.compare(0, field.size(), field) == 0) {
            const std::string key = i.substr(field.size());
            std::string *target = key == "dns" ? &db.dns : key == "dns_name" ? &db.name : key == "user" ? &a.user : key == "pass" ? &a.pass
                                : key == "token" ? &a.token : key == "add" ? &a.add : key == "new_user" ? &a.new_user
                                : key == "new_pass" ? &a.new_pass : key == "new_pass2" ? &a.new_pass2
                                : key == "new_email" ? &a.new_email : key == "server_name" ? &pg.name
                                : key == "server_host" ? &pg.host : key == "rpcs3" ? &pg.rpcs3 : nullptr;
            if (target && k == "entry") {
                *target = typed;
                if (key == "dns") share_dns(game);
            } else if (target && k == "enter") {
                if (key == "dns") apply_dns(game);
                else if (key == "dns_name") save_dns(game);
                else if (key == "user" || key == "pass" || key == "token") save_login(game, a);
                else if (key == "new_email") create_account(game, a);
                else if (key == "add") add_friend_named(a, strip(a.add));
                else if (key == "server_name" || key == "server_host") add_server(game);
                else if (key == "rpcs3") import_rpcs3(game);
            }
        } else if (g.alive && k == "dropdown") {
            if (i == "online:server") { server_say(game, ""); pick_server(game, typed); }
            else if (i == "online:account") switch_account(game, a, typed);
            else if (i == "online:dns_saved") pick_dns(game, typed);
        } else if (g.alive && k == "button") {
            if (i == "online:connect") { if (a.active || a.paused || a.held) disconnect(a); else connect(a); }
            else if (i == "online:save") save_login(game, a);
            else if (i == "online:form_cancel") { close_form(a); say(a, ""); }
            else if (i == "online:account_add") { if (a.form_open && a.form_edit.empty()) close_form(a); else open_form(a, false); }
            else if (i == "online:account_edit") { if (a.form_open && !a.form_edit.empty()) close_form(a); else if (!a.current.empty()) open_form(a, true); }
            else if (i == "online:account_default") make_default(a);
            else if (i == "online:account_delete") delete_login(game, a);
            else if (i == "online:server_add") { pg.add_open = !pg.add_open; pg.import_open = false; server_say(game, ""); }
            else if (i == "online:server_cancel") { pg.add_open = false; server_say(game, ""); }
            else if (i == "online:server_save") add_server(game);
            else if (i == "online:server_delete") delete_server(game);
            else if (i == "online:server_import") { open_import(game); server_say(game, ""); }
            else if (i == "online:server_import_go") import_rpcs3(game);
            else if (i == "online:dns_check") apply_dns(game);
            else if (i == "online:dns_save") save_dns(game);
            else if (i == "online:dns_delete") delete_dns(game);
            else if (i == "online:create") create_account(game, a);
            else if (i == "online:resend") resend_token(game, a);
            else if (i == "online:add") add_friend_named(a, strip(a.add));
            else if (i.compare(0, 21, "online:friend_accept:") == 0) add_friend_named(a, i.substr(21));
            else if (i.compare(0, 22, "online:friend_decline:") == 0) remove_friend_named(a, i.substr(22));
            else if (i.compare(0, 21, "online:friend_remove:") == 0) remove_friend_named(a, i.substr(21));
            else if (i.compare(0, 21, "online:friend_cancel:") == 0) remove_friend_named(a, i.substr(21));
            else if (i.compare(0, 18, "online:recent_add:") == 0) add_friend_named(a, i.substr(18));
        }
        return drained();
    } catch (...) {
        return drained();
    }
}

// Before the game starts. Both games get the relay of their account when it has a saved login, signed in or not: the
// game plays online only through the launcher's session, so friends added, removed or accepted here and presence reach
// it at once (the relay forwards RPCN's notifications), and a sign-out here signs the game out too
// (N_LAUNCHER_SIGNED_OUT); a sign-in here later links it again. An account meant to connect starts signing in now
// (--play starts the game at once): the game's link waits for it. Uncharted 2 uses that session for rooms and plays under
// that account's name. Uncharted 3 on the default server also gets the login in use as the hand-off value (its helper
// needs the account name to start its RPCN part; with the relay it never signs in by itself). Without a saved login, or
// when the relay can't be opened, the old way stays: Uncharted 3 signs in itself (u3-rpcn.cfg) and the launcher's
// session closes (RPCN refuses a second sign-in of one account); Uncharted 2 plays LAN only.
Value handoff(const std::string &game_in, const Value &host) {
    Value set = Value::object(), unset = array();
    auto result = [&]() {
        Value r = Value::object();
        r.set("set", std::move(set));   // moved: no second copy of the secret values is left behind
        r.set("unset", std::move(unset));
        return r;
    };
    try {
        read_host(host);
        const std::string game = game_of(game_in);
        Account &a = acct(game);
        const bool live = g.alive && has_login(a);
        char relay_buf[64] = {};
        std::string relay;
        if (strip(dns_of(game).dns).empty()) {   // no Community DNS for this game, no online play: it starts LAN only
            if (game == "u2") unset.items = {Value::text(U2_RELAY_VAR), Value::text("UNCHARTED_U2MP_NPID"), Value::text(U2_HOST_VAR),
                                             Value::text(U2_RECENT_VAR)};
            else unset.items = {Value::text(HANDOFF_VAR), Value::text(RELAY_VAR)};
            server_say(game, U3O_DNS_UNREACHABLE, true);
            return result();
        }
        if (live && !g.lingering) auto_connect(a);   // not signed in yet (--play starts the game at once): start now
        if (game == "u2") {
            unset.items = {Value::text(U2_RELAY_VAR), Value::text("UNCHARTED_U2MP_NPID"), Value::text(U2_HOST_VAR),
                           Value::text(U2_RECENT_VAR)};
            if (live && u3o_relay_open(a.client, relay_buf, sizeof relay_buf, true) > 0) relay = relay_buf;
            SecureZeroMemory(relay_buf, sizeof relay_buf);
            if (!relay.empty()) {
                set.set(U2_RELAY_VAR, Value::text(relay));
                if (valid_name(a.me)) set.set("UNCHARTED_U2MP_NAME", Value::text(a.me));
                const Value *e = current_login(a);
                const std::string user = e ? text_of(e->get("user")) : "";
                if (valid_name(user)) set.set("UNCHARTED_U2MP_NPID", Value::text(user));   // the NpId others see
                // the server the launcher is signed in to: the game's link pings its UDP address server
                set.set(U2_HOST_VAR, Value::text(a.host));
                set.set(U2_RECENT_VAR, Value::text(narrow(recent_path("u2"))));   // where it notes the players met
                a.handed_off = true;
                a.shared = true;
            }
            wipe(relay);
            return result();
        }
        unset.items = {Value::text(HANDOFF_VAR), Value::text(RELAY_VAR)};
        if (live && u3o_relay_open(a.client, relay_buf, sizeof relay_buf, false) > 0) relay = relay_buf;
        SecureZeroMemory(relay_buf, sizeof relay_buf);
        // the official server's session of the login Uncharted 3 signs in with by itself (RPCN refuses it twice)
        Account *def = find_account(account_id(g.default_key, u3_self_login()));
        const bool relayed = !relay.empty();
        if (relayed) {   // the game uses this session (signed in now or later)
            set.set(RELAY_VAR, Value::text(relay));
            if (g.alive) { a.handed_off = true; a.shared = true; g.u3_relayed = true; }
        } else if (g.alive) {
            g.u3_relayed = false;
            if (a.is_default) pause_for_game(a);
            else if (def) pause_account(*def, "Paused: Uncharted 3 is running and signs in itself");
        }
        wipe(relay);
        if (g.alive && !g.u3_relayed && def) u3o_signout_wait(def->client, SIGNOUT_WAIT_MS);
        // The game gets the login in use: on the official server it signs in with it by itself; through a relay (any
        // other server) the relay answers its sign-in with this session's, but the game starts one only with an account
        // name and password set (helper rc_tick), and shows that name. Without either, it stayed signed out.
        if (a.is_default || relayed) {
            const Value *e = current_login(a);
            const std::string user = e ? text_of(e->get("user")) : "";
            std::string derived = e ? unprotect(e->get("password")) : "";
            if (valid_name(user) && !derived.empty()) {
                std::string dns = strip(dns_of("u3").dns);
                if (!valid_ipv4(dns)) dns = "";
                std::string token = unprotect(e->get("token"));
                std::vector<char> buf(1024, '\0');
                const int n = u3o_handoff_encode(dns.c_str(), user.c_str(), derived.c_str(), token.c_str(), buf.data(),
                                                 (int)buf.size());
                if (n > 0) set.set(HANDOFF_VAR, Value::text(std::string(buf.data(), n)));
                SecureZeroMemory(buf.data(), buf.size());
                wipe(token);
            }
            wipe(derived);
        }
        return result();
    } catch (...) {
        return result();
    }
}
void linger() {
    if (!g.alive) return;
    g.lingering = true;
    g.auto_start_at = 0;
    for (auto &p : g.accounts) {
        Account &a = *p.second;
        a.resume_at = 0;
        if (u3o_relay_state(a.client) != 2 && (a.active || a.held || a.paused)) {
            stop_session(a);
            a.paused = false;
        }
    }
}

bool linked() {
    for (auto &p : g.accounts)
        if (u3o_relay_state(p.second->client) == 2) return true;
    return false;
}

void close() {
    try {
        if (g.alive) {
            g.alive = false;
            for (auto &p : g.accounts) {
                p.second->active = false;
                u3o_shutdown(p.second->client);
            }
        }
        if (g.instance) {
            if (g.owner) ReleaseMutex(g.instance);
            CloseHandle(g.instance);
            g.instance = nullptr;
            g.owner = false;
        }
    } catch (...) {
    }
}

}  // namespace online
