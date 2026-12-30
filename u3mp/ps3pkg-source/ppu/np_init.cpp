// np_init.cpp - layer start (ps3net_start), the account config (USRDIR/ucmr/rpcn.cfg) and the SceNp* helpers the
// NP modules share.
#include "np_common.h"
#include "p2p.h"
#include "menu.h"
#include "rpcn.h"
#include "rpcn_password.h"
#include "sig.h"

namespace np {

namespace {
Cfg g_cfg;   // zero until ps3net_start parsed rpcn.cfg (inactive)

bool name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}
bool key_is(const char *k, uint32_t kl, const char *want) {
    return rt::str_len(want) == kl && rt::mem_cmp(k, want, kl) == 0;
}
void set_value(char *dst, uint32_t cap, const char *v, uint32_t vl) {
    if (vl >= cap) vl = cap - 1;
    rt::mem_copy(dst, v, vl);
    dst[vl] = 0;
}
}  // namespace

const Cfg &cfg() { return g_cfg; }
void cfg_set(const Cfg &c) { g_cfg = c; }

void cfg_parse(Cfg *out, const char *t, uint32_t len) {
    rt::mem_set(out, 0, sizeof *out);
    rt::str_copy(out->host, sizeof out->host, RELOADED_SERVER_IP);
    out->port = RELOADED_RPCN_PORT;
    uint32_t i = 0;
    while (i < len) {
        uint32_t s = i;
        while (i < len && t[i] != '\n') i++;
        uint32_t e = i++;
        while (e > s && (t[e - 1] == '\r' || t[e - 1] == ' ' || t[e - 1] == '\t')) e--;
        while (s < e && (t[s] == ' ' || t[s] == '\t')) s++;
        if (s == e || t[s] == '#') continue;
        uint32_t eq = s;
        while (eq < e && t[eq] != '=') eq++;
        if (eq == e) continue;
        uint32_t ke = eq;
        while (ke > s && (t[ke - 1] == ' ' || t[ke - 1] == '\t')) ke--;
        uint32_t vs = eq + 1;
        while (vs < e && (t[vs] == ' ' || t[vs] == '\t')) vs++;
        const char *k = t + s, *v = t + vs;
        uint32_t kl = ke - s, vl = e - vs;
        if (key_is(k, kl, "user")) set_value(out->user, sizeof out->user, v, vl);
        else if (key_is(k, kl, "password")) set_value(out->password, sizeof out->password, v, vl);
        else if (key_is(k, kl, "token")) set_value(out->token, sizeof out->token, v, vl);
        else if (key_is(k, kl, "host") && vl) set_value(out->host, sizeof out->host, v, vl);
        else if (key_is(k, kl, "dns") && vl < 16) {
            char a[16];
            uint32_t ip;
            set_value(a, sizeof a, v, vl);
            if (parse_ipv4(a, &ip)) rt::str_copy(out->dns, sizeof out->dns, a);
        }
        else if (key_is(k, kl, "region") && vl == 2) set_value(out->region, sizeof out->region, v, vl);
        else if (key_is(k, kl, "ip") && vl < 16) {
            char a[16];
            set_value(a, sizeof a, v, vl);
            if (!parse_ipv4(a, &out->ip)) out->ip = 0;
        }
        else if (key_is(k, kl, "port")) {
            uint32_t p = 0;
            for (uint32_t j = 0; j < vl && v[j] >= '0' && v[j] <= '9' && p < 65536; j++) p = p * 10 + (uint32_t)(v[j] - '0');
            if (p && p < 65536) out->port = (uint16_t)p;
        }
    }
    out->account = out->active = npid_name_ok(out->user);
}

bool cfg_save(const Cfg &c) {
    // the file holds the password (derived form) and the token: it is wiped from our heap afterwards
    const uint32_t cap = 512;
    char *t = (char *)rt::alloc_zero(cap);
    char *path = (char *)rt::alloc_zero(192);
    if (!t || !path) {
        rt::release(t);
        rt::release(path);
        return false;
    }
    const bool hashed = rpcn_pw::is_hex64(c.password);
    int n = rt::snprintf(t, cap, "# written by the R2 RPCN menu\nuser=%s\npassword=%s\ntoken=%s\nhost=%s\nport=%u\ndns=%s\n", c.user,
                         hashed ? c.password : "", c.token, c.host, c.port, c.dns);
    if (n > 0 && c.region[0]) n += rt::snprintf(t + n, cap - (uint32_t)n, "region=%s\n", c.region);
    rt::snprintf(path, 192, "%s/ucmr", rt::usrdir());
    rt::dir_make(path);
    rt::snprintf(path, 192, "%s/ucmr/rpcn.cfg", rt::usrdir());
    const bool ok = n > 0 && rt::file_write(path, t, (uint32_t)rt::str_len(t));
    rt::mem_set(t, 0, cap);
    rt::release(t);
    rt::release(path);
    if (!ok) rt::log("ps3net: could not write rpcn.cfg");
    return ok;
}

bool parse_ipv4(const char *s, uint32_t *ip) {
    uint32_t v = 0, part = 0, digits = 0, dots = 0;
    for (;; s++) {
        if (*s >= '0' && *s <= '9') {
            part = part * 10 + (uint32_t)(*s - '0');
            if (++digits > 3 || part > 255) return false;
        } else if ((*s == '.' && dots < 3) || (!*s && dots == 3)) {
            if (!digits) return false;
            v = v << 8 | part;
            part = digits = 0;
            if (!*s) break;
            dots++;
        } else {
            return false;
        }
    }
    *ip = v;
    return true;
}

bool npid_name_ok(const char *s) {
    if (!s) return false;
    uint32_t n = 0;
    for (; s[n]; n++)
        if (n >= 16 || !name_char(s[n])) return false;
    return n >= 3;
}

void npid_write(uint8_t *d, const char *name) {
    rt::mem_set(d, 0, NPID_SIZE);
    for (uint32_t i = 0; i < 16 && name[i]; i++) d[i] = (uint8_t)name[i];
    d[28] = 1;   // reserved[0] (RPCS3 sets it; sceNpUtilCmpNpId compares it)
}

bool npid_read(const uint8_t *s, char out[17]) {
    out[0] = 0;
    if (s[16] || s[17] || s[18] || s[19]) return false;   // term, dummy
    uint32_t n = 0;
    for (; n < 16 && s[n]; n++) {
        if (!name_char((char)s[n])) { out[0] = 0; return false; }
        out[n] = (char)s[n];
    }
    out[n] = 0;
    return n > 0;
}

void str_put(uint8_t *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    for (; s && s[i] && i + 1 < cap; i++) d[i] = (uint8_t)s[i];
    for (; i < cap; i++) d[i] = 0;
}

void str_get(char *dst, uint32_t cap, uint32_t a) {
    dst[0] = 0;
    if (!a || !cap) return;
    const char *s = (const char *)rt::ptr(a);
    if (!s) return;
    uint32_t i = 0;
    for (; i + 1 < cap && s[i]; i++) dst[i] = s[i];
    dst[i] = 0;
}

void user_info_write(uint8_t *d, const char *npid, const char *online_name) {
    npid_write(d, npid);
    str_put(d + NPID_SIZE, ONLINE_NAME_SIZE, online_name && online_name[0] ? online_name : npid);
    str_put(d + NPID_SIZE + ONLINE_NAME_SIZE, AVATAR_URL_SIZE, "");
}

void region_code(char out[3]) {
    if (g_cfg.region[0]) { rt::str_copy(out, 3, g_cfg.region); return; }
    const char *t = rt::config().title_id;
    char r = t[2];   // B?US / B?ES / B?JS / B?AS / B?KS; NPUA / NPEA / NPJA / NPHA
    if (t[0] == 'N' && t[1] == 'P') r = t[2] == 'U' ? 'U' : t[2] == 'E' ? 'E' : t[2] == 'J' ? 'J' : t[2] == 'H' ? 'A' : 'U';
    const char *c = r == 'E' ? "gb" : r == 'J' ? "jp" : r == 'A' ? "hk" : r == 'K' ? "kr" : "us";
    rt::str_copy(out, 3, c);
}

}  // namespace np

// cellSysmoduleLoadModule(u16 id). The game's first calls of it are trial loads of its system modules, before the
// network modules are there. The first one writes the package and the free memory to the log, so a start that the
// game stops after this point still leaves a line; the layer itself starts later. (Uncharted 3 has already checked
// its memory plan and its "code and data" budget by then: a start it stops there leaves no line.)
extern "C" int32_t np_first_module_load(uint32_t id) {
    static bool noted;
    if (!noted) {
        noted = true;
        const rt::Config &rc = rt::config();
        rt::log("ps3net: the game's first module load (0x%04x), layer %s, package %s", id & 0xffff, rc.layer_version, rc.build);
        rt::memory_note();
    }
    return rt::orig(0x32267a31);
}
UCMR_HOOK_EARLY(0x32267a31, np_first_module_load)

// Runs on the game's thread (its first hooked call): the buffers come from our heap, not from the game's stack.
// The layer owns NP from here on, with or without an account: without one the game sees a console that is not signed
// in, and the R2 RPCN menu (rpcn_menu.cpp) adds the account and signs in while the game runs.
extern "C" void ps3net_start() {
    struct Buf {
        char path[192];
        char text[1024];
        np::Cfg cfg;
    };
    Buf *b = (Buf *)rt::alloc_zero(sizeof(Buf));
    const rt::Config &rc = rt::config();
    rt::log("ps3net: layer %s, package %s, game %u (%s)", rc.layer_version, rc.build, rc.game, rc.title_id);
    rt::memory_note();
    if (!b) { rt::log("ps3net: no memory: PSN calls pass through"); return; }
    rt::snprintf(b->path, sizeof b->path, "%s/ucmr/rpcn.cfg", rt::usrdir());
    int32_t n = rt::file_read(b->path, b->text, sizeof b->text - 1);
    np::cfg_parse(&b->cfg, b->text, n > 0 ? (uint32_t)n : 0);   // (no file: the defaults)
    if (n <= 0) rt::log("ps3net: no rpcn.cfg yet: not signed in until the R2 RPCN menu sets up an account");
    else if (!b->cfg.account) rt::log("ps3net: rpcn.cfg has no valid user: not signed in until the R2 RPCN menu sets one");
    b->cfg.active = true;
    np::cfg_set(b->cfg);
    rt::mem_set(b, 0, sizeof(Buf));   // the password and the token are not left behind
    rt::release(b);
    // never log the password or the token
    char region[3];
    np::region_code(region);
    const np::Cfg &k = np::cfg();
    if (k.account)
        rt::log("ps3net: RPCN account %s on %s:%u, region %s, password %s, token %s", k.user, k.host, k.port, region,
                k.password[0] ? (rt::str_len(k.password) == 64 ? "set (hash)" : "set") : "empty", k.token[0] ? "set" : "none");
    if (k.ip) rt::log("ps3net: rpcn.cfg carries an address for %s (used when DNS has no answer)", k.host);
    if (k.dns[0]) rt::log("ps3net: the game's lookups go to the DNS server set in the R2 RPCN menu");
    np::mgr_init();
    np::basic_init();
    np::util_init();
    np::m2_init();
    sig::init();
    p2p::start();
    rpcn::start();
    menu::init();
}
