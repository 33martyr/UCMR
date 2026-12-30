// updater.cpp (in uncharted_native.dll) keeps the launcher itself up to date from the project's releases on GitHub;
// it took over from launcher/updater.py.
//
// The installed version is read from the VERSION file that tools/package_windows.sh puts in every package. Running
// straight from a source checkout means there is no VERSION file, and then no update is ever offered. The update runs
// in four stages:
//   1. latest       pick the highest release above the installed version that carries a UCMR_windows.zip (or older Uncharted-windows.zip) asset
//                   with a published SHA-256 (GitHub's "digest" field on the asset)
//   2. download     fetch that zip into update\ and verify its size and SHA-256; when the connection hangs or drops,
//                   reconnect and resume from the last byte received (HTTP Range)
//   3. stage        unzip it into update\staged and verify it (required files present, VERSION matches)
//   4. start_apply  launch the installer that ships inside the new version (its launcher core, through
//                   launcher\native\game_starter.exe --apply-update),
//                   which holds off until this launcher has exited, exchanges the program folders with rollback on failure,
//                   and starts the new launcher
// analysis\ (saves, settings, logs, shader cache) is never modified. Setting UNCHARTED_UPDATE_API makes the check read
// a different releases list, for tests; plain http is then accepted for 127.0.0.1 only.

#include "native.h"
#include "json.h"
#include "web.h"
#ifdef _WIN32
#include "inflate.h"   // the zip reader (Linux reads its tarball through zlib, whose inflate() would clash with it)
#endif

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>
#include "port.h"
#include "update_keys.h"
#include "../../u3mp/helper-source/u3_bearssl.h"   // BearSSL's public headers; BearSSL is its own C unit (build.sh)

// BearSSL's system random seeder, which its TLS engine refers to: the signature check needs no random numbers, so none
br_prng_seeder br_prng_seeder_system(const char **name) {
    if (name) *name = "none";
    return nullptr;
}
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#else
// Linux: HTTPS through libcurl, SHA-256 from sha256.h, the tarball through zlib, the swap by the staged version's
// launcher/native/game_starter --apply-update
// (docs/WINDOWS-DEPENDENCIES.md §7.6)
#include "sha256.h"
#include <cerrno>
#include <curl/curl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <system_error>
#include <unistd.h>
#include <zlib.h>
#include "appimage.h"
#endif

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <thread>
#include <string>
#include <vector>

namespace {

using json::Value;

const char *const REPOSITORY = "UC-Reloaded/UCMR";   // the project's home (releases page)
const char *const REPOSITORIES[] = {"UC-Reloaded/UCMR", "fidalgojoao/UCMR"};   // where releases are looked for
// A release's package for this system, by file name, the preferred first: the x64 names, then the names before them,
// which every release keeps carrying too (the same file), because launchers installed before look only for those. An
// arm64 machine asks for the arm64 package (ARM64_ASSET) first, then these: a release without one still updates it.
#ifdef _WIN32
// releases before 0.10.156 only have Uncharted-windows.zip
const char *const ASSETS[] = {"UCMR_windows_x64.zip", "UCMR_windows.zip", "Uncharted-windows.zip"};
const char *const ARM64_ASSET = "UCMR_windows_arm64.zip";
// Files a downloaded package needs before it may replace this install: the launcher exe, its native DLL, the runtime
// and the game starter, which also installs the update (start_apply). None of these is Python, so packages that no
// longer ship Python qualify.
const char *const REQUIRED[] = {"UCMR_Launcher.exe", "VERSION", "launcher/native/uncharted_native.dll",
                                "launcher/native/game_starter.exe", "gow3_pc/out/gow3-probe.exe"};
#elif defined(__APPLE__)
// macOS: UCMR.app, zipped (tools/package_macos.sh); what it needs inside Contents/Resources/UCMR (the package's files)
// and its window program before it may replace the running app
const char *const ASSETS[] = {"UCMR_macos_x64.zip", "UCMR_macos.zip"};
const char *const ARM64_ASSET = "UCMR_macos_arm64.zip";
const char *const REQUIRED[] = {"VERSION", "launcher/native/libuncharted_native.dylib", "launcher/native/game_starter",
                                "gow3_pc/out/gow3-probe", "../../MacOS/UCMRLauncher"};
#else
const char *const ASSETS[] = {"UCMR_linux_x64.tar.gz", "UCMR_linux.tar.gz"};   // the Linux package (§7.7)
const char *const ARM64_ASSET = "UCMR_linux_arm64.tar.gz";
// what a Linux package needs before it may replace this install (the Windows list's counterparts)
const char *const REQUIRED[] = {"UCMR_Launcher", "VERSION", "launcher/native/libuncharted_native.so", "launcher/native/game_starter",
                                "gow3_pc/out/gow3-probe"};
// The AppImage package (tools/package_appimage.sh): one file, updated by putting the new file in its place
const char *const APPIMAGE_ASSETS[] = {"UCMR_linux_x64.AppImage", "UCMR_linux.AppImage"};
const char *const ARM64_APPIMAGE_ASSET = "UCMR_linux_arm64.AppImage";
#endif

// the names to look for, the preferred first: this machine's processor's package, then the x64 names
template <size_t N> std::vector<std::string> names_for_machine(const char *const (&x64)[N], const char *arm64) {
    std::vector<std::string> names;
    if (port::machine_arm64()) names.push_back(arm64);
    names.insert(names.end(), std::begin(x64), std::end(x64));
    return names;
}

#ifdef _WIN32
std::vector<std::string> asset_names() { return names_for_machine(ASSETS, ARM64_ASSET); }
#else
std::string running_appimage() { return appimage::running(); }   // appimage.h

// where the new AppImage waits beside the running one until it replaces it (stage_appimage, install_appimage)
std::filesystem::path appimage_part(const std::string &image) {
    const std::filesystem::path target = port::path_utf8(image);
    return target.parent_path() / ("." + target.filename().string() + ".part");
}
#ifdef __APPLE__
std::vector<std::string> asset_names() { return names_for_machine(ASSETS, ARM64_ASSET); }
#else
std::vector<std::string> asset_names() {   // an AppImage takes only an AppImage, never the tarball
    if (running_appimage().empty()) return names_for_machine(ASSETS, ARM64_ASSET);
    return names_for_machine(APPIMAGE_ASSETS, ARM64_APPIMAGE_ASSET);
}
#endif
#endif
// the preferred name: what this system's downloads are named, and what messages tell the player to get
std::string asset_name() { return asset_names().front(); }
#ifdef __APPLE__
// The running app (UCMR.app: its window program is Contents/MacOS/UCMRLauncher), or "" outside an app
std::filesystem::path running_app() {
    const std::filesystem::path app = port::executable_path().parent_path().parent_path().parent_path();
    return app.extension() == ".app" ? app : std::filesystem::path();
}
// where the new app waits beside the running one, and where the old one goes for the moment of the swap
std::filesystem::path app_beside(const std::filesystem::path &app, const char *what) {
    return app.parent_path() / ("." + app.filename().string() + "." + what);
}
#endif

struct UpdateError { std::string message; };

int give(const std::string &s, char *out, int cap) {
    if ((int)s.size() + 1 > cap) return -(int)(s.size() + 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
    return 0;
}
#ifdef _WIN32
std::string utf8(const std::wstring &w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
std::wstring widen(const std::string &s, UINT page = CP_UTF8) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(page, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(page, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
std::wstring env(const wchar_t *name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (!n) return L"";
    std::wstring v(n, L'\0');
    n = GetEnvironmentVariableW(name, &v[0], n);
    v.resize(n);
    return v;
}
std::wstring join(const std::wstring &a, const std::wstring &b) {
    if (a.empty()) return b;
    return (a.back() == L'\\' || a.back() == L'/') ? a + b : a + L"\\" + b;
}
std::string win_error(DWORD code) {
    wchar_t *text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code,
                   0, (LPWSTR)&text, 0, nullptr);
    std::wstring t = text ? text : L"error";
    if (text) LocalFree(text);
    while (!t.empty() && (t.back() == L'\n' || t.back() == L'\r' || t.back() == L' ' || t.back() == L'.')) t.pop_back();
    return "[WinError " + std::to_string(code) + "] " + utf8(t);
}
#else
using DWORD = unsigned long;   // the byte count type of the HTTP reads, which the shared code below names

std::string utf8(const std::wstring &w) { return port::utf8(w); }
std::wstring widen(const std::string &s) { return port::wide(s); }
std::wstring env(const wchar_t *name) {
    std::string v;
    return port::env(port::utf8(std::wstring(name)).c_str(), v) ? port::wide(v) : std::wstring();
}
std::wstring join(const std::wstring &a, const std::wstring &b) {
    if (a.empty()) return b;
    return (a.back() == L'\\' || a.back() == L'/') ? a + b : a + L"/" + b;
}
std::string os_error(int code) { return "[Errno " + std::to_string(code) + "] " + std::strerror(code); }
#endif

// ------------------------------------------------------------------------------------------------ version numbers

// Parses a version, "v" optional: "0.453" (X.XXX, the format since 0.453) into {0, 453}, and the older three-number
// "0.10.155" into {0, 10, 155}. Compared part by part, 0.453 is above every 0.10.x. Anything else gives an empty vector.
std::vector<long long> parse_version(const std::string &text) {
    std::string t = text;
    while (!t.empty() && isspace((unsigned char)t.front())) t.erase(t.begin());
    while (!t.empty() && isspace((unsigned char)t.back())) t.pop_back();
    if (!t.empty() && t[0] == 'v') t.erase(t.begin());
    std::vector<long long> parts;
    size_t at = 0;
    for (;;) {
        size_t end = at;
        while (end < t.size() && isdigit((unsigned char)t[end])) ++end;
        if (end == at || end - at > 18) return {};
        parts.push_back(std::stoll(t.substr(at, end - at)));
        if (end == t.size()) break;
        if (t[end] != '.' || parts.size() == 3) return {};
        at = end + 1;
    }
    return parts.size() >= 2 ? parts : std::vector<long long>{};
}
std::string version_text(const std::vector<long long> &v) {
    std::string s;
    for (size_t k = 0; k < v.size(); ++k) s += (k ? "." : "") + std::to_string(v[k]);
    return s;
}

// Version from the root's VERSION file; empty when the file is absent (a source checkout).
#ifdef _WIN32
std::vector<long long> installed_version(const std::wstring &root) {
    HANDLE h = CreateFileW(join(root, L"VERSION").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    char buf[256];
    DWORD got = 0;
    ReadFile(h, buf, sizeof buf - 1, &got, nullptr);
    CloseHandle(h);
    return parse_version(std::string(buf, got));
}
#else
std::vector<long long> installed_version(const std::wstring &root) {
    std::vector<uint8_t> head;   // the first 255 bytes, as on Windows
    if (!port::read_part(port::path(join(root, L"VERSION")), 0, 255, head)) return {};
    return parse_version(std::string(head.begin(), head.end()));
}
#endif

// ------------------------------------------------------------------------------------------------ HTTPS (WinHTTP)

#ifdef _WIN32
bool allowed_url(const std::wstring &url) {
    URL_COMPONENTS u{};
    u.dwStructSize = sizeof u;
    wchar_t host[256];
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.dwSchemeLength = (DWORD)-1;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return false;
    if (u.nScheme == INTERNET_SCHEME_HTTPS) return true;
    return u.nScheme == INTERNET_SCHEME_HTTP && std::wstring(host, u.dwHostNameLength) == L"127.0.0.1" &&
           !env(L"UNCHARTED_UPDATE_API").empty();
}

std::string http_error_text(DWORD code) {   // connection failures, mostly phrased as urllib reported them
    if (code == ERROR_WINHTTP_TIMEOUT) return "No data arrived in time (timeout)";
    if (code == ERROR_WINHTTP_NAME_NOT_RESOLVED) return "<urlopen error [Errno 11001] getaddrinfo failed>";
    if (code == ERROR_WINHTTP_CANNOT_CONNECT) return "<urlopen error [WinError 10061] No connection could be made>";
    if (code == ERROR_WINHTTP_CONNECTION_ERROR) return "[WinError 10054] An existing connection was forcibly closed by the remote host";
    return "<urlopen error " + win_error(code) + ">";
}

struct Http {
    HINTERNET session = nullptr, connect = nullptr, request = nullptr;
    DWORD status = 0;
    ~Http() {
        if (request) WinHttpCloseHandle(request);
        if (connect) WinHttpCloseHandle(connect);
        if (session) WinHttpCloseHandle(session);
    }
    // Sends a GET for `url` with the given extra headers and leaves the final HTTP status in `status`. Failures are
    // thrown as a std::string describing them.
    void open(const std::wstring &url, const std::wstring &headers, int timeout_s) {
        URL_COMPONENTS u{};
        u.dwStructSize = sizeof u;
        u.dwHostNameLength = u.dwUrlPathLength = u.dwExtraInfoLength = (DWORD)-1;
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) throw std::string("unknown url type: '" + utf8(url) + "'");
        const std::wstring host(u.lpszHostName, u.dwHostNameLength);
        const std::wstring path = std::wstring(u.lpszUrlPath, u.dwUrlPathLength) + std::wstring(u.lpszExtraInfo, u.dwExtraInfoLength);
        session = WinHttpOpen(L"Uncharted-Launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session)
            session = WinHttpOpen(L"Uncharted-Launcher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) throw http_error_text(GetLastError());
        const int ms = timeout_s * 1000;
        WinHttpSetTimeouts(session, ms, ms, ms, ms);
        connect = WinHttpConnect(session, host.c_str(), u.nPort, 0);
        if (!connect) throw http_error_text(GetLastError());
        request = WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (!request) throw http_error_text(GetLastError());
        if (!WinHttpSendRequest(request, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                headers.empty() ? 0 : (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request, nullptr))
            throw http_error_text(GetLastError());
        DWORD size = sizeof status;
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &size, WINHTTP_NO_HEADER_INDEX);
        if (status >= 400) {
            wchar_t reason[256] = L"";
            DWORD rsize = sizeof reason;
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_TEXT, WINHTTP_HEADER_NAME_BY_INDEX, reason, &rsize,
                                WINHTTP_NO_HEADER_INDEX);
            throw "HTTP Error " + std::to_string(status) + ": " + utf8(reason);
        }
    }
    // Reads the next chunk of the response body, returning 0 once it is exhausted; failures are thrown as text
    DWORD read(char *buf, DWORD cap) {
        DWORD got = 0;
        if (!WinHttpReadData(request, buf, cap, &got)) throw http_error_text(GetLastError());
        return got;
    }
};
#else
// Linux: the same rules through libcurl. https always; plain http only for 127.0.0.1 while UNCHARTED_UPDATE_API is set.
bool allowed_url(const std::wstring &url) {
    const std::string u = utf8(url);
    const size_t colon = u.find("://");
    if (colon == std::string::npos) return false;
    std::string scheme = u.substr(0, colon);
    for (char &c : scheme) c = (char)tolower((unsigned char)c);
    std::string host = u.substr(colon + 3);
    host = host.substr(0, host.find_first_of("/?#"));
    if (host.rfind('@') != std::string::npos) host = host.substr(host.rfind('@') + 1);
    host = host.substr(0, host.find(':'));
    if (host.empty()) return false;
    if (scheme == "https") return true;
    return scheme == "http" && host == "127.0.0.1" && !env(L"UNCHARTED_UPDATE_API").empty();
}

std::string http_error_text(CURLcode code, const char *detail) {   // the Windows body's texts, Linux's errno wording
    if (code == CURLE_OPERATION_TIMEDOUT) return "No data arrived in time (timeout)";
    if (code == CURLE_COULDNT_RESOLVE_HOST) return "<urlopen error [Errno -2] Name or service not known>";
    if (code == CURLE_COULDNT_CONNECT) return "<urlopen error [Errno 111] Connection refused>";
    return std::string("<urlopen error ") + (detail && *detail ? detail : curl_easy_strerror(code)) + ">";
}

// The Windows body's interface: open() sends the GET and leaves the final status in `status`, read() hands out the
// body chunk by chunk (0 at its end); failures are thrown as text. libcurl's multi interface runs the transfer only
// while read() waits for bytes, so a download never buffers more than one network chunk.
struct Http {
    CURL *easy = nullptr;
    CURLM *multi = nullptr;
    curl_slist *headers = nullptr;
    DWORD status = 0;
    std::string body, reason;   // received and not yet read; the last status line's reason phrase
    size_t body_at = 0;
    bool done = false;
    CURLcode result = CURLE_OK;
    char error[CURL_ERROR_SIZE] = "";
    ~Http() {
        if (multi && easy) curl_multi_remove_handle(multi, easy);
        if (easy) curl_easy_cleanup(easy);
        if (multi) curl_multi_cleanup(multi);
        if (headers) curl_slist_free_all(headers);
    }
    static size_t on_body(char *p, size_t size, size_t n, void *self) {
        ((Http *)self)->body.append(p, size * n);
        return size * n;
    }
    static size_t on_header(char *p, size_t size, size_t n, void *self) {   // "HTTP/1.1 404 Not Found"
        const std::string line(p, size * n);
        if (line.compare(0, 5, "HTTP/") == 0) {
            const size_t a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
            std::string r = b == std::string::npos ? "" : line.substr(b + 1);
            while (!r.empty() && (r.back() == '\r' || r.back() == '\n' || r.back() == ' ')) r.pop_back();
            ((Http *)self)->reason = r;
        }
        return size * n;
    }
    // runs the transfer until unread body bytes are there or it has ended
    void pump() {
        while (!done && body_at >= body.size()) {
            int running = 0;
            if (curl_multi_perform(multi, &running) != CURLM_OK) {
                result = CURLE_RECV_ERROR;
                done = true;
                break;
            }
            if (!running) {
                int left = 0;
                while (CURLMsg *m = curl_multi_info_read(multi, &left))
                    if (m->msg == CURLMSG_DONE) result = m->data.result;
                done = true;
                break;
            }
            if (body_at < body.size()) break;
            curl_multi_poll(multi, nullptr, 0, 1000, nullptr);
        }
    }
    void open(const std::wstring &url, const std::wstring &extra, int timeout_s) {
        static std::once_flag once;
        std::call_once(once, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
        easy = curl_easy_init();
        multi = curl_multi_init();
        if (!easy || !multi) throw std::string("<urlopen error no HTTP connection could be set up>");
        const std::string u = utf8(url);
        curl_easy_setopt(easy, CURLOPT_URL, u.c_str());   // libcurl keeps its own copy of every string
        curl_easy_setopt(easy, CURLOPT_USERAGENT, "Uncharted-Launcher");
        curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, error);
        // redirects are followed like WinHTTP does: up to 10, and never from https down to plain http
        curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(easy, CURLOPT_MAXREDIRS, 10L);
        if (u.compare(0, 8, "https://") == 0 || u.compare(0, 8, "HTTPS://") == 0) {
#if LIBCURL_VERSION_NUM >= 0x075500
            curl_easy_setopt(easy, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
            curl_easy_setopt(easy, CURLOPT_REDIR_PROTOCOLS, (long)CURLPROTO_HTTPS);
#endif
        }
        // WinHttpSetTimeouts(ms, ms, ms, ms): name lookup and connection within the time, then no gap without data
        // longer than it
        curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, (long)timeout_s * 1000);
        curl_easy_setopt(easy, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(easy, CURLOPT_LOW_SPEED_TIME, (long)timeout_s);
        const std::string lines = utf8(extra);
        for (size_t at = 0; at < lines.size();) {
            size_t end = lines.find("\r\n", at);
            if (end == std::string::npos) end = lines.size();
            if (end > at) headers = curl_slist_append(headers, lines.substr(at, end - at).c_str());
            at = end + 2;
        }
        if (headers) curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, &Http::on_body);
        curl_easy_setopt(easy, CURLOPT_WRITEDATA, this);
        curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, &Http::on_header);
        curl_easy_setopt(easy, CURLOPT_HEADERDATA, this);
        curl_multi_add_handle(multi, easy);
        pump();   // up to the first body bytes (or the end): the final status is known then
        long code = 0;
        curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
        status = (DWORD)code;
        if (!code && result != CURLE_OK) throw http_error_text(result, error);
        if (status >= 400) throw "HTTP Error " + std::to_string(status) + ": " + reason;
    }
    DWORD read(char *buf, DWORD cap) {
        pump();
        if (body_at < body.size()) {
            const size_t n = std::min<size_t>(cap, body.size() - body_at);
            std::memcpy(buf, body.data() + body_at, n);
            body_at += n;
            if (body_at == body.size()) {
                body.clear();
                body_at = 0;
            }
            return (DWORD)n;
        }
        if (result != CURLE_OK) throw http_error_text(result, error);
        return 0;
    }
};
#endif

// Where releases are looked for: the project first, then the old personal repository. Microsoft Defender took
// other forms of this list for a trojan, a false alarm (0.86.112), and accepted this one (tools/clean_core.sh).
std::vector<std::wstring> api_urls() {
    const std::wstring custom = env(L"UNCHARTED_UPDATE_API");
    if (!custom.empty()) return {custom};
    std::vector<std::wstring> urls;
    for (const char *repository : REPOSITORIES)
        urls.push_back(widen(std::string("https://api.github.com/repos/") + repository + "/releases?per_page=100"));
    return urls;
}

Value fetch_json(const std::wstring &url, int timeout) {
    if (!allowed_url(url)) throw UpdateError{"Not an HTTPS address, so it was refused: " + utf8(url)};
    Http http;
    std::string body;
    try {
        http.open(url, L"Accept: application/vnd.github+json\r\n", timeout);
        char buf[1 << 16];
        while (DWORD got = http.read(buf, sizeof buf)) body.append(buf, got);
    } catch (const std::string &error) {
        throw UpdateError{error};
    }
    Value v;
    if (!json::parse(body, v)) throw UpdateError{"Expecting value: line 1 column 1 (char 0)"};
    return v;
}

// A release's signatures stand in its description, in a comment that GitHub does not show (tools/ci_release_files.sh):
//   <!-- [](ucmr-signatures <file>=<Base64> <file>=<Base64> ...) -->
// Returns the Base64 text of `file`'s signature, "" when the description has none.
std::string hidden_signature(const std::string &body, const std::string &file) {
    size_t at = body.find("(ucmr-signatures ");
    if (at == std::string::npos) return "";
    const std::string list = body.substr(at, body.find(')', at) - at);
    at = list.find(" " + file + "=");
    if (at == std::string::npos) return "";
    at += file.size() + 2;
    return list.substr(at, list.find(' ', at) - at);
}

// The description without its comments, as GitHub shows it.
std::string without_comments(std::string body) {
    for (size_t at; (at = body.find("<!--")) != std::string::npos;) {
        const size_t end = body.find("-->", at);
        body.erase(at, end == std::string::npos ? end : end + 3 - at);
    }
    return body;
}

// Returns the highest release above `current` that has a usable package, as an object with version, tag, page, notes,
// url, size, sha256 and its signature (signature_text: Base64, or signature: the address of its .sig file); null if there is none. Pre-releases are included, since all releases to date are betas.
Value latest_release(const std::vector<long long> &current, int timeout) {
    Value best;
    std::vector<long long> best_version;
    // every source is asked; one that fails (not there yet, or unreachable) only matters when all of them fail
    std::vector<Value> lists;
    UpdateError last{"no release source"};
    for (const std::wstring &url : api_urls()) {
        try {
            lists.push_back(fetch_json(url, timeout));
        } catch (const UpdateError &e) {
            last = e;
        }
    }
    if (lists.empty()) throw last;
    for (const Value &list : lists)
    for (const Value &release : list.items) {
        const Value *tag = release.get("tag_name");
        const std::vector<long long> version = parse_version(tag && tag->kind == Value::String ? tag->s : "");
        const Value *draft = release.get("draft");
        if ((draft && draft->truthy()) || version.empty() || version <= current) continue;
        if (!best_version.empty() && version <= best_version) continue;
        const Value *asset = nullptr;
        const std::vector<std::string> names = asset_names();
        size_t rank = names.size();   // the found asset's place in names (the lower, the better)
        if (const Value *assets = release.get("assets"))
            for (const Value &a : assets->items) {
                const Value *name = a.get("name");
                if (!name || name->kind != Value::String) continue;
                const size_t r = size_t(std::find(names.begin(), names.end(), name->s) - names.begin());
                if (r < rank) {
                    asset = &a;
                    rank = r;
                }
            }
        const Value *digest = asset ? asset->get("digest") : nullptr;
        const std::string digest_text = digest && digest->kind == Value::String ? digest->s : "";
        if (!asset || digest_text.compare(0, 7, "sha256:") != 0) continue;
        // its signature (update_keys.h), in the description or else as a file: a release without one is never offered
        const Value *notes = release.get("body");
        const std::string body = notes && notes->kind == Value::String ? notes->s : "";
        const std::string text = hidden_signature(body, asset->get("name")->s);
        const Value *signature = nullptr;
        const std::string sig_name = asset->get("name")->s + ".sig";
        for (const Value &a : release.get("assets")->items) {
            const Value *name = a.get("name");
            if (name && name->kind == Value::String && name->s == sig_name) signature = a.get("browser_download_url");
        }
        if (text.empty() && (!signature || signature->kind != Value::String)) continue;
        best = Value::object();
        Value v;
        v.kind = Value::Array;
        for (long long p : version) v.items.push_back(Value::integer(p));
        best.set("version", v);
        best.set("tag", *tag);
        const Value *page = release.get("html_url");
        best.set("page", page ? *page : Value::text(std::string("https://github.com/") + REPOSITORY + "/releases"));
        best.set("notes", Value::text(without_comments(body)));
        const Value *url = asset->get("browser_download_url");
        best.set("url", url ? *url : Value::null());
        const Value *size = asset->get("size");
        best.set("size", Value::integer(size && size->kind == Value::Int ? size->i : 0));
        std::string sha = digest_text.substr(7);
        std::transform(sha.begin(), sha.end(), sha.begin(), [](unsigned char c) { return (char)tolower(c); });
        best.set("sha256", Value::text(sha));
        if (!text.empty()) best.set("signature_text", Value::text(text));
        else best.set("signature", *signature);
        best_version = version;
    }
    return best;
}

// The newest `count` published releases, newest first, as an array of {tag, date, notes} (date: YYYY-MM-DD), for the
// RELEASE NOTES tab. Drafts and tags that are no version are left out; a release in both repositories counts once.
Value release_notes(size_t count, int timeout) {
    std::vector<Value> lists;
    UpdateError last{"no release source"};
    for (const std::wstring &url : api_urls()) {
        try {
            lists.push_back(fetch_json(url, timeout));
        } catch (const UpdateError &e) {
            last = e;
        }
    }
    if (lists.empty()) throw last;
    std::vector<std::pair<std::vector<long long>, const Value *>> found;
    for (const Value &list : lists)
        for (const Value &release : list.items) {
            const Value *tag = release.get("tag_name");
            const Value *draft = release.get("draft");
            const std::vector<long long> version = parse_version(tag && tag->kind == Value::String ? tag->s : "");
            if ((draft && draft->truthy()) || version.empty()) continue;
            if (std::none_of(found.begin(), found.end(), [&](const auto &f) { return f.first == version; }))
                found.push_back({version, &release});
        }
    std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    Value out;
    out.kind = Value::Array;
    for (size_t i = 0; i < found.size() && i < count; ++i) {
        const Value &release = *found[i].second;
        auto string = [&](const char *key) {
            const Value *v = release.get(key);
            return v && v->kind == Value::String ? v->s : std::string();
        };
        Value r = Value::object();
        r.set("tag", Value::text(string("tag_name")));
        r.set("date", Value::text(string("published_at").substr(0, 10)));
        r.set("notes", Value::text(without_comments(string("body"))));
        out.items.push_back(std::move(r));
    }
    return out;
}

// ------------------------------------------------------------------------------------------------ downloading

std::atomic<long long> g_done{0}, g_total{0};

#ifdef _WIN32
struct Sha256 {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    Sha256() { reset(); }
    ~Sha256() { close(); }
    void close() {
        if (hash) BCryptDestroyHash(hash);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        hash = nullptr;
        alg = nullptr;
    }
    void reset() {
        close();
        BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0);
    }
    void update(const char *data, size_t size) { BCryptHashData(hash, (PUCHAR)data, (ULONG)size, 0); }
    std::string hex() {
        unsigned char d[32];
        BCryptFinishHash(hash, d, 32, 0);
        static const char *x = "0123456789abcdef";
        std::string o;
        for (unsigned char c : d) { o += x[c >> 4]; o += x[c & 15]; }
        return o;
    }
};
#else
struct Sha256 {   // the shared implementation (sha256.h)
    sha256::Hash hash;
    void reset() { hash.reset(); }
    void update(const char *data, size_t size) { hash.update(data, size); }
    std::string hex() { return hash.hex(); }
};
#endif

// ------------------------------------------------------------------------------------------------ signature

// True when sig (DER, update_keys.h) signs the SHA-256 `hash` (32 bytes) with an official key, or with the test key
// while UNCHARTED_UPDATE_API is set.
bool signature_ok(const unsigned char *hash, const std::string &sig) {
    const auto by = [&](const unsigned char *point) {
        br_ec_public_key key{BR_EC_secp256r1, const_cast<unsigned char *>(point), 65};
        return br_ecdsa_i31_vrfy_asn1(&br_ec_p256_m31, hash, 32, &key, sig.data(), sig.size()) == 1;
    };
    for (const auto &point : update_keys::OFFICIAL)
        if (by(point)) return true;
    return !env(L"UNCHARTED_UPDATE_API").empty() && by(update_keys::TEST);
}

// 64 hex digits -> 32 bytes; false for anything else
bool hash_bytes(const std::string &hex, unsigned char (&out)[32]) {
    if (hex.size() != 64) return false;
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    for (size_t i = 0; i < 32; ++i) {
        const int hi = digit(hex[2 * i]), lo = digit(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (unsigned char)(hi << 4 | lo);
    }
    return true;
}

// Base64 text -> bytes, up to the first character that is no Base64 digit (the padding)
std::string from_base64(const std::string &text) {
    static const std::string digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    unsigned bits = 0;
    int have = 0;
    for (const char c : text) {
        const size_t d = digits.find(c);
        if (d == std::string::npos) break;
        bits = (bits << 6 | unsigned(d)) & 0xffff;
        have += 6;
        if (have >= 8) out += char(bits >> (have -= 8) & 0xff);
    }
    return out;
}

// Takes the release's signature (from its description, or downloads its .sig file) and checks it against the
// downloaded file's SHA-256 (hex); throws when there is none or it does not check out.
void check_signature(const Value &release, const std::string &sha_hex) {
    auto string = [&](const char *key) {
        const Value *v = release.get(key);
        return v && v->kind == Value::String ? v->s : std::string();
    };
    const std::string url = string("signature");
    std::string sig = from_base64(string("signature_text")), error;
    if (sig.empty()) {
        if (url.empty()) throw UpdateError{"The update has no signature, so it was not installed."};
        if (!allowed_url(widen(url))) throw UpdateError{"Not an HTTPS download, so it was refused: " + url};
        if (!web::get(url, sig, error, 4096)) throw UpdateError{"The update's signature could not be downloaded: " + error};
    }
    unsigned char hash[32];
    if (!hash_bytes(sha_hex, hash) || !signature_ok(hash, sig))
        throw UpdateError{"The update's signature does not check out (it is no UCMR release), so it was not installed."};
}

// Saves the release's zip in update\ and verifies its size, SHA-256 and signature. If the connection hangs or drops, a new one is
// made and the transfer resumes at the byte where it stopped (HTTP Range). It gives up after `attempts` consecutive
// tries that each moved less than 1 MiB.
std::wstring download(const Value &release, const std::wstring &root, int attempts = 8, int timeout = 60, double pause = 2.0) {
    const Value *url_v = release.get("url");
    const std::wstring url = widen(url_v && url_v->kind == Value::String ? url_v->s : "");
    if (!allowed_url(url)) throw UpdateError{"Not an HTTPS download, so it was refused: " + utf8(url)};
    const std::wstring folder = join(root, L"update");
#ifdef _WIN32
    if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        throw UpdateError{win_error(GetLastError()) + ": '" + utf8(folder) + "'"};
#else
    std::error_code made;
    std::filesystem::create_directory(port::path(folder), made);
    if (made) throw UpdateError{os_error(made.value()) + ": '" + utf8(folder) + "'"};
#endif
    const std::wstring target = join(folder, widen(asset_name())), partial = target + L".part";
    const Value *size_v = release.get("size");
    const long long size = size_v && size_v->kind == Value::Int ? size_v->i : 0;
    const Value *sha_v = release.get("sha256");
    const std::string want = sha_v && sha_v->kind == Value::String ? sha_v->s : "";
#ifdef _WIN32
    HANDLE out = CreateFileW(partial.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) throw UpdateError{win_error(GetLastError()) + ": '" + utf8(partial) + "'"};
#else
    std::FILE *out = std::fopen(port::path(partial).c_str(), "wb");
    if (!out) throw UpdateError{os_error(errno) + ": '" + utf8(partial) + "'"};
#endif
    Sha256 digest;
    long long done = 0;
    int failures = 0;
    g_done = 0;
    g_total = size;
    std::vector<char> buf(1 << 16);
    try {
        while (!size || done < size) {
            std::wstring headers;
            if (done) headers = L"Range: bytes=" + std::to_wstring(done) + L"-\r\n";
            const long long start = done;
            try {
                // Start every try at github.com again, because the signed redirect it hands out to the file host only
                // stays valid for a limited time.
                Http http;
                http.open(url, headers, timeout);
                if (done && http.status != 206) {   // server sent the whole file instead of the range: start over
#ifdef _WIN32
                    SetFilePointer(out, 0, nullptr, FILE_BEGIN);
                    SetEndOfFile(out);
#else
                    if (std::fflush(out) != 0 || ::ftruncate(fileno(out), 0) != 0 || std::fseek(out, 0, SEEK_SET) != 0)
                        throw UpdateError{os_error(errno) + ": '" + utf8(partial) + "'"};
#endif
                    digest.reset();
                    done = 0;
                }
                while (DWORD got = http.read(buf.data(), (DWORD)buf.size())) {
#ifdef _WIN32
                    DWORD put = 0;
                    if (!WriteFile(out, buf.data(), got, &put, nullptr) || put != got)
                        throw UpdateError{win_error(GetLastError()) + ": '" + utf8(partial) + "'"};
#else
                    if (std::fwrite(buf.data(), 1, got, out) != got)
                        throw UpdateError{os_error(errno) + ": '" + utf8(partial) + "'"};
#endif
                    digest.update(buf.data(), got);
                    done += got;
                    g_done = done;
                }
                if (!size) break;
                if (done < size)
                    throw std::string("the connection ended after " + std::to_string(done) + " of " + std::to_string(size) +
                                      " bytes");
            } catch (const std::string &error) {   // time-outs, dropped connections and HTTP error statuses land here
                failures = done - start >= (1 << 20) ? 0 : failures + 1;
                if (failures >= attempts)
#ifdef _WIN32
                    throw UpdateError{"The download from GitHub keeps breaking off (" + error + ").\n\nPress UPDATE again "
                                      "later, or get " + asset_name() + " from the releases page yourself and unpack it "
                                      "over this folder (the saves and settings in analysis\\ stay)."};
                Sleep((DWORD)(std::min(pause * std::max(failures, 1), 15.0) * 1000));
#else
                    throw UpdateError{"The download from GitHub keeps breaking off (" + error + ").\n\nPress UPDATE again "
                                      "later, or get " + std::string(asset_name()) + " from the releases page yourself" +
                                      (running_appimage().empty()
                                           ? " and unpack it over this folder (the saves and settings in analysis/ stay)."
                                           : " and put it in place of this AppImage (the saves and settings stay).")};
                std::this_thread::sleep_for(
                    std::chrono::milliseconds((long long)(std::min(pause * std::max(failures, 1), 15.0) * 1000)));
#endif
            }
        }
    } catch (...) {
#ifdef _WIN32
        CloseHandle(out);
#else
        std::fclose(out);
#endif
        throw;
    }
#ifdef _WIN32
    CloseHandle(out);
    if (size && done != size) {
        DeleteFileW(partial.c_str());
        throw UpdateError{"Only part of the download arrived (" + std::to_string(done) + " of " + std::to_string(size) + " bytes)."};
    }
    const std::string got = digest.hex();
    if (got != want) {
        DeleteFileW(partial.c_str());
        throw UpdateError{"The downloaded file's SHA-256 differs from the release's, so it was not installed."};
    }
    try {
        check_signature(release, got);
    } catch (...) {
        DeleteFileW(partial.c_str());
        throw;
    }
    if (!MoveFileExW(partial.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
        throw UpdateError{win_error(GetLastError()) + ": '" + utf8(partial) + "' -> '" + utf8(target) + "'"};
#else
    std::error_code gone;
    if (std::fclose(out) != 0) {   // a write error may show only now
        const int why = errno;
        std::filesystem::remove(port::path(partial), gone);
        throw UpdateError{os_error(why) + ": '" + utf8(partial) + "'"};
    }
    if (size && done != size) {
        std::filesystem::remove(port::path(partial), gone);
        throw UpdateError{"Only part of the download arrived (" + std::to_string(done) + " of " + std::to_string(size) + " bytes)."};
    }
    const std::string got = digest.hex();
    if (got != want) {
        std::filesystem::remove(port::path(partial), gone);
        throw UpdateError{"The downloaded file's SHA-256 differs from the release's, so it was not installed."};
    }
    try {
        check_signature(release, got);
    } catch (...) {
        std::filesystem::remove(port::path(partial), gone);
        throw;
    }
    if (!port::replace(port::path(partial), port::path(target)))
        throw UpdateError{os_error(errno) + ": '" + utf8(partial) + "' -> '" + utf8(target) + "'"};
#endif
    return target;
}

// ------------------------------------------------------------------------------------------------ zip reading (inflate)

#ifdef _WIN32   // staging and applying a package: Linux in phase 7 (the tarball), see un_update_stage below

using inflate::crc32;
using inflate::Inflater;

struct Entry {
    std::string name;   // decoded name, '/' between folders (what Python's zipfile reports)
    std::string raw;    // undecoded name bytes as stored in the central directory
    uint16_t flags = 0, method = 0;
    uint32_t crc = 0;
    uint64_t csize = 0, usize = 0, offset = 0;
};

uint64_t le(const std::string &d, size_t at, int n) {
    if (at + n > d.size()) throw UpdateError{"File is not a zip file"};
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) v |= (uint64_t)(uint8_t)d[at + i] << (8 * i);
    return v;
}

std::vector<Entry> central_directory(const std::string &zip) {
    // search backwards for the end-of-directory record; a trailing comment can be up to 64 KiB long
    size_t end = std::string::npos;
    for (size_t k = zip.size() >= 22 ? zip.size() - 22 : 0; zip.size() >= 22; --k) {
        if (le(zip, k, 4) == 0x06054b50) { end = k; break; }
        if (k == 0 || zip.size() - k > 22 + 65535) break;
    }
    if (end == std::string::npos) throw UpdateError{"File is not a zip file"};
    uint64_t count = le(zip, end + 10, 2), dir_size = le(zip, end + 12, 4), dir_at = le(zip, end + 16, 4);
    if ((count == 0xffff || dir_at == 0xffffffff || dir_size == 0xffffffff) && end >= 20 && le(zip, end - 20, 4) == 0x07064b50) {
        const uint64_t at64 = le(zip, end - 20 + 8, 8);
        if (le(zip, (size_t)at64, 4) != 0x06064b50) throw UpdateError{"File is not a zip file"};
        count = le(zip, (size_t)at64 + 32, 8);
        dir_size = le(zip, (size_t)at64 + 40, 8);
        dir_at = le(zip, (size_t)at64 + 48, 8);
    }
    std::vector<Entry> entries;
    size_t at = (size_t)dir_at;
    for (uint64_t n = 0; n < count; ++n) {
        if (le(zip, at, 4) != 0x02014b50) throw UpdateError{"Bad magic number for central directory"};
        Entry e;
        e.flags = (uint16_t)le(zip, at + 8, 2);
        e.method = (uint16_t)le(zip, at + 10, 2);
        e.crc = (uint32_t)le(zip, at + 16, 4);
        e.csize = le(zip, at + 20, 4);
        e.usize = le(zip, at + 24, 4);
        const size_t nlen = (size_t)le(zip, at + 28, 2), xlen = (size_t)le(zip, at + 30, 2), clen = (size_t)le(zip, at + 32, 2);
        e.offset = le(zip, at + 42, 4);
        if (at + 46 + nlen > zip.size()) throw UpdateError{"File is not a zip file"};
        std::string raw = zip.substr(at + 46, nlen);
        e.raw = raw;
        // decode like zipfile: UTF-8 if bit 11 is set, code page 437 otherwise; cut at a NUL; backslashes become '/'
        std::wstring name = (e.flags & 0x800) ? widen(raw) : widen(raw, 437);
        const size_t nul = name.find(L'\0');
        if (nul != std::wstring::npos) name.resize(nul);
        std::replace(name.begin(), name.end(), L'\\', L'/');
        e.name = utf8(name);
        // a ZIP64 extra field (id 1) supplies the sizes and offset that did not fit in 32 bits
        for (size_t x = at + 46 + nlen; x + 4 <= at + 46 + nlen + xlen;) {
            const uint64_t id = le(zip, x, 2), len = le(zip, x + 2, 2);
            if (id == 1) {
                size_t p = x + 4;
                if (e.usize == 0xffffffff) { e.usize = le(zip, p, 8); p += 8; }
                if (e.csize == 0xffffffff) { e.csize = le(zip, p, 8); p += 8; }
                if (e.offset == 0xffffffff) { e.offset = le(zip, p, 8); }
            }
            x += 4 + (size_t)len;
        }
        entries.push_back(e);
        at += 46 + nlen + xlen + clen;
    }
    return entries;
}

std::string member(const std::string &zip, const Entry &e) {
    if (e.flags & 1) throw UpdateError{"File '" + e.name + "' is encrypted, password required for extraction"};
    if (le(zip, (size_t)e.offset, 4) != 0x04034b50) throw UpdateError{"Bad magic number for file header"};
    const size_t local_name = (size_t)le(zip, (size_t)e.offset + 26, 2);
    const size_t start = (size_t)e.offset + 30 + local_name + (size_t)le(zip, (size_t)e.offset + 28, 2);
    if ((size_t)e.offset + 30 + local_name > zip.size()) throw UpdateError{"File is not a zip file"};
    // the local header's name must equal the central directory's, a check zipfile makes as well
    const std::string header_name = zip.substr((size_t)e.offset + 30, local_name);
    if (header_name != e.raw)
        throw UpdateError{"File name in directory '" + e.name + "' and header b'" + header_name + "' differ."};
    if (start + e.csize > zip.size()) throw UpdateError{"File is not a zip file"};
    std::string data;
    if (e.method == 0) {
        data = zip.substr(start, (size_t)e.csize);
    } else if (e.method == 8) {
        data.reserve((size_t)e.usize);
        try {
            Inflater(reinterpret_cast<const unsigned char *>(zip.data()) + start, (size_t)e.csize, data).run();
        } catch (const inflate::InflateError &error) {
            throw UpdateError{error.message};
        }
    } else {
        throw UpdateError{"That compression method is not supported"};
    }
    if (data.size() != e.usize || crc32(0, reinterpret_cast<const unsigned char *>(data.data()), data.size()) != e.crc)
        throw UpdateError{"Bad CRC-32 for file '" + e.name + "'"};
    return data;
}

bool read_all(const std::wstring &path, std::string &data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    data.assign((size_t)size.QuadPart, '\0');
    size_t done = 0;
    bool ok = true;
    while (ok && done < data.size()) {
        DWORD got = 0;
        ok = ReadFile(h, &data[done], (DWORD)std::min<size_t>(data.size() - done, 1 << 30), &got, nullptr) && got;
        done += got;
    }
    CloseHandle(h);
    return ok;
}

void make_dirs(const std::wstring &p) {
    if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    const size_t cut = p.find_last_of(L"\\/");
    if (cut != std::wstring::npos && cut > 2) make_dirs(p.substr(0, cut));
    CreateDirectoryW(p.c_str(), nullptr);
}

std::wstring full_path(const std::wstring &p) {
    std::vector<wchar_t> buf(32768);
    DWORD n = GetFullPathNameW(p.c_str(), 32768, buf.data(), nullptr);
    std::wstring f = n && n < 32768 ? std::wstring(buf.data(), n) : p;
    while (f.size() > 3 && (f.back() == L'\\' || f.back() == L'/')) f.pop_back();
    return f;
}

// Deletes a tree, ignoring failures (as shutil.rmtree(ignore_errors=True)); links go, their targets are not entered
void remove_tree(const std::wstring &path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return;
    if ((a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT)) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(join(path, L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring n = fd.cFileName;
                if (n != L"." && n != L"..") remove_tree(join(path, n));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    if (a & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(path.c_str());
    else DeleteFileW(path.c_str());
}

// Extracts the downloaded package into update\staged, verifies the result and returns the folder's path.
std::wstring stage(const std::wstring &archive, const std::wstring &root, const std::vector<long long> &version) {
    const std::wstring staged = join(join(root, L"update"), L"staged");
    remove_tree(staged);
    make_dirs(staged);
    std::string zip;
    if (!read_all(archive, zip)) throw UpdateError{win_error(GetLastError()) + ": '" + utf8(archive) + "'"};
    const std::vector<Entry> entries = central_directory(zip);
    // Zips made with Compress-Archive wrap all files in a single top folder (UCMR_windows/); strip it if present.
    std::vector<std::string> names;
    for (auto &e : entries) if (!e.name.empty() && e.name.back() != '/') names.push_back(e.name);
    std::vector<std::string> tops;
    bool all_nested = true;
    for (auto &n : names) {
        const std::string top = n.substr(0, n.find('/'));
        if (std::find(tops.begin(), tops.end(), top) == tops.end()) tops.push_back(top);
        all_nested = all_nested && n.find('/') != std::string::npos;
    }
    const std::string prefix = tops.size() == 1 && all_nested ? tops[0] + "/" : "";
    const std::wstring base = full_path(staged);
    for (const Entry &e : entries) {
        const std::string &name = e.name;
        if ((!name.empty() && name.back() == '/') || name.compare(0, prefix.size(), prefix) != 0) continue;
        std::wstring rel = widen(name.substr(prefix.size()));
        std::replace(rel.begin(), rel.end(), L'/', L'\\');
        std::wstring joined;
        if (rel.size() >= 2 && rel[1] == L':') joined = rel;                                  // names a drive itself
        else if (!rel.empty() && rel[0] == L'\\') joined = base.substr(0, 2) + rel;          // rooted on base's drive
        else joined = base + L"\\" + rel;
        const std::wstring target = full_path(joined);
        if (!(target.size() > base.size() + 1 && CompareStringOrdinal(target.c_str(), (int)base.size(), base.c_str(),
                                                                         (int)base.size(), TRUE) == CSTR_EQUAL &&
              target[base.size()] == L'\\'))
            throw UpdateError{"The package contains a path that leads outside its folder: " + name};
        const size_t cut = target.find_last_of(L'\\');
        make_dirs(target.substr(0, cut));
        const std::string data = member(zip, e);
        HANDLE h = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw UpdateError{win_error(GetLastError()) + ": '" + utf8(target) + "'"};
        size_t done = 0;
        bool ok = true;
        while (ok && done < data.size()) {
            DWORD put = 0;
            ok = WriteFile(h, data.data() + done, (DWORD)std::min<size_t>(data.size() - done, 1 << 30), &put, nullptr) && put;
            done += put;
        }
        CloseHandle(h);
        if (!ok) throw UpdateError{win_error(GetLastError()) + ": '" + utf8(target) + "'"};
    }
    std::string missing;
    for (const char *path : REQUIRED) {
        std::wstring p = widen(path);
        std::replace(p.begin(), p.end(), L'/', L'\\');
        const DWORD a = GetFileAttributesW(join(staged, p).c_str());
        if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) missing += (missing.empty() ? "" : ", ") + std::string(path);
    }
    if (!missing.empty()) throw UpdateError{"Files are missing from the package: " + missing};
    if (installed_version(staged) != version) throw UpdateError{"The VERSION in the package differs from the release's."};
    return staged;
}

// Joins arguments into one command line with the quoting rules of subprocess.list2cmdline
std::wstring command_line(const std::vector<std::wstring> &args) {
    std::wstring result;
    for (const std::wstring &arg : args) {
        std::wstring bs;
        if (!result.empty()) result += L' ';
        const bool quote = arg.find(L' ') != std::wstring::npos || arg.find(L'\t') != std::wstring::npos || arg.empty();
        if (quote) result += L'"';
        for (wchar_t c : arg) {
            if (c == L'\\') bs += c;
            else if (c == L'"') { result += std::wstring(bs.size() * 2, L'\\'); bs.clear(); result += L"\\\""; }
            else { result += bs; bs.clear(); result += c; }
        }
        result += bs;
        if (quote) { result += bs; result += L'"'; }
    }
    return result;
}

// Launches the installer of the staged version, which waits for this process to end: the staged launcher core
// (un_apply_update, apply.cpp) through its game starter, launcher\native\game_starter.exe --apply-update (stage checks
// that it is there: REQUIRED). The first argument after --apply-update is where the installer is taken to be,
// tools\apply_update.exe of the staged version; it only names the staged folder (two folders up), and no such file is
// in the package (the installer does not need it to exist). There is no separate
// installer program: a small program that only starts another one is what antivirus engines take for a dropper.
void start_apply(const std::wstring &root, const std::wstring &staged) {
    const std::wstring starter = join(join(join(staged, L"launcher"), L"native"), L"game_starter.exe");
    const std::wstring cmd = command_line({starter, L"--apply-update", join(join(staged, L"tools"), L"apply_update.exe"),
                                           L"--root", root, L"--wait-pid", std::to_wstring(GetCurrentProcessId())});
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr,
                        staged.c_str(), &si, &pi))
        throw UpdateError{win_error(GetLastError())};
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

// Deletes the leftovers of a finished or aborted update. Failures are ignored, since some files may still be open.
void cleanup(const std::wstring &root) {
    const std::wstring folder = join(root, L"update");
    // the whole folder (old, staged, the zip and its .part, and anything an older launcher left there)
    remove_tree(folder);
}
#else   // Linux: the package is UCMR_linux.tar.gz; its installer is tools/apply_update (apply.cpp, the same program)
namespace fs = std::filesystem;

void cleanup(const std::wstring &root) {   // links go, their targets are not entered (std::filesystem::remove_all)
    std::error_code ignored;
    fs::remove_all(port::path(join(root, L"update")), ignored);
    if (const std::string image = running_appimage(); !image.empty()) fs::remove(appimage_part(image), ignored);
#ifdef __APPLE__
    if (const fs::path app = running_app(); !app.empty()) {   // what an update left beside the app
        fs::remove_all(app_beside(app, "new"), ignored);
        fs::remove_all(app_beside(app, "old"), ignored);
    }
#endif
}

// The gzip stream of the download, read through zlib a piece at a time (the package is far too big to inflate in
// memory); a file of several gzip members reads as one, as gunzip does.
struct Gunzip {
    std::ifstream file;
    z_stream z{};
    std::vector<unsigned char> in = std::vector<unsigned char>(1 << 16);
    bool open = false, ended = false;
    explicit Gunzip(const fs::path &p) : file(p, std::ios::binary) {
        if (file && inflateInit2(&z, 16 + MAX_WBITS) == Z_OK) open = true;
    }
    ~Gunzip() {
        if (open) inflateEnd(&z);
    }
    // n bytes of the unpacked stream; false when the stream ends first (or is damaged: `error` says so)
    bool read(char *out, size_t n, std::string &error) {
        z.next_out = (Bytef *)out;
        z.avail_out = (uInt)n;
        while (z.avail_out) {
            if (ended) return false;
            if (!z.avail_in) {
                file.read((char *)in.data(), (std::streamsize)in.size());
                z.next_in = in.data();
                z.avail_in = (uInt)file.gcount();
                if (!z.avail_in) {
                    error = "the download is cut off";
                    return false;
                }
            }
            const int r = inflate(&z, Z_NO_FLUSH);
            if (r == Z_STREAM_END) {
                // another member may follow; at the end of the file there is none
                if (!z.avail_in && file.peek() == std::char_traits<char>::eof()) ended = true;
                else inflateReset(&z);
            } else if (r != Z_OK) {
                error = std::string("the download is damaged (") + (z.msg ? z.msg : "inflate failed") + ")";
                return false;
            }
        }
        return true;
    }
};

// a tar header's number: octal text, or (GNU's way for large values) big-endian binary after a 0x80 byte
uint64_t tar_number(const char *field, size_t size) {
    if ((unsigned char)field[0] & 0x80) {
        uint64_t v = 0;
        for (size_t i = 1; i < size; ++i) v = v << 8 | (unsigned char)field[i];
        return v;
    }
    uint64_t v = 0;
    for (size_t i = 0; i < size && field[i]; ++i)
        if (field[i] >= '0' && field[i] <= '7') v = v * 8 + (uint64_t)(field[i] - '0');
    return v;
}
std::string tar_text(const char *field, size_t size) { return std::string(field, strnlen(field, size)); }

// the root-relative form of a name in the package ("./" and "/" runs dropped); "" when it would leave the package
std::string inside(const std::string &name) {
    if (name.empty() || name[0] == '/') return "";
    std::string out;
    size_t at = 0;
    while (at <= name.size()) {
        size_t end = name.find('/', at);
        if (end == std::string::npos) end = name.size();
        const std::string part = name.substr(at, end - at);
        if (part == "..") return "";
        if (!part.empty() && part != ".") out += (out.empty() ? "" : "/") + part;
        at = end + 1;
    }
    return out;
}

// Unpacks the package's tar stream into `into`: files with their permission bits, folders, hard links (as copies) and
// symbolic links that stay inside the package; GNU long names and pax paths are followed.
void untar(Gunzip &gz, const fs::path &into) {
    std::string error, long_name, long_link, pax_path, pax_link;
    auto outside = [](const std::string &name) {
        return UpdateError{"The package contains a path that leads outside its folder: " + name};
    };
    auto need = [&](char *out, size_t n) {
        if (!gz.read(out, n, error)) throw UpdateError{"The package could not be unpacked: " + (error.empty() ? "it ends early" : error)};
    };
    std::vector<char> chunk(1 << 20);
    for (;;) {
        char h[512];
        if (!gz.read(h, sizeof h, error)) {
            if (!error.empty()) throw UpdateError{"The package could not be unpacked: " + error};
            break;   // the stream ended at a block boundary
        }
        if (std::all_of(h, h + 512, [](char c) { return c == 0; })) break;   // the end marker
        unsigned sum = 0;
        for (int i = 0; i < 512; ++i) sum += (i >= 148 && i < 156) ? ' ' : (unsigned char)h[i];
        if (sum != tar_number(h + 148, 8)) throw UpdateError{"The package is damaged (a tar header's checksum is wrong)"};
        const char type = h[156];
        const uint64_t size = tar_number(h + 124, 12), mode = tar_number(h + 100, 8);
        std::string name = tar_text(h, 100), link = tar_text(h + 157, 100);
        if (std::memcmp(h + 257, "ustar\0", 6) == 0 && h[345]) name = tar_text(h + 345, 155) + "/" + name;   // POSIX prefix
        auto body = [&]() {   // the entry's data (long names and pax records are small)
            std::string data((size_t)size, '\0');
            if (size) need(&data[0], (size_t)size);
            if (size % 512) need(chunk.data(), 512 - size % 512);
            return data;
        };
        if (type == 'L' || type == 'K') {
            std::string v = body();
            v.resize(strnlen(v.data(), v.size()));
            (type == 'L' ? long_name : long_link) = v;
            continue;
        }
        if (type == 'x' || type == 'g') {
            const std::string records = body();
            for (size_t at = 0; type == 'x' && at < records.size();) {   // "<length> <key>=<value>\n"
                const size_t space = records.find(' ', at);
                if (space == std::string::npos) break;
                const size_t length = (size_t)std::strtoull(records.c_str() + at, nullptr, 10);
                if (!length || at + length > records.size()) break;
                const std::string record = records.substr(space + 1, at + length - space - 2);
                const size_t eq = record.find('=');
                if (eq != std::string::npos && record.compare(0, eq, "path") == 0) pax_path = record.substr(eq + 1);
                if (eq != std::string::npos && record.compare(0, eq, "linkpath") == 0) pax_link = record.substr(eq + 1);
                at += length;
            }
            continue;
        }
        if (!pax_path.empty()) name = pax_path;
        else if (!long_name.empty()) name = long_name;
        if (!pax_link.empty()) link = pax_link;
        else if (!long_link.empty()) link = long_link;
        long_name.clear(), long_link.clear(), pax_path.clear(), pax_link.clear();
        const std::string rel = inside(name);
        if (rel.empty() && inside(name + "/x") != "x") throw outside(name);   // "." (the package's own folder) is fine
        const fs::path target = into / rel;
        std::error_code ec;
        if (type == '5') {
            fs::create_directories(target, ec);
            if (ec) throw UpdateError{os_error(ec.value()) + ": '" + target.string() + "'"};
            if (size) body();
            continue;
        }
        if (rel.empty()) throw outside(name);
        fs::create_directories(target.parent_path(), ec);
        if (type == '0' || type == '\0' || type == '7') {
            std::ofstream out(target, std::ios::binary | std::ios::trunc);
            if (!out) throw UpdateError{os_error(errno) + ": '" + target.string() + "'"};
            for (uint64_t left = size; left;) {
                const size_t n = (size_t)std::min<uint64_t>(left, chunk.size());
                need(chunk.data(), n);
                out.write(chunk.data(), (std::streamsize)n);
                left -= n;
            }
            out.close();
            if (out.fail()) throw UpdateError{os_error(errno) + ": '" + target.string() + "'"};
            if (size % 512) need(chunk.data(), 512 - size % 512);
            fs::permissions(target, (fs::perms)(mode & 0777), ec);
        } else if (type == '1') {   // a hard link to an earlier entry: a copy of it
            const std::string from = inside(link);
            if (from.empty()) throw outside(link);
            fs::copy_file(into / from, target, fs::copy_options::overwrite_existing, ec);
            if (ec) throw UpdateError{os_error(ec.value()) + ": '" + target.string() + "'"};
            if (size) body();
        } else if (type == '2') {   // a symbolic link: only one that stays inside the package
            const size_t slash = rel.rfind('/');
            const std::string from = inside((slash == std::string::npos ? std::string() : rel.substr(0, slash + 1)) + link);
            if (link.empty() || link[0] == '/' || from.empty()) throw outside(name + " -> " + link);
            fs::create_symlink(link, target, ec);
            if (ec) throw UpdateError{os_error(ec.value()) + ": '" + target.string() + "'"};
            if (size) body();
        } else {
            throw UpdateError{"The package holds an entry of a kind it must not have (" + name + ")"};
        }
    }
}

// The downloaded AppImage (its SHA-256 is the release's already), moved beside the running one (appimage_part: on its
// file system, which runs programs, so the swap is one rename) and made executable; its VERSION, which the AppImage's
// own runtime takes out (--appimage-extract, no FUSE needed) into update/check, must be the release's. Returns the
// staged file. When the running AppImage's folder can't be written to, the download is kept in the data folder (out of
// update/, which the next start clears) and the player is told where it is.
std::wstring stage_appimage(const std::wstring &file, const std::wstring &data, const std::vector<long long> &version) {
    const std::string image = running_appimage();
    const fs::path download = port::path(file), part = appimage_part(image),
                   check = port::path(join(data, L"update")) / "check";
    std::error_code ec;
    fs::remove(part, ec);
    fs::rename(download, part, ec);
    if (ec) {   // another file system: a copy
        ec.clear();
        if (fs::copy_file(download, part, fs::copy_options::overwrite_existing, ec)) fs::remove(download, ec);
    }
    if (ec) {
        const std::string why = os_error(ec.value());
        fs::remove(part, ec);
        const fs::path kept = port::path(data) / ("UCMR_linux-" + version_text(version) + ".AppImage");
        fs::rename(download, kept, ec);
        throw UpdateError{why + ": '" + part.parent_path().string() + "'\n\nThe new version is downloaded (" +
                          (ec ? download : kept).string() + "). Put it in place of " + image + " yourself, or move the "
                          "AppImage to a folder you can write to."};
    }
    fs::permissions(part, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
                              fs::perms::others_exec, fs::perm_options::replace, ec);
    fs::remove_all(check, ec);
    fs::create_directories(check, ec);
    if (ec) throw UpdateError{os_error(ec.value()) + ": '" + check.string() + "'"};
    port::Spawn s;
    s.argv = {part.string(), "--appimage-extract", "VERSION"};
    s.cwd = check.string();
    s.out = port::Spawn::null;
    port::Child child;
    std::string error;
    if (!port::spawn(s, child, error)) {
        fs::remove(part, ec);
        throw UpdateError{"The new AppImage doesn't start: " + error};
    }
    if (port::wait(child, 120000) < 0 && !child.done) port::kill(child);
    const std::wstring extracted = port::wide((check / "squashfs-root").string());
    const bool same = child.done && child.code == 0 && installed_version(extracted) == version;
    fs::remove_all(check, ec);
    if (!same) {
        fs::remove(part, ec);
        throw UpdateError{"The downloaded AppImage doesn't hold the release's version."};
    }
    return port::wide(part.string());
}

// Puts the staged AppImage (beside the running one) in its place with one rename (the running launcher keeps the old
// file it has open) and starts it once this launcher has ended.
void install_appimage(const std::string &image, const std::wstring &staged) {
    const fs::path target = port::path_utf8(image), part = port::path(staged);
    if (!port::replace(part, target)) {
        const std::string why = os_error(errno);
        std::error_code ec;   // kept under a name the player sees, which the next start's cleanup leaves alone
        const fs::path kept = target.parent_path() / "UCMR_linux-new.AppImage";
        fs::rename(part, kept, ec);
        throw UpdateError{why + ": '" + image + "'\n\nThe new version is downloaded (" + (ec ? part : kept).string() +
                          "). Put it in place of " + image + " yourself."};
    }
    std::string error;   // the new AppImage once this process is gone
    if (!appimage::restart(image, error)) throw UpdateError{"The new version is in place, but it couldn't be started: " + error};
}

#ifdef __APPLE__
// macOS: the downloaded zip (its SHA-256 is the release's already) unpacked by the system's ditto (which keeps the Qt
// frameworks' links and the files' modes) into update/unpacked; its UCMR.app checked (REQUIRED, VERSION) and moved
// beside the running app (app_beside "new": the same folder, so the swap is two renames). When that folder can't be
// written to, the new app stays in the data folder and the player is told where it is. Returns the staged app.
std::wstring stage_app(const std::wstring &archive, const std::wstring &data, const std::vector<long long> &version) {
    const fs::path app = running_app();
    if (app.empty()) throw UpdateError{"This launcher does not run from UCMR.app, so it can't replace it."};
    const fs::path unpacked = port::path(join(data, L"update")) / "unpacked", next = app_beside(app, "new");
    std::error_code ec;
    fs::remove_all(unpacked, ec);
    fs::create_directories(unpacked, ec);
    if (ec) throw UpdateError{os_error(ec.value()) + ": '" + unpacked.string() + "'"};
    port::Spawn s;
    s.argv = {"/usr/bin/ditto", "-x", "-k", utf8(archive), unpacked.string()};
    s.out = port::Spawn::null;
    port::Child child;
    std::string error;
    if (!port::spawn(s, child, error)) throw UpdateError{"The package could not be unpacked: " + error};
    if (port::wait(child, 600000) < 0 && !child.done) port::kill(child);
    if (!child.done || child.code != 0) throw UpdateError{"The package could not be unpacked (it may be damaged)."};
    const fs::path got = unpacked / "UCMR.app", files = got / "Contents" / "Resources" / "UCMR";
    std::string missing;
    for (const char *path : REQUIRED)
        if (!fs::is_regular_file(files / path, ec)) missing += (missing.empty() ? "" : ", ") + std::string(path);
    if (!missing.empty()) throw UpdateError{"Files are missing from the package: " + missing};
    if (installed_version(port::wide(files.string())) != version)
        throw UpdateError{"The VERSION in the package differs from the release's."};
    fs::remove_all(next, ec);
    fs::rename(got, next, ec);
    if (ec) {
        const std::string why = os_error(ec.value());
        const fs::path kept = port::path(data) / ("UCMR-" + version_text(version) + ".app");
        fs::remove_all(kept, ec);
        fs::rename(got, kept, ec);
        throw UpdateError{why + ": '" + app.parent_path().string() + "'\n\nThe new version is downloaded (" +
                          (ec ? got : kept).string() + "). Put it in place of " + app.string() + " yourself, or move "
                          "UCMR to a folder you can write to (Applications)."};
    }
    fs::remove_all(unpacked, ec);
    return port::wide(next.string());
}

// Puts the staged app in place of the running one (two renames in one folder: the running launcher keeps the files
// it has open) and starts it once this launcher has ended; the old app is deleted then.
void install_app(const std::wstring &staged) {
    const fs::path app = running_app(), next = port::path(staged), old = app_beside(app, "old");
    std::error_code ec;
    fs::remove_all(old, ec);
    fs::rename(app, old, ec);
    if (!ec) {
        fs::rename(next, app, ec);
        if (ec) {   // back as it was
            std::error_code ignored;
            fs::rename(old, app, ignored);
        }
    }
    if (ec) throw UpdateError{os_error(ec.value()) + ": '" + app.string() + "'\n\nThe new version is downloaded (" +
                              next.string() + "). Put it in place of " + app.string() + " yourself."};
    // a waiter in its own session: once this process has ended, the new app opens and the old one goes
    port::Spawn s;
    s.argv = {"/bin/sh", "-c", "while kill -0 \"$1\" 2>/dev/null; do sleep 0.2; done; /usr/bin/open -n \"$2\"; rm -rf \"$3\"",
              "ucmr-update", std::to_string(getpid()), app.string(), old.string()};
    s.out = port::Spawn::null;
    s.own_group = true;
    port::Child child;
    std::string error;
    if (!port::spawn(s, child, error)) throw UpdateError{"The new version is in place, but it couldn't be started: " + error};
}
#endif

// Unpacks the downloaded package into update/staged, verifies the result and returns the folder's path (the Windows
// body's rules: a single top folder around everything, UCMR_linux/, is left out). The AppImage's: stage_appimage.
std::wstring stage(const std::wstring &archive, const std::wstring &root, const std::vector<long long> &version) {
#ifdef __APPLE__
    return stage_app(archive, root, version);
#endif
    if (!running_appimage().empty()) return stage_appimage(archive, root, version);
    const fs::path update = port::path(join(root, L"update")), staged = update / "staged", unpacked = update / "unpacked";
    std::error_code ec;
    fs::remove_all(staged, ec);
    fs::remove_all(unpacked, ec);
    fs::create_directories(unpacked, ec);
    if (ec) throw UpdateError{os_error(ec.value()) + ": '" + unpacked.string() + "'"};
    {
        Gunzip gz(port::path(archive));
        if (!gz.file) throw UpdateError{os_error(errno) + ": '" + utf8(archive) + "'"};
        if (!gz.open) throw UpdateError{"zlib could not start"};
        untar(gz, unpacked);
    }
    std::vector<fs::path> top;
    for (fs::directory_iterator it(unpacked, ec), end; !ec && it != end; it.increment(ec)) top.push_back(it->path());
    const bool wrapped = top.size() == 1 && fs::is_directory(fs::symlink_status(top[0], ec));
    fs::rename(wrapped ? top[0] : unpacked, staged, ec);
    if (ec) throw UpdateError{os_error(ec.value()) + ": '" + staged.string() + "'"};
    fs::remove_all(unpacked, ec);
    std::string missing;
    for (const char *path : REQUIRED)
        if (!fs::is_regular_file(staged / path, ec)) missing += (missing.empty() ? "" : ", ") + std::string(path);
    if (!missing.empty()) throw UpdateError{"Files are missing from the package: " + missing};
    const std::wstring staged_text = port::wide(staged.string());
    if (installed_version(staged_text) != version) throw UpdateError{"The VERSION in the package differs from the release's."};
    return staged_text;
}

// Starts the installer of the staged version, which waits for this process to end: its launcher/native/game_starter
// --apply-update, as on Windows (stage checks that it is there); in its own session, so it outlives the launcher. Its
// output goes to analysis/update-apply.log.
void start_apply(const std::wstring &root, const std::wstring &staged) {
#ifdef __APPLE__
    return install_app(staged);
#endif
    if (const std::string image = running_appimage(); !image.empty()) return install_appimage(image, staged);
    port::Spawn s;
    s.argv = {utf8(join(join(join(staged, L"launcher"), L"native"), L"game_starter")), "--apply-update",
              utf8(join(join(staged, L"tools"), L"apply_update")), "--root", utf8(root), "--wait-pid", std::to_string(getpid())};
    s.cwd = utf8(staged);
    s.out = port::Spawn::file;
    s.out_file = utf8(join(join(root, L"analysis"), L"update-apply.log"));
    s.own_group = true;
    std::error_code ec;
    fs::create_directories(port::path(join(root, L"analysis")), ec);
    port::Child child;
    std::string error;
    if (!port::spawn(s, child, error)) throw UpdateError{error};
}
#endif

std::vector<long long> version_of(const char *text) { return parse_version(text ? text : ""); }

}  // namespace

// ------------------------------------------------------------------------------------------------ web.h

bool web::get(const std::string &url, std::string &body, std::string &error, uint64_t limit) {
    body.clear();
    try {
        Http http;
        http.open(widen(url), L"", 30);
        char buf[1 << 16];
        while (DWORD got = http.read(buf, sizeof buf)) {
            body.append(buf, got);
            if (body.size() > limit) throw std::string("the answer is larger than expected");
        }
        return true;
    } catch (const std::string &e) {
        error = e;
        return false;
    }
}

bool web::download(const std::string &url, const std::filesystem::path &file, uint64_t size,
                   const std::function<void(uint64_t, uint64_t)> &progress, std::string &error) {
    namespace fs = std::filesystem;
    auto text = [](const fs::path &p) { const auto t = p.u8string(); return std::string(t.begin(), t.end()); };
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path part = file;
    part += ".part";
    uint64_t done = fs::exists(part, ec) ? fs::file_size(part, ec) : 0;
    if (ec || done > size) {   // an unreadable or too long part: start over
        fs::remove(part, ec);
        done = 0;
    }
    std::ofstream out(part, std::ios::binary | std::ios::app);
    if (!out) {
        error = "This file cannot be written: " + text(part);
        return false;
    }
    int failures = 0;
    std::vector<char> buf(1 << 16);
    while (done < size) {
        const uint64_t start = done;
        try {
            Http http;
            http.open(widen(url), done ? L"Range: bytes=" + std::to_wstring(done) + L"-\r\n" : std::wstring(), 60);
            if (done && http.status != 206) {   // the whole file came instead of the rest: start over
                out.close();
                out.open(part, std::ios::binary | std::ios::trunc);
                done = 0;
            }
            while (DWORD got = http.read(buf.data(), (DWORD)buf.size())) {
                if (done + got > size) throw std::string("more bytes arrived than the file has");
                if (!out.write(buf.data(), got)) throw std::string("writing " + text(part) + " failed");
                done += got;
                if (progress) progress(done, size);
            }
            if (done < size) throw std::string("the connection ended after " + std::to_string(done) + " of " + std::to_string(size) + " bytes");
        } catch (const std::string &e) {   // time-outs, dropped connections, HTTP error statuses: a new try
            failures = done - start >= (1u << 20) ? 0 : failures + 1;
            if (failures >= 8) {
                error = "The download keeps breaking off (" + e + "). Try again later: it continues where it stopped.";
                return false;
            }
            std::this_thread::sleep_for(std::chrono::seconds(std::min(2 * failures, 15)));
        }
    }
    out.close();
    if (!out || fs::file_size(part, ec) != size) {
        error = "The download of " + text(file.filename()) + " did not arrive whole.";
        return false;
    }
    fs::remove(file, ec);
    fs::rename(part, file, ec);
    if (ec) {
        error = "The download cannot be put in place: " + text(file);
        return false;
    }
    return true;
}

extern "C" {

// Writes the installed version, such as "0.10.62", to out. Returns 2 when there is no VERSION (a source checkout).
UN_API int un_update_installed(const un_path_char *root, char *out, int cap) {
    const std::vector<long long> v = installed_version(port::wtext(root, L"."));
    if (v.empty()) return give("", out, cap) < 0 ? -1 : 2;
    return give(version_text(v), out, cap);
}

// 1 when root holds TEST_BUILD: an unofficial test build (made without the maintainer key, tools/maintainer_key.sh).
// Such a build never updates itself, so a release never replaces it without the player knowing.
UN_API int un_update_test_build(const un_path_char *root) {
    std::error_code ec;
    return std::filesystem::is_regular_file(port::path(join(port::wtext(root, L"."), L"TEST_BUILD")), ec) ? 1 : 0;
}

// Looks up the best release above `current` (e.g. "0.10.62") and writes it to out as JSON with version (a list), tag,
// page, notes, url, size and sha256, or writes "null" when there is nothing newer. Returns 1 with the reason in out
// if the lookup failed. Started by RecompLauncher (RECOMPLAUNCHER=1), the answer is always "null": RecompLauncher
// installs the releases itself, so the launcher must not update its own folder.
// 1 when sig (len bytes, DER) signs the SHA-256 sha256_hex as a launcher update must be signed (update_keys.h), else 0:
// core_smoke checks the keys built in with known signatures.
UN_API int un_update_signature_ok(const char *sha256_hex, const unsigned char *sig, int len) {
    unsigned char hash[32];
    return sha256_hex && sig && len > 0 && hash_bytes(sha256_hex, hash) &&
                   signature_ok(hash, std::string(reinterpret_cast<const char *>(sig), size_t(len)))
               ? 1
               : 0;
}

UN_API int un_update_latest(const char *current, int timeout, char *out, int cap) {
    if (env(L"RECOMPLAUNCHER") == L"1") return give("null", out, cap);
    try {
        return give(json::dump(latest_release(version_of(current), timeout > 0 ? timeout : 15), false), out, cap);
    } catch (const UpdateError &e) {
        int status = give(e.message, out, cap);
        return status < 0 ? status : 1;
    }
}

// Writes the newest `count` releases' notes (release_notes above) to out. Returns 1 with the reason in out if the
// lookup failed.
UN_API int un_update_notes(int count, int timeout, char *out, int cap) {
    try {
        return give(json::dump(release_notes(count > 0 ? size_t(count) : 10, timeout > 0 ? timeout : 15), false), out, cap);
    } catch (const UpdateError &e) {
        int status = give(e.message, out, cap);
        return status < 0 ? status : 1;
    }
}

// Fetches the release described by release_json (the object un_update_latest produced) into root\update and writes
// the zip's path to out. The call blocks until done; poll un_update_progress meanwhile. Returns 1 with the reason in
// out on failure.
UN_API int un_update_download(const char *release_json, const un_path_char *root, char *out, int cap) {
    Value release;
    json::parse(release_json ? release_json : "{}", release);
    try {
        return give(utf8(download(release, port::wtext(root, L"."))), out, cap);
    } catch (const UpdateError &e) {
        int status = give(e.message, out, cap);
        return status < 0 ? status : 1;
    }
}

// Progress of the current download: bytes received so far and the expected total (0 when not known).
UN_API void un_update_progress(long long *done, long long *total) {
    if (done) *done = g_done;
    if (total) *total = g_total;
}

// Extracts the downloaded zip into root\update\staged, checks it against `version` (e.g. "0.10.63") and writes the
// folder to out. Returns 1 with the reason in out when the package is unusable.
UN_API int un_update_stage(const un_path_char *archive, const un_path_char *root, const char *version, char *out, int cap) {
    try {
        return give(utf8(stage(port::wtext(archive, L""), port::wtext(root, L"."), version_of(version))), out, cap);
    } catch (const UpdateError &e) {
        int status = give(e.message, out, cap);
        return status < 0 ? status : 1;
    } catch (const std::bad_alloc &) {
        int status = give("out of memory", out, cap);
        return status < 0 ? status : 1;
    }
}

// Launches the staged version's installer, which then waits for this process to end. Returns 1 with the reason in
// out if it would not start.
UN_API int un_update_start_apply(const un_path_char *root, const un_path_char *staged, char *out, int cap) {
    try {
        start_apply(port::wtext(root, L"."), port::wtext(staged, L"."));
        return give("", out, cap);
    } catch (const UpdateError &e) {
        int status = give(e.message, out, cap);
        return status < 0 ? status : 1;
    }
}

// Clears out update\ after an update finished or was given up.
UN_API void un_update_cleanup(const un_path_char *root) { cleanup(port::wtext(root, L".")); }

}  // extern "C"
