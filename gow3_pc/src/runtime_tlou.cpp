/* System functions that The Last of Us Remastered imports and the Uncharted games do not. Nothing here depends on the
 * game: a function another game needs too is answered the same way. The game plays offline, so its online ones answer
 * as on a console that is signed out. The answers follow ravencaio's tlou-remastered-pc (GPL-2.0-or-later). */
#include "runtime.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>

namespace {

constexpr int32_t code(uint32_t value) { return static_cast<int32_t>(value); }
constexpr int32_t kernel_error(uint32_t number) { return code(0x80020000u | number); }
constexpr uint32_t kNoEntry = 2, kNoProcess = 3, kNoMemory = 12, kFault = 14, kInvalid = 22;
constexpr int32_t kSignedOut = code(0x80550006), kNpInvalidArgument = code(0x80550003);
constexpr int32_t kNetUnreachable = code(0x80410133);
constexpr int32_t kHttpNetwork = code(0x80431063), kHttpInvalidValue = code(0x80431077);
constexpr int32_t kHttpOutOfMemory = code(0x80431022), kHttpFieldNotFound = code(0x80432025);
constexpr int32_t kVoiceNull = code(0x8029000b), kImeNull = code(0x80BC0004), kPictureError = code(0x80650001);
constexpr int32_t kBadDescriptor = 9;

ABI int32_t ok() { return 0; }
ABI int32_t signed_out() { return kSignedOut; }
ABI int32_t new_handle() { static int32_t next; return __atomic_add_fetch(&next, 1, __ATOMIC_RELAXED); }

/* ---- kernel ---- */
uint64_t main_segments[4][3]; /* address, size, ELF flags */
uint32_t main_segment_count;

struct ModuleSegment { uint64_t address; uint32_t size; int32_t protection; };
struct ModuleInfo {
    uint64_t size;
    char name[256];
    ModuleSegment segments[4];
    uint32_t segment_count;
    uint8_t fingerprint[20];
};
static_assert(sizeof(ModuleInfo) == 352, "OrbisKernelModuleInfo layout");

/* The game is the one module the runtime reports. */
ABI int32_t module_list(int32_t *handles, uint64_t capacity, uint64_t *count) {
    if (!handles || !count) return kernel_error(kFault);
    if (!capacity) return kernel_error(kNoMemory);
    handles[0] = 0;
    *count = 1;
    return 0;
}
ABI int32_t module_info(int32_t handle, ModuleInfo *info) {
    if (!info) return kernel_error(kFault);
    if (info->size < sizeof(*info)) return kernel_error(kInvalid);
    if (handle || !main_segment_count) return kernel_error(kNoProcess);
    const uint64_t size = info->size;
    *info = {};
    info->size = size;
    std::strcpy(info->name, "eboot.bin");
    for (uint32_t i = 0; i < main_segment_count; ++i) {
        const uint64_t flags = main_segments[i][2]; /* ELF: execute 1, write 2, read 4; the PS4's: read 1, write 2, execute 4 */
        info->segments[i] = {main_segments[i][0], static_cast<uint32_t>(main_segments[i][1]),
                             (flags & 4 ? 1 : 0) | (flags & 2 ? 2 : 0) | (flags & 1 ? 4 : 0)};
    }
    info->segment_count = main_segment_count;
    return 0;
}
ABI int32_t load_start_module(const char *path, uint64_t, const void *, uint32_t, const void *, int32_t *result) {
    std::printf("Runtime: sceKernelLoadStartModule(%s): not available\n", path ? path : "(null)");
    if (result) *result = 0;
    return kernel_error(kNoEntry);
}
ABI int32_t find_symbol(int32_t handle, const char *symbol, void **address) {
    std::printf("Runtime: sceKernelDlsym(%d, %s): not available\n", handle, symbol ? symbol : "(null)");
    if (address) *address = nullptr;
    return kernel_error(kNoProcess);
}

ABI int32_t no_module_info() { return kernel_error(kNoProcess); }
/* libc's heap asks where to note its allocations: a mask that is off and a table that stays empty. */
ABI void heap_trace_info(uint8_t *info) {
    static uint64_t mask, table[64];
    if (!info) return;
    uint64_t *const at[] = {&mask, table};
    std::memset(info + 8, 0, 8);
    std::memcpy(info + 16, at, sizeof(at));
}
ABI uint64_t swap64(uint64_t value) { return __builtin_bswap64(value); }
ABI int32_t no_disc_map() { return code(0x81100004); }

/* ---- sockets: there are none, as in runtime_services.cpp ---- */
ABI int32_t bad_socket() { *runtime_errno() = kBadDescriptor; return -1; }
ABI int32_t net_unreachable() { return kNetUnreachable; }

/* ---- HTTP: addresses and headers are text work; every transfer fails as unplugged ---- */
ABI int32_t http_no_response() { return kHttpNetwork; }

enum Part { kScheme, kUser, kPassword, kHost, kPath, kQuery, kFragment, kParts };
struct UriElement {
    int32_t opaque;
    char *part[kParts];
    uint16_t port;
    uint8_t reserved[10];
};
static_assert(sizeof(UriElement) == 80, "SceHttpUriElement layout");

uint16_t default_port(std::string_view scheme) { return scheme == "http" ? 80 : scheme == "https" ? 443 : 0; }

/* Splits an address. Without a pool it only tells how large the pool must be. */
ABI int32_t uri_parse(UriElement *out, const char *uri, char *pool, uint64_t *require, uint64_t prepared) {
    if (!uri) return kHttpInvalidValue;
    std::string_view rest = uri, part[kParts];
    const auto take = [&rest](size_t length) {
        const std::string_view head = rest.substr(0, length);
        rest.remove_prefix(head.size());
        return head;
    };
    bool opaque = false;
    uint16_t port = 0;
    if (const size_t mark = rest.find("://"); mark != rest.npos) {
        part[kScheme] = take(mark);
        take(3);
        std::string_view host = take(std::min(rest.find_first_of("/?#"), rest.size()));
        if (const size_t at = host.find('@'); at != host.npos) {
            const std::string_view login = host.substr(0, at);
            const size_t colon = login.find(':');
            part[kUser] = login.substr(0, colon);
            if (colon != login.npos) part[kPassword] = login.substr(colon + 1);
            host.remove_prefix(at + 1);
        }
        const size_t colon = host.find(':');
        part[kHost] = host.substr(0, colon);
        if (colon != host.npos) port = static_cast<uint16_t>(std::strtoul(std::string(host.substr(colon + 1)).c_str(), nullptr, 10));
    } else if (const size_t colon = rest.find(':'); colon != rest.npos) {
        part[kScheme] = take(colon);
        take(1);
        opaque = true;
    }
    part[kPath] = take(std::min(rest.find_first_of("?#"), rest.size()));
    if (!rest.empty() && rest[0] == '?') part[kQuery] = take(std::min(rest.find('#'), rest.size()));
    part[kFragment] = rest;
    if (!port) port = default_port(part[kScheme]);

    uint64_t need = 0;
    for (const std::string_view text : part) need += text.size() + 1;
    if (require) *require = need;
    if (!pool) return out || require ? 0 : kHttpInvalidValue;
    if (prepared < need) return kHttpOutOfMemory;
    if (!out) return kHttpInvalidValue;
    *out = {};
    out->opaque = opaque;
    out->port = port;
    for (int i = 0; i < kParts; ++i) {
        out->part[i] = pool;
        pool = std::copy(part[i].begin(), part[i].end(), pool);
        *pool++ = 0;
    }
    return 0;
}
/* The reverse; each option bit asks for one part. */
ABI int32_t uri_build(char *out, uint64_t *require, uint64_t prepared, const UriElement *in, uint32_t option) {
    if (!in) return kHttpInvalidValue;
    const auto part = [in](Part i) { return std::string_view(in->part[i] ? in->part[i] : ""); };
    std::string text;
    if ((option & 1) && !part(kScheme).empty()) text.append(part(kScheme)).append(in->opaque ? ":" : "://");
    if ((option & 16) && !part(kUser).empty()) {
        text += part(kUser);
        if ((option & 32) && !part(kPassword).empty()) text.append(":").append(part(kPassword));
        text += '@';
    }
    if (option & 2) text += part(kHost);
    if ((option & 4) && in->port && in->port != default_port(part(kScheme))) text += ":" + std::to_string(in->port);
    if (option & 8) text += part(kPath);
    if (option & 64) text += part(kQuery);
    if (option & 128) text += part(kFragment);
    if (require) *require = text.size() + 1;
    if (!out) return require ? 0 : kHttpInvalidValue;
    if (prepared < text.size() + 1) return kHttpOutOfMemory;
    std::memcpy(out, text.c_str(), text.size() + 1);
    return 0;
}
/* The value of one field in a block of response headers; its name in any case. */
ABI int32_t parse_header(const char *header, uint64_t length, const char *field, const char **value, uint64_t *value_length) {
    if (!header || !field) return kHttpInvalidValue;
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    const std::string_view name = field;
    for (std::string_view rest(header, length); !rest.empty();) {
        std::string_view line = rest.substr(0, rest.find_first_of("\r\n"));
        rest.remove_prefix(std::min(line.size() + 1, rest.size()));
        if (line.size() <= name.size() || line[name.size()] != ':' ||
            !std::equal(name.begin(), name.end(), line.begin(), [&](char a, char b) { return lower(a) == lower(b); }))
            continue;
        line.remove_prefix(name.size() + 1);
        line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
        if (value) *value = line.data();
        if (value_length) *value_length = line.size();
        return 0;
    }
    return kHttpFieldNotFound;
}

/* ---- dialogs of the online services: opened, they are at once finished as closed by the player ---- */
enum DialogStatus : int32_t { kDialogNone = 0, kDialogReady = 1, kDialogFinished = 3 };
constexpr int32_t kDialogNotReady = code(0x80B80003), kDialogTwice = code(0x80B80004);
template <int> struct Dialog {
    static inline int32_t status = kDialogNone;
    static ABI int32_t init() {
        if (status != kDialogNone) return kDialogTwice;
        status = kDialogReady;
        return 0;
    }
    static ABI int32_t open(const void *) {
        if (status == kDialogNone) return kDialogNotReady;
        status = kDialogFinished;
        return 0;
    }
    static ABI int32_t get_status() { return status; }
    static ABI int32_t result(int32_t *out) {
        if (out) *out = 1; /* closed by the player */
        return 0;
    }
    static ABI int32_t term() {
        if (status == kDialogNone) return kDialogNotReady;
        status = kDialogNone;
        return 0;
    }
};
using Invitation = Dialog<0>;
using Facebook = Dialog<1>;

/* ---- the rest ---- */
ABI int32_t no_country(int32_t, char *country) { return country ? kSignedOut : kNpInvalidArgument; }
ABI int32_t voice_mute(uint32_t, uint32_t *muted) { if (!muted) return kVoiceNull; *muted = 0; return 0; }
ABI int32_t voice_volume(uint32_t, float *volume) { if (!volume) return kVoiceNull; *volume = 1.0f; return 0; }
ABI int32_t keyboard_open(int32_t, const void *param) { return param ? 0 : kImeNull; }
ABI int32_t keyboard_ids(int32_t user, int32_t *ids) { /* the user, then up to five keyboards: none */
    if (!ids) return kImeNull;
    std::fill_n(ids, 6, 0);
    ids[0] = user;
    return 0;
}
ABI int32_t remote_play_status(int32_t, int32_t *status) { if (status) *status = 0; return 0; } /* not connected */
/* JPEG and PNG: only for pictures from the network and for the photo mode's shared pictures. */
ABI int32_t picture_unsupported() {
    static bool told;
    if (!told) std::puts("Runtime: picture decoder or encoder requested: not available");
    told = true;
    return kPictureError;
}

const RuntimeExport exports[] = {
    {"sceKernelGetModuleList", module_list}, {"sceKernelGetModuleInfo", module_info},
    {"sceKernelLoadStartModule", load_start_module}, {"sceKernelDlsym", find_symbol}, {"sceKernelSync", ok},
    {"getsockopt", bad_socket}, {"shutdown", bad_socket}, {"getpeername", bad_socket}, {"recvfrom", bad_socket},
    {"sendto", bad_socket}, {"getsockname", bad_socket}, {"sceNetGetpeername", net_unreachable}, {"sceNetCtlInit", ok},
    {"sceHttpUriParse", uri_parse}, {"sceHttpUriBuild", uri_build}, {"sceHttpParseResponseHeader", parse_header},
    {"sceHttpGetAllResponseHeaders", http_no_response}, {"sceHttpRemoveRequestHeader", ok}, {"sceHttpsSetSslCallback", ok},
    {"sceInvitationDialogInitialize", Invitation::init}, {"sceInvitationDialogOpen", Invitation::open},
    {"sceInvitationDialogUpdateStatus", Invitation::get_status}, {"sceInvitationDialogGetResult", Invitation::result},
    {"sceInvitationDialogTerminate", Invitation::term},
    {"sceNpSnsFacebookDialogInitialize", Facebook::init}, {"sceNpSnsFacebookDialogOpen", Facebook::open},
    {"sceNpSnsFacebookDialogUpdateStatus", Facebook::get_status}, {"sceNpSnsFacebookDialogGetResult", Facebook::result},
    {"sceNpSnsFacebookDialogTerminate", Facebook::term},
    {"sceNpSnsFacebookCreateRequest", new_handle}, {"sceNpSnsFacebookDeleteRequest", ok},
    {"sceNpSnsFacebookAbortRequest", ok}, {"sceNpSnsFacebookGetAccessToken", signed_out},
    {"sceNpCreateRequest", new_handle}, {"sceNpGetAccountCountry", no_country},
    {"sceNpInGameMessageInitialize", new_handle}, {"sceNpInGameMessageCreateHandle", new_handle},
    {"sceNpInGameMessagePrepare", signed_out}, {"sceNpInGameMessageSendData", signed_out},
    {"sceNpInGameMessageAbortHandle", ok}, {"sceNpInGameMessageTerminate", ok},
    {"sceNpAuthCreateRequest", new_handle}, {"sceNpAuthAbortRequest", ok},
    {"sceNpLookupCreateRequest", new_handle},
    {"sceNpSignalingGetConnectionFromNpId", signed_out}, {"sceNpSignalingGetPeerNetInfoResult", signed_out},
    {"sceNpWebApiCreateHandle", signed_out}, {"sceNpWebApiCreateServicePushEventFilter", signed_out},
    {"sceNpWebApiRegisterServicePushEventCallback", signed_out}, {"sceNpWebApiDeleteServicePushEventFilter", ok},
    {"sceNpCommerceShowPsStoreIcon", ok}, {"sceNpCommerceHidePsStoreIcon", ok},
    {"sceAppContentAddcontEnqueueDownload", signed_out},
    {"sceVoiceGetMuteFlag", voice_mute}, {"sceVoiceSetMuteFlag", ok}, {"sceVoiceSetMuteFlagAll", ok},
    {"sceVoiceGetVolume", voice_volume}, {"sceVoiceSetVolume", ok},
    {"sceImeUpdate", ok}, {"sceImeKeyboardOpen", keyboard_open}, {"sceImeKeyboardClose", ok},
    {"sceImeKeyboardGetResourceId", keyboard_ids},
    {"sceRemoteplayGetConnectionStatus", remote_play_status}, {"sceRemoteplayTerminate", ok},
    {"sceKernelIsNeoMode", ok}, {"sceKernelInternalMemoryGetModuleSegmentInfo", no_module_info},
    {"sceKernelGetModuleInfoForUnwind", no_module_info}, {"sceLibcHeapGetTraceInfo", heap_trace_info},
    {"sceNetHtonll", swap64}, {"sceNetNtohll", swap64}, {"sceNpGetAccountIdA", signed_out},
    {"sceNpWebApiCreateExtdPushEventFilter", signed_out}, {"sceNpWebApiRegisterExtdPushEventCallback", signed_out},
    {"sceNpWebApiDeleteExtdPushEventFilter", ok}, {"sceNpWebApiUnregisterExtdPushEventCallback", ok},
    {"sceNpWebApiSendRequest2", signed_out}, {"sceDiscMapFunc_7C980FFB0AA27E7A", no_disc_map},
    {"sceCoredumpRegisterCoredumpHandler", ok}, {"sceCoredumpWriteUserData", ok},
    {"sceJpegDecQueryMemorySize", picture_unsupported}, {"sceJpegDecCreate", picture_unsupported},
    {"sceJpegDecParseHeader", picture_unsupported}, {"sceJpegDecDecode", picture_unsupported}, {"sceJpegDecDelete", ok},
    {"sceJpegEncQueryMemorySize", picture_unsupported}, {"sceJpegEncCreate", picture_unsupported},
    {"sceJpegEncEncode", picture_unsupported}, {"sceJpegEncDelete", ok},
    {"scePngDecQueryMemorySize", picture_unsupported}, {"scePngDecCreate", picture_unsupported},
    {"scePngDecParseHeader", picture_unsupported}, {"scePngDecDecode", picture_unsupported}, {"scePngDecDelete", ok},
};

}  // namespace

const char *runtime_tlou_symbol(const char *nid) {
    static const struct { const char *nid, *symbol; } names[] = {
#include "import_names_tlou.inc"
    };
    const auto *found = std::find_if(std::begin(names), std::end(names), [nid](const auto &n) { return !std::strcmp(n.nid, nid); });
    return found == std::end(names) ? nullptr : found->symbol;
}
void runtime_set_main_segments(const uint64_t (*segments)[3], uint32_t count) {
    main_segment_count = std::min<uint32_t>(count, 4);
    std::copy_n(&segments[0][0], main_segment_count * 3, &main_segments[0][0]);
}
uintptr_t runtime_tlou_resolve(const char *name) { return runtime_is_tlou() ? RUNTIME_LOOKUP(exports, name) : 0; }
