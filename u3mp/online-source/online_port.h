// online_port.h - the online libraries (u3_online, u2_online) on Linux and macOS (private source). On Windows this header is
// not used: every file includes its Windows headers as before, so the Windows build is the same. On Linux each file
// includes this header instead, and it gives the Win32 / Winsock names those files call their Linux meaning, one
// small body each (public docs/WINDOWS-DEPENDENCIES.md, phase 5):
//   sockets        BSD sockets under Winsock's names: closesocket, ioctlsocket(FIONBIO), WSAGetLastError with Winsock
//                  numbers, select (any first argument), SO_RCVTIMEO / SO_SNDTIMEO in milliseconds, SO_EXCLUSIVEADDRUSE
//                  (Linux binds exclusively already), keep-alive values, SD_*; SIGPIPE is ignored (online_port_init)
//   files          CreateFileW / ReadFile / WriteFile / MoveFileExW / DeleteFileW / _wfopen on UTF-8 paths ("\" is a
//                  folder separator); files are created with mode 0600 (the sign-in token: owner decision 2026-11-25)
//   DPAPI          CryptProtectData / CryptUnprotectData keep the bytes as they are, behind a marker (a blob without
//                  it is refused, as DPAPI refuses one it did not make): on Linux the settings file's own 0600 mode
//                  protects the token, as decided, instead of an encryption key the user cannot keep
//   handles        GetStdHandle (0 / 1 / 2), CreateEventW (auto-reset) / SetEvent, CreateMutexW (a lock file in
//                  $XDG_RUNTIME_DIR or /tmp: one instance per user) / ReleaseMutex, WaitForSingleObject on both
//   the rest       Sleep, GetTickCount64, GetSystemTime / GetSystemTimeAsFileTime / SystemTimeToFileTime,
//                  GetEnvironmentVariableW, MultiByteToWideChar / WideCharToMultiByte (UTF-8 <-> UTF-32),
//                  SecureZeroMemory, BCryptGenRandom, and MD5 / SHA-1 / SHA-256 / HMAC for fetch_common.cpp (ob_hash)
#pragma once
#ifndef _WIN32

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <unistd.h>
#ifdef __APPLE__
#include <fcntl.h>   // macOS: FD_CLOEXEC on accepted sockets (no accept4)
#ifndef TCP_KEEPIDLE
#define TCP_KEEPIDLE TCP_KEEPALIVE   // macOS's name for the keep-alive idle time
#endif
#endif

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>

// ------------------------------------------------------------------------------------------------ types and constants

#ifndef __cdecl
#define __cdecl   // u2_online_abi.h: x86-64 Linux has one C calling convention (as the runtime's linux_compat.h)
#endif
#ifndef WINAPI
#define WINAPI
#endif
typedef int SOCKET;
typedef uint32_t DWORD;
typedef uint16_t WORD;
typedef uint8_t BYTE;
typedef int BOOL;
typedef uint32_t ULONG;
typedef unsigned long u_long;
typedef uint64_t ULONGLONG;
typedef wchar_t *PWSTR;
typedef union { int64_t QuadPart; } LARGE_INTEGER;
#define MAKEWORD(a, b) ((WORD)(((BYTE)(a)) | ((WORD)((BYTE)(b))) << 8))
// CNG's algorithm names (fetch_common.cpp bhash picks its own hash by them)
#define BCRYPT_MD5_ALGORITHM L"MD5"
#define BCRYPT_SHA1_ALGORITHM L"SHA1"
#define BCRYPT_SHA256_ALGORITHM L"SHA256"
typedef unsigned char UCHAR, *PUCHAR;
typedef void *HANDLE;
typedef const wchar_t *LPCWSTR;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define INVALID_SOCKET (-1)
#define SOCKET_ERROR (-1)
#define MAX_PATH 260
#define INFINITE 0xffffffffu
#define WAIT_OBJECT_0 0u
#define WAIT_ABANDONED 0x80u
#define WAIT_TIMEOUT 0x102u
#define WAIT_FAILED 0xffffffffu
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define STD_INPUT_HANDLE ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define STD_ERROR_HANDLE ((DWORD)-12)
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 1u
#define FILE_SHARE_WRITE 2u
#define FILE_SHARE_DELETE 4u
#define CREATE_ALWAYS 2u
#define OPEN_EXISTING 3u
#define OPEN_ALWAYS 4u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define MOVEFILE_REPLACE_EXISTING 1u
#define CP_UTF8 65001u
#define CRYPTPROTECT_UI_FORBIDDEN 1u
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 2u
#define SD_RECEIVE SHUT_RD
#define SD_SEND SHUT_WR
#define SD_BOTH SHUT_RDWR
#define SO_EXCLUSIVEADDRUSE (-5)   // Windows only; Linux binds exclusively unless SO_REUSEADDR asks otherwise
#define IOC_VENDOR 0x18000000u
#define _WSAIOW(x, y) (0x80000000u | (x) | (y))
#define SIO_KEEPALIVE_VALS _WSAIOW(IOC_VENDOR, 4)
#define WSAEINTR 10004
#define WSAEBADF 10009
#define WSAEACCES 10013
#define WSAEFAULT 10014
#define WSAEINVAL 10022
#define WSAEMFILE 10024
#define WSAEWOULDBLOCK 10035
#define WSAEINPROGRESS 10036
#define WSAEALREADY 10037
#define WSAENOTSOCK 10038
#define WSAEMSGSIZE 10040
#define WSAENOPROTOOPT 10042
#define WSAEADDRINUSE 10048
#define WSAEADDRNOTAVAIL 10049
#define WSAENETDOWN 10050
#define WSAENETUNREACH 10051
#define WSAECONNABORTED 10053
#define WSAECONNRESET 10054
#define WSAENOBUFS 10055
#define WSAEISCONN 10056
#define WSAENOTCONN 10057
#define WSAETIMEDOUT 10060
#define WSAECONNREFUSED 10061
#define WSAEHOSTUNREACH 10065

struct WSADATA { WORD wVersion, wHighVersion; char szDescription[257], szSystemStatus[129]; };
struct tcp_keepalive { u_long onoff, keepalivetime, keepaliveinterval; };
struct SYSTEMTIME { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; };
struct FILETIME { DWORD dwLowDateTime, dwHighDateTime; };
struct DATA_BLOB { DWORD cbData; BYTE *pbData; };

// ------------------------------------------------------------------------------------------------ text

inline std::string ob_utf8(const wchar_t *w, size_t n) {   // UTF-32 to UTF-8
    std::string s;
    for (size_t i = 0; i < n; ++i) {
        const uint32_t c = (uint32_t)w[i];
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) { s += (char)(0xc0 | c >> 6); s += (char)(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { s += (char)(0xe0 | c >> 12); s += (char)(0x80 | (c >> 6 & 0x3f)); s += (char)(0x80 | (c & 0x3f)); }
        else { s += (char)(0xf0 | c >> 18); s += (char)(0x80 | (c >> 12 & 0x3f)); s += (char)(0x80 | (c >> 6 & 0x3f)); s += (char)(0x80 | (c & 0x3f)); }
    }
    return s;
}
inline std::wstring ob_wide(const char *s, size_t n) {   // UTF-8 to UTF-32 (a broken sequence: U+FFFD)
    std::wstring w;
    for (size_t i = 0; i < n;) {
        const unsigned char c = (unsigned char)s[i];
        const int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!len || i + len > n) { w += (wchar_t)0xfffd; ++i; continue; }
        uint32_t v = len == 1 ? c : c & (0x7f >> len);
        bool ok = true;
        for (int k = 1; k < len; ++k) {
            const unsigned char d = (unsigned char)s[i + k];
            if ((d & 0xc0) != 0x80) { ok = false; break; }
            v = v << 6 | (d & 0x3f);
        }
        if (!ok) { w += (wchar_t)0xfffd; ++i; continue; }
        w += (wchar_t)v;
        i += (size_t)len;
    }
    return w;
}
// a path as the file system wants it: UTF-8, "\" turned into "/"
inline std::string ob_path(const wchar_t *p) {
    std::string s = ob_utf8(p, std::wcslen(p));
    for (char &c : s)
        if (c == '\\') c = '/';
    return s;
}
inline int MultiByteToWideChar(unsigned, DWORD, const char *s, int n, wchar_t *out, int cap) {
    const std::wstring w = ob_wide(s, n < 0 ? std::strlen(s) + 1 : (size_t)n);
    if (!cap) return (int)w.size();
    if ((int)w.size() > cap) return 0;
    std::memcpy(out, w.data(), w.size() * sizeof(wchar_t));
    return (int)w.size();
}
inline int WideCharToMultiByte(unsigned, DWORD, const wchar_t *w, int n, char *out, int cap, const char *, BOOL *) {
    const std::string s = ob_utf8(w, n < 0 ? std::wcslen(w) + 1 : (size_t)n);
    if (!cap) return (int)s.size();
    if ((int)s.size() > cap) return 0;
    std::memcpy(out, s.data(), s.size());
    return (int)s.size();
}
// clears memory the compiler may not leave out (Linux: explicit_bzero; macOS has none: byte stores through a volatile
// pointer, which must all happen)
inline void ob_wipe(void *p, size_t n) {
#ifdef __APPLE__
    for (volatile unsigned char *b = static_cast<volatile unsigned char *>(p); n; --n) *b++ = 0;
#else
    explicit_bzero(p, n);
#endif
}
inline void SecureZeroMemory(void *p, size_t n) { ob_wipe(p, n); }
inline DWORD GetEnvironmentVariableW(const wchar_t *name, wchar_t *out, DWORD cap) {
    const char *v = std::getenv(ob_utf8(name, std::wcslen(name)).c_str());
    if (!v) return 0;
    const std::wstring w = ob_wide(v, std::strlen(v));
    if (w.size() + 1 > cap) return (DWORD)(w.size() + 1);   // the size it needs, as Windows answers
    std::memcpy(out, w.data(), w.size() * sizeof(wchar_t));
    out[w.size()] = 0;
    return (DWORD)w.size();
}

// ------------------------------------------------------------------------------------------------ time

inline void Sleep(DWORD ms) {   // keeps errno (Win32's Sleep keeps the last error; macOS's sleep sets ETIMEDOUT)
    const int saved = errno;
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    errno = saved;
}
inline BOOL QueryPerformanceCounter(LARGE_INTEGER *t) {   // nanoseconds of the monotonic clock
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    t->QuadPart = (int64_t)now.tv_sec * 1000000000ll + now.tv_nsec;
    return TRUE;
}
#ifdef __APPLE__
inline DWORD GetCurrentThreadId() {   // macOS: the thread's system-wide id (no gettid)
    uint64_t id = 0;
    pthread_threadid_np(nullptr, &id);
    return (DWORD)id;
}
#else
inline DWORD GetCurrentThreadId() { return (DWORD)syscall(SYS_gettid); }
#endif
inline DWORD GetCurrentProcessId() { return (DWORD)getpid(); }
[[noreturn]] inline void ExitProcess(unsigned code) { std::_Exit((int)code); }
inline unsigned long long GetTickCount64() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000ull + (unsigned long long)(t.tv_nsec / 1000000);
}
// 100 ns units since 1601-01-01 UTC
inline FILETIME ob_filetime(unsigned long long ticks) { return FILETIME{(DWORD)ticks, (DWORD)(ticks >> 32)}; }
inline void GetSystemTimeAsFileTime(FILETIME *f) {
    timespec t{};
    clock_gettime(CLOCK_REALTIME, &t);
    *f = ob_filetime((unsigned long long)t.tv_sec * 10000000ull + (unsigned long long)t.tv_nsec / 100ull + 116444736000000000ull);
}
inline void GetSystemTime(SYSTEMTIME *s) {
    timespec t{};
    clock_gettime(CLOCK_REALTIME, &t);
    std::tm g{};
    gmtime_r(&t.tv_sec, &g);
    *s = SYSTEMTIME{(WORD)(g.tm_year + 1900), (WORD)(g.tm_mon + 1), (WORD)g.tm_wday, (WORD)g.tm_mday, (WORD)g.tm_hour,
                    (WORD)g.tm_min, (WORD)g.tm_sec, (WORD)(t.tv_nsec / 1000000)};
}
inline BOOL SystemTimeToFileTime(const SYSTEMTIME *s, FILETIME *f) {
    std::tm g{};
    g.tm_year = s->wYear - 1900;
    g.tm_mon = s->wMonth - 1;
    g.tm_mday = s->wDay;
    g.tm_hour = s->wHour;
    g.tm_min = s->wMinute;
    g.tm_sec = s->wSecond;
    const time_t t = timegm(&g);
    if (s->wMonth < 1 || s->wMonth > 12 || s->wDay < 1 || s->wDay > 31) return FALSE;
    *f = ob_filetime((unsigned long long)(long long)t * 10000000ull + (unsigned long long)s->wMilliseconds * 10000ull +
                     116444736000000000ull);
    return TRUE;
}

// ------------------------------------------------------------------------------------------------ handles

// One kind of object behind every HANDLE here: a file descriptor (files, the standard streams), an auto-reset event,
// or a named mutex (a locked file).
struct ObHandle {
    enum Kind { file, event, mutex } kind;
    int fd = -1;
    std::mutex m;
    std::condition_variable cv;
    bool signaled = false;
    bool owned = false;
    explicit ObHandle(Kind k) : kind(k) {}
};
inline HANDLE GetStdHandle(DWORD which) {
    static ObHandle in(ObHandle::file), out(ObHandle::file), err(ObHandle::file);
    in.fd = 0, out.fd = 1, err.fd = 2;
    return which == STD_INPUT_HANDLE ? &in : which == STD_OUTPUT_HANDLE ? &out : which == STD_ERROR_HANDLE ? &err : nullptr;
}
inline HANDLE CreateFileW(const wchar_t *path, DWORD access, DWORD, void *, DWORD disposition, DWORD, void *) {
    int flags = O_CLOEXEC;
    flags |= (access & GENERIC_READ) && (access & GENERIC_WRITE) ? O_RDWR : (access & GENERIC_WRITE) ? O_WRONLY : O_RDONLY;
    if (disposition == CREATE_ALWAYS) flags |= O_CREAT | O_TRUNC;
    else if (disposition == OPEN_ALWAYS) flags |= O_CREAT;
    const int fd = ::open(ob_path(path).c_str(), flags, 0600);
    if (fd < 0) return INVALID_HANDLE_VALUE;
    ObHandle *h = new ObHandle(ObHandle::file);
    h->fd = fd;
    return h;
}
inline BOOL ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, void *) {
    ssize_t r;
    do r = ::read(((ObHandle *)h)->fd, buf, n); while (r < 0 && errno == EINTR);
    if (got) *got = r > 0 ? (DWORD)r : 0;
    return r >= 0;
}
inline BOOL WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *put, void *) {
    ssize_t r;
    do r = ::write(((ObHandle *)h)->fd, buf, n); while (r < 0 && errno == EINTR);
    if (put) *put = r > 0 ? (DWORD)r : 0;
    return r >= 0;
}
inline BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER *size) {
    struct stat st{};
    if (::fstat(((ObHandle *)h)->fd, &st) != 0) return FALSE;
    size->QuadPart = (int64_t)st.st_size;
    return TRUE;
}
inline BOOL CreateDirectoryW(const wchar_t *path, void *) { return ::mkdir(ob_path(path).c_str(), 0700) == 0; }
inline BOOL RemoveDirectoryW(const wchar_t *path) { return ::rmdir(ob_path(path).c_str()) == 0; }
#define INVALID_FILE_ATTRIBUTES 0xffffffffu
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
inline DWORD GetFileAttributesW(const wchar_t *path) {
    struct stat st{};
    if (::stat(ob_path(path).c_str(), &st) != 0) return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}
inline DWORD GetTempPathW(DWORD cap, wchar_t *out) {   // $TMPDIR or /tmp, with a closing "/"
    const char *t = std::getenv("TMPDIR");
    std::string d = t && *t ? t : "/tmp";
    if (d.back() != '/') d += '/';
    const std::wstring w = ob_wide(d.data(), d.size());
    if (w.size() + 1 > cap) return (DWORD)(w.size() + 1);
    std::memcpy(out, w.data(), w.size() * sizeof(wchar_t));
    out[w.size()] = 0;
    return (DWORD)w.size();
}
inline BOOL MoveFileExW(const wchar_t *from, const wchar_t *to, DWORD) { return ::rename(ob_path(from).c_str(), ob_path(to).c_str()) == 0; }
inline BOOL DeleteFileW(const wchar_t *path) { return ::unlink(ob_path(path).c_str()) == 0; }
inline FILE *_wfopen(const wchar_t *path, const wchar_t *mode) {
    const std::string m = ob_utf8(mode, std::wcslen(mode));
    if (m.find('w') != std::string::npos || m.find('a') != std::string::npos) {   // created with mode 0600, as CreateFileW
        const int fd = ::open(ob_path(path).c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | (m.find('a') != std::string::npos ? O_APPEND : O_TRUNC), 0600);
        return fd < 0 ? nullptr : fdopen(fd, m.c_str());
    }
    return std::fopen(ob_path(path).c_str(), m.c_str());
}
inline HANDLE CreateEventW(void *, BOOL, BOOL initial, const wchar_t *) {   // auto-reset (the only kind used here)
    ObHandle *h = new ObHandle(ObHandle::event);
    h->signaled = initial != 0;
    return h;
}
inline BOOL SetEvent(HANDLE h) {
    ObHandle *e = (ObHandle *)h;
    {
        std::lock_guard<std::mutex> l(e->m);
        e->signaled = true;
    }
    e->cv.notify_one();
    return TRUE;
}
// "Local\name": one lock file per user and name, in the user's runtime folder (or /tmp)
inline HANDLE CreateMutexW(void *, BOOL, const wchar_t *name) {
    std::string n = ob_utf8(name, std::wcslen(name));
    for (char &c : n)
        if (c == '\\' || c == '/') c = '_';
    const char *dir = std::getenv("XDG_RUNTIME_DIR");
    const std::string path = (dir && *dir ? std::string(dir) : std::string("/tmp")) + "/" + n + "-" + std::to_string(getuid()) + ".lock";
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return nullptr;
    ObHandle *h = new ObHandle(ObHandle::mutex);
    h->fd = fd;
    return h;
}
inline BOOL ReleaseMutex(HANDLE h) {
    ObHandle *m = (ObHandle *)h;
    m->owned = false;
    return ::flock(m->fd, LOCK_UN) == 0;
}
inline DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    ObHandle *o = (ObHandle *)h;
    if (!o || o == INVALID_HANDLE_VALUE) return WAIT_FAILED;
    if (o->kind == ObHandle::event) {
        std::unique_lock<std::mutex> l(o->m);
        if (ms == INFINITE) o->cv.wait(l, [&] { return o->signaled; });
        else if (!o->cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return o->signaled; })) return WAIT_TIMEOUT;
        o->signaled = false;   // auto-reset
        return WAIT_OBJECT_0;
    }
    if (o->kind == ObHandle::mutex) {   // the lock goes with the process when it ends, like an abandoned mutex
        if (o->owned) return WAIT_OBJECT_0;
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms == INFINITE ? 0 : ms);
        for (;;) {
            if (::flock(o->fd, LOCK_EX | LOCK_NB) == 0) {
                o->owned = true;
                return WAIT_OBJECT_0;
            }
            if (ms != INFINITE && std::chrono::steady_clock::now() >= until) return WAIT_TIMEOUT;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    return WAIT_FAILED;
}
inline BOOL CloseHandle(HANDLE h) {
    ObHandle *o = (ObHandle *)h;
    if (!o || o == INVALID_HANDLE_VALUE) return FALSE;
    if (o->fd > 2) ::close(o->fd);
    if (o->fd < 0 || o->fd > 2) delete o;   // the standard streams' objects are static
    return TRUE;
}

// ------------------------------------------------------------------------------------------------ DPAPI and random

// The bytes as they are behind a fixed marker (a malloc'ed copy, freed with LocalFree): the settings file is the user's
// alone (0600). As DPAPI refuses a blob it did not make (another user's, another PC's, a made-up one), unprotect refuses
// bytes without the marker, so such a saved password is not handed on as if it were one.
constexpr char OB_BLOB_MARK[] = "ucmr-0600:";
constexpr DWORD OB_BLOB_MARK_N = sizeof OB_BLOB_MARK - 1;
inline BOOL ob_blob(const BYTE *p, DWORD n, const char *mark, DWORD mark_n, DATA_BLOB *out) {
    out->cbData = mark_n + n;
    out->pbData = (BYTE *)std::malloc(out->cbData ? out->cbData : 1);
    if (!out->pbData) return FALSE;
    if (mark_n) std::memcpy(out->pbData, mark, mark_n);
    if (n) std::memcpy(out->pbData + mark_n, p, n);
    return TRUE;
}
inline BOOL CryptProtectData(DATA_BLOB *in, const wchar_t *, DATA_BLOB *, void *, void *, DWORD, DATA_BLOB *out) {
    return ob_blob(in->pbData, in->cbData, OB_BLOB_MARK, OB_BLOB_MARK_N, out);
}
inline BOOL CryptUnprotectData(DATA_BLOB *in, wchar_t **, DATA_BLOB *, void *, void *, DWORD, DATA_BLOB *out) {
    if (in->cbData < OB_BLOB_MARK_N || std::memcmp(in->pbData, OB_BLOB_MARK, OB_BLOB_MARK_N) != 0) return FALSE;
    return ob_blob(in->pbData + OB_BLOB_MARK_N, in->cbData - OB_BLOB_MARK_N, nullptr, 0, out);
}
inline void *LocalFree(void *p) {
    std::free(p);
    return nullptr;
}
inline long BCryptGenRandom(void *, PUCHAR out, ULONG n, ULONG) {
    for (ULONG done = 0; done < n;) {
#ifdef __APPLE__
        // macOS: getentropy, at most 256 bytes a call, all of them or none
        const ULONG part = n - done < 256 ? n - done : 256;
        const ssize_t got = getentropy(out + done, part) == 0 ? (ssize_t)part : -1;
#else
        const ssize_t got = getrandom(out + done, n - done, 0);
#endif
        if (got < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        done += (ULONG)got;
    }
    return 0;
}

// ------------------------------------------------------------------------------------------------ sockets

inline int ob_wsa(int e) {   // errno as Winsock's number
    switch (e) {
    case EINTR: return WSAEINTR;
    case EBADF: case ENOTSOCK: return WSAENOTSOCK;
    case EACCES: case EPERM: return WSAEACCES;
    case EFAULT: return WSAEFAULT;
    case EINVAL: return WSAEINVAL;
    case EMFILE: case ENFILE: return WSAEMFILE;
    case EAGAIN: case EINPROGRESS: return WSAEWOULDBLOCK;   // a non-blocking connect is WSAEWOULDBLOCK on Winsock too
    case EALREADY: return WSAEALREADY;
    case EMSGSIZE: return WSAEMSGSIZE;
    case ENOPROTOOPT: return WSAENOPROTOOPT;
    case EADDRINUSE: return WSAEADDRINUSE;
    case EADDRNOTAVAIL: return WSAEADDRNOTAVAIL;
    case ENETDOWN: return WSAENETDOWN;
    case ENETUNREACH: return WSAENETUNREACH;
    case ECONNABORTED: return WSAECONNABORTED;
    case ECONNRESET: case EPIPE: return WSAECONNRESET;
    case ENOBUFS: case ENOMEM: return WSAENOBUFS;
    case EISCONN: return WSAEISCONN;
    case ENOTCONN: return WSAENOTCONN;
    case ETIMEDOUT: return WSAETIMEDOUT;
    case ECONNREFUSED: return WSAECONNREFUSED;
    case EHOSTUNREACH: return WSAEHOSTUNREACH;
    default: return 10000 + (e & 0xff);
    }
}
inline int WSAGetLastError() { return ob_wsa(errno); }
// Winsock's length arguments are int *; these overloads take them (the BSD calls take socklen_t *)
inline int getsockopt(SOCKET s, int level, int option, void *value, int *length) {
    socklen_t n = (socklen_t)*length;
    const int r = ::getsockopt(s, level, option, value, &n);
    *length = (int)n;
    return r;
}
inline int getsockname(SOCKET s, sockaddr *a, int *length) {
    socklen_t n = (socklen_t)*length;
    const int r = ::getsockname(s, a, &n);
    *length = (int)n;
    return r;
}
inline SOCKET accept(SOCKET s, sockaddr *a, int *length) {
    socklen_t n = length ? (socklen_t)*length : 0;
#ifdef __APPLE__
    const int r = ::accept(s, a, length ? &n : nullptr);
    if (r >= 0) ::fcntl(r, F_SETFD, FD_CLOEXEC);
#else
    const int r = ::accept4(s, a, length ? &n : nullptr, SOCK_CLOEXEC);
#endif
    if (length) *length = (int)n;
    return r;
}
// recvfrom is also called with a null length, which an overload beside the BSD one cannot take unambiguously: the
// source's recvfrom is ob_recvfrom
inline int ob_recvfrom(SOCKET s, char *b, int n, int flags, sockaddr *a, int *length) {
    socklen_t l = length ? (socklen_t)*length : 0;
    const int r = (int)::recvfrom(s, b, (size_t)n, flags, a, length ? &l : nullptr);
    if (length) *length = (int)l;
    return r;
}
inline int ob_recvfrom(SOCKET s, char *b, int n, int flags, sockaddr *a, std::nullptr_t) {   // no sender wanted
    return (int)::recvfrom(s, b, (size_t)n, flags, a, nullptr);
}
#define recvfrom ob_recvfrom
// the program's arguments as CommandLineToArgvW gives them: one block (LocalFree frees it), UTF-32 strings
inline wchar_t **ob_wide_args(int argc, char **argv, int *count) {
    std::wstring all;
    for (int i = 0; i < argc; ++i) all += ob_wide(argv[i], std::strlen(argv[i])) + L'\0';
    void *block = std::malloc(sizeof(wchar_t *) * (size_t)(argc + 1) + all.size() * sizeof(wchar_t));
    if (!block) return nullptr;
    wchar_t **out = (wchar_t **)block;
    wchar_t *text = (wchar_t *)(out + argc + 1);
    std::memcpy(text, all.data(), all.size() * sizeof(wchar_t));
    for (int i = 0; i < argc; ++i) {
        out[i] = text;
        text += std::wcslen(text) + 1;
    }
    out[argc] = nullptr;
    *count = argc;
    return out;
}
inline int WSAStartup(WORD, WSADATA *) { return 0; }
inline int WSACleanup() { return 0; }
inline int closesocket(SOCKET s) { return ::close(s); }
inline int ioctlsocket(SOCKET s, long, u_long *on) {   // FIONBIO, the only command used here
    const int flags = fcntl(s, F_GETFL);
    if (flags < 0) return -1;
    return fcntl(s, F_SETFL, (on && *on) ? flags | O_NONBLOCK : flags & ~O_NONBLOCK);
}
// SO_RCVTIMEO / SO_SNDTIMEO as Winsock takes them (a DWORD of milliseconds); SO_EXCLUSIVEADDRUSE: nothing to do
inline int ob_setsockopt(SOCKET s, int level, int option, const void *value, socklen_t length) {
    if (level == SOL_SOCKET && option == SO_EXCLUSIVEADDRUSE) return 0;
    if (level == SOL_SOCKET && (option == SO_RCVTIMEO || option == SO_SNDTIMEO) && length == sizeof(DWORD)) {
        DWORD ms;
        std::memcpy(&ms, value, sizeof ms);
        const timeval t{(time_t)(ms / 1000), (suseconds_t)(ms % 1000) * 1000};
        return ::setsockopt(s, level, option, &t, sizeof t);
    }
    return ::setsockopt(s, level, option, value, length);
}
#define setsockopt(s, level, option, value, length) ob_setsockopt((s), (level), (option), (value), (socklen_t)(length))
// SIO_KEEPALIVE_VALS as TCP_KEEPIDLE / TCP_KEEPINTVL; any other control (the UDP connection-reset switch): Linux does not
// report ICMP errors on an unconnected UDP socket anyway, so there is nothing to switch off
inline int WSAIoctl(SOCKET s, DWORD code, void *in, DWORD, void *, DWORD, DWORD *, void *, void *) {
    if (code == SIO_KEEPALIVE_VALS && in) {
        const tcp_keepalive *k = (const tcp_keepalive *)in;
        const int on = k->onoff ? 1 : 0, idle = (int)(k->keepalivetime / 1000), interval = (int)(k->keepaliveinterval / 1000);
        ::setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
        if (on) {
            ::setsockopt(s, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
            ::setsockopt(s, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof interval);
        }
    }
    return 0;
}
// Winsock ignores select's first argument; Linux needs the highest descriptor + 1
#define select(n, r, w, e, t) ::select(FD_SETSIZE, (r), (w), (e), (t))

// Once at the start of each program: a write to a closed connection fails (Winsock's behaviour) instead of ending the
// program with SIGPIPE.
inline void online_port_init() { std::signal(SIGPIPE, SIG_IGN); }

// ------------------------------------------------------------------------------------------------ hashes (fetch_common.cpp)

// MD5 (RFC 1321), SHA-1 and SHA-256 (FIPS 180-4) and HMAC (RFC 2104), streamed (an EBOOT is hashed without a copy)
namespace ob_hash {
inline uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }
inline uint32_t ror(uint32_t v, int n) { return v >> n | v << (32 - n); }
inline uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
inline uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }

inline void md5_block(uint32_t *h, const uint8_t *p) {
    static const uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af,
        0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
        0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
        0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97,
        0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int r[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    uint32_t w[16];
    for (int i = 0; i < 16; ++i) w[i] = le32(p + 4 * i);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; ++i) {
        uint32_t f;
        int g;
        if (i < 16) f = (b & c) | (~b & d), g = i;
        else if (i < 32) f = (d & b) | (~d & c), g = (5 * i + 1) % 16;
        else if (i < 48) f = b ^ c ^ d, g = (3 * i + 5) % 16;
        else f = c ^ (b | ~d), g = (7 * i) % 16;
        const uint32_t t = d;
        d = c, c = b, b = b + rol(a + f + k[i] + w[g], r[(i / 16) * 4 + i % 4]), a = t;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d;
}
inline void sha1_block(uint32_t *h, const uint8_t *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) w[i] = be32(p + 4 * i);
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i) {
        const uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
        const uint32_t k = i < 20 ? 0x5a827999 : i < 40 ? 0x6ed9eba1 : i < 60 ? 0x8f1bbcdc : 0xca62c1d6;
        const uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d, d = c, c = rol(b, 30), b = a, a = t;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
}
inline void sha256_block(uint32_t *h, const uint8_t *p) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
        0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
        0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
        0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
        0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = be32(p + 4 * i);
    for (int i = 16; i < 64; ++i)
        w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] +
               (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10));
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
        const uint32_t t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
        const uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += hh;
}

enum Kind { md5, sha1, sha256 };
// one running hash: 64-byte blocks, the length in bits at the end (little-endian for MD5, big-endian for the SHAs)
struct Hash {
    Kind kind;
    uint32_t h[8] = {};
    uint8_t buf[64] = {};
    size_t fill = 0;
    uint64_t total = 0;
    explicit Hash(Kind k) : kind(k) {
        static const uint32_t iv_md5[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
        static const uint32_t iv_sha1[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
        static const uint32_t iv_sha256[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                              0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        const uint32_t *iv = k == md5 ? iv_md5 : k == sha1 ? iv_sha1 : iv_sha256;
        std::memcpy(h, iv, (size_t)words() * 4);
    }
    int words() const { return kind == md5 ? 4 : kind == sha1 ? 5 : 8; }
    void block(const uint8_t *p) {
        if (kind == md5) md5_block(h, p);
        else if (kind == sha1) sha1_block(h, p);
        else sha256_block(h, p);
    }
    void update(const void *data, size_t n) {
        const uint8_t *p = (const uint8_t *)data;
        total += n;
        if (fill) {
            const size_t c = n < sizeof buf - fill ? n : sizeof buf - fill;
            std::memcpy(buf + fill, p, c);
            fill += c, p += c, n -= c;
            if (fill < sizeof buf) return;
            block(buf);
            fill = 0;
        }
        for (; n >= 64; p += 64, n -= 64) block(p);
        if (n) std::memcpy(buf, p, n);
        fill = n;
    }
    std::string finish() {
        const uint64_t bits = total * 8;
        uint8_t pad[72] = {0x80};
        const size_t zeros = fill < 56 ? 56 - fill : 120 - fill;
        for (int i = 0; i < 8; ++i) pad[zeros + i] = (uint8_t)(kind == md5 ? bits >> (8 * i) : bits >> (56 - 8 * i));
        update(pad, zeros + 8);
        std::string out;
        for (int i = 0; i < words(); ++i)
            for (int b = 0; b < 4; ++b) out += (char)(kind == md5 ? h[i] >> (8 * b) : h[i] >> (24 - 8 * b));
        return out;
    }
};
inline std::string digest(Kind k, const void *data, size_t n) {
    Hash x(k);
    x.update(data, n);
    return x.finish();
}
inline std::string hmac(Kind k, std::string key, const void *data, size_t n) {
    if (key.size() > 64) key = digest(k, key.data(), key.size());
    key.resize(64, '\0');
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) ipad[i] = (uint8_t)(key[i] ^ 0x36), opad[i] = (uint8_t)(key[i] ^ 0x5c);
    Hash in(k);
    in.update(ipad, 64);
    in.update(data, n);
    const std::string inner = in.finish();
    Hash out(k);
    out.update(opad, 64);
    out.update(inner.data(), inner.size());
    SecureZeroMemory(&key[0], key.size());
    SecureZeroMemory(ipad, sizeof ipad);
    SecureZeroMemory(opad, sizeof opad);
    return out.finish();
}
}  // namespace ob_hash

#endif   // !_WIN32
