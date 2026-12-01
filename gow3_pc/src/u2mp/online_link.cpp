// u2mp online link: loads the online library (u2_online.dll / u2_online.so / u2_online.dylib) and calls the
// functions of u2_online_abi.h in it (online_link.h).
//
// The library holds Uncharted 2's online link (rooms, signaling, peer datagrams) and queues datagrams and events itself,
// so recv and poll never wait. One lock keeps its functions single-threaded: the game's threads call them one at a time.
#include "online_link.h"

#include <cstdlib>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace u2mp::online_link {
namespace {

std::mutex g_m;   // one call at a time

struct Fns {
    u2o_abi_fn abi;
    u2o_open_fn open;
    u2o_state_fn state;
    u2o_poll_fn poll;
    u2o_close_fn close;
    u2o_find_world_fn find_world;
    u2o_create_room_fn create_room;
    u2o_join_room_fn join_room;
    u2o_leave_room_fn leave_room;
    u2o_search_rooms_fn search_rooms;
    u2o_set_room_external_fn set_room_external;
    u2o_set_room_internal_fn set_room_internal;
    u2o_set_member_internal_fn set_member_internal;
    u2o_members_external_fn members_external;
    u2o_peer_address_fn peer_address;
    u2o_peer_connect_fn peer_connect;
    u2o_peer_disconnect_fn peer_disconnect;
    u2o_peer_state_fn peer_state;
    u2o_send_fn send;
    u2o_recv_fn recv;
    u2o_identity_fn identity;
    u2o_friends_fn friends;
    u2o_set_presence_fn set_presence;
    u2o_send_message_fn send_message;
    u2o_set_owner_rank_fn set_owner_rank;
    u2o_friend_requests_fn friend_requests;
    u2o_add_friend_fn add_friend;
    u2o_remove_friend_fn remove_friend;
    u2o_record_score_fn record_score;
    u2o_get_scores_fn get_scores;
};
Fns f{};
bool g_loaded = false;

void *load(const Path &path) {
#ifdef _WIN32
    std::wstring p = path;   // LOAD_WITH_ALTERED_SEARCH_PATH needs a full path with backslashes
    for (wchar_t &c : p)
        if (c == L'/') c = L'\\';
    return (void *)LoadLibraryExW(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void *find(void *lib, const char *name) {
#ifdef _WIN32
    return (void *)GetProcAddress((HMODULE)lib, name);
#else
    return dlsym(lib, name);
#endif
}

// every function of the ABI, or false (`missing` names the first one absent)
bool resolve(void *lib, const char *&missing) {
#define U2O_GET(name)                                                    \
    if (!(*(void **)&f.name = find(lib, "u2o_" #name))) {               \
        missing = "u2o_" #name;                                          \
        return false;                                                    \
    }
    U2O_GET(abi) U2O_GET(open) U2O_GET(state) U2O_GET(poll) U2O_GET(close) U2O_GET(find_world) U2O_GET(create_room)
    U2O_GET(join_room) U2O_GET(leave_room) U2O_GET(search_rooms) U2O_GET(set_room_external) U2O_GET(set_room_internal)
    U2O_GET(set_member_internal) U2O_GET(members_external) U2O_GET(peer_address) U2O_GET(peer_connect)
    U2O_GET(peer_disconnect) U2O_GET(peer_state) U2O_GET(send) U2O_GET(recv) U2O_GET(identity) U2O_GET(friends)
    U2O_GET(set_presence) U2O_GET(send_message) U2O_GET(set_owner_rank) U2O_GET(friend_requests) U2O_GET(add_friend)
    U2O_GET(remove_friend) U2O_GET(record_score) U2O_GET(get_scores)
#undef U2O_GET
    return true;
}

}  // namespace

bool env_path(const char *name, Path &path) {
    constexpr size_t kCap = 1024;
#ifdef _WIN32
    const std::wstring wide(name, name + std::strlen(name));
    wchar_t value[kCap];
    const DWORD n = GetEnvironmentVariableW(wide.c_str(), value, DWORD(kCap));
    if (!n || n >= kCap) return false;
    path.assign(value, n);
#else
    const char *value = std::getenv(name);
    if (!value || !*value || std::strlen(value) >= kCap) return false;
    path = value;
#endif
    return true;
}

bool start(const Path &library, std::string &why) {
    static bool tried = false;
    if (tried) {
        why = g_loaded ? "" : "the online library did not load before";
        return g_loaded;
    }
    tried = true;
    void *lib = load(library);
    if (!lib) {
#ifdef _WIN32
        why = "u2_online.dll did not load (Windows error " + std::to_string(GetLastError()) + ")";
#else
        const char *e = dlerror();
        why = std::string("the online library did not load (") + (e ? e : "unknown error") + ")";
#endif
        return false;
    }
    const char *missing = nullptr;
    if (!resolve(lib, missing)) {
        why = std::string("the online library has no ") + missing;
        return false;
    }
    if (const int have = f.abi(); have != U2O_ABI) {
        why = "the online library has ABI " + std::to_string(have) + ", this build needs " + std::to_string(int(U2O_ABI));
        return false;
    }
    g_loaded = true;
    return true;
}

bool alive() { return g_loaded; }

#define U2O_CALL(fail, expr)                    \
    std::lock_guard<std::mutex> l(g_m);         \
    if (!g_loaded) return fail;                 \
    return expr

int abi() { U2O_CALL(0, f.abi()); }
int open(const char *relay, const char *com_id) { U2O_CALL(0, f.open(relay, com_id)); }
int state(char *text, int cap) {
    std::lock_guard<std::mutex> l(g_m);
    if (!g_loaded) {
        if (text && cap > 0) text[0] = 0;
        return U2O_FAILED;
    }
    return f.state(text, cap);
}
int poll(U2oEvent *e) { U2O_CALL(0, f.poll(e)); }
void close() {
    std::lock_guard<std::mutex> l(g_m);
    if (g_loaded) f.close();
}
uint64_t find_world() { U2O_CALL(0, f.find_world()); }
uint64_t create_room(uint32_t world, const U2oCreate *c) { U2O_CALL(0, f.create_room(world, c)); }
uint64_t join_room(uint64_t room_id, const uint8_t *member_bin, uint32_t member_bin_len, uint8_t team) {
    U2O_CALL(0, f.join_room(room_id, member_bin, member_bin_len, team));
}
uint64_t leave_room(uint64_t room_id) { U2O_CALL(0, f.leave_room(room_id)); }
uint64_t search_rooms(uint32_t world, const U2oSearch *s) { U2O_CALL(0, f.search_rooms(world, s)); }
uint64_t set_room_external(uint64_t room_id, const U2oAttr *attrs, uint32_t count) {
    U2O_CALL(0, f.set_room_external(room_id, attrs, count));
}
uint64_t set_room_internal(uint64_t room_id, uint32_t flag_filter, uint32_t flag_attr, const U2oAttr *attrs,
                           uint32_t count) {
    U2O_CALL(0, f.set_room_internal(room_id, flag_filter, flag_attr, attrs, count));
}
uint64_t set_member_internal(uint64_t room_id, uint16_t member_id, uint8_t team, const uint8_t *bin, uint32_t len) {
    U2O_CALL(0, f.set_member_internal(room_id, member_id, team, bin, len));
}
uint64_t members_external(uint64_t room_id) { U2O_CALL(0, f.members_external(room_id)); }
uint64_t peer_address(const char *npid) { U2O_CALL(0, f.peer_address(npid)); }
int peer_connect(const char *npid, const uint8_t ip[4], uint16_t port) { U2O_CALL(0, f.peer_connect(npid, ip, port)); }
void peer_disconnect(const char *npid) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_loaded) f.peer_disconnect(npid);
}
int peer_state(const char *npid, uint32_t *rtt_us) { U2O_CALL(0, f.peer_state(npid, rtt_us)); }
int send(const char *npid, uint16_t dst_vport, uint16_t src_vport, const uint8_t *data, uint32_t len) {
    U2O_CALL(0, f.send(npid, dst_vport, src_vport, data, len));
}
int recv(uint16_t vport, uint8_t *data, uint32_t cap, char npid[20]) { U2O_CALL(0, f.recv(vport, data, cap, npid)); }
int identity(char npid[20], char name[52]) { U2O_CALL(0, f.identity(npid, name)); }
int friends(U2oFriend *out, int cap) { U2O_CALL(0, f.friends(out, cap)); }
uint64_t set_presence(const char *title, const char *status, const char *comment, const uint8_t *data, uint32_t len) {
    U2O_CALL(0, f.set_presence(title, status, comment, data, len));
}
uint64_t send_message(const char *const *npids, uint32_t count, const U2oMessage *m) {
    U2O_CALL(0, f.send_message(npids, count, m));
}
uint64_t set_owner_rank(uint64_t room_id, const uint16_t *member_ids, uint32_t count) {
    U2O_CALL(0, f.set_owner_rank(room_id, member_ids, count));
}
int friend_requests(int in, char *out, int cap) { U2O_CALL(0, f.friend_requests(in, out, cap)); }
uint64_t add_friend(const char *npid) { U2O_CALL(0, f.add_friend(npid)); }
uint64_t remove_friend(const char *npid) { U2O_CALL(0, f.remove_friend(npid)); }
uint64_t record_score(uint32_t board, int64_t score, const char *comment, const uint8_t *info, uint32_t info_len) {
    U2O_CALL(0, f.record_score(board, score, comment, info, info_len));
}
uint64_t get_scores(uint32_t board, int mode, uint32_t start, uint32_t count) {
    U2O_CALL(0, f.get_scores(board, mode, start, count));
}

#undef U2O_CALL

}  // namespace u2mp::online_link
