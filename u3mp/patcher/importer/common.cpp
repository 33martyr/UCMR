// importer/common.cpp: see importer.hpp.
#include "importer.hpp"

#include "inflate.h"   // launcher-qt/native/inflate.h

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#endif
#include "port.h"     // launcher-qt/native/port.h: spawn, the program's path, libraries
#ifndef _WIN32
#include "sha256.h"   // launcher-qt/native/sha256.h (Windows keeps bcrypt)
#endif

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace u3imp {

// ------------------------------------------------------------------------------------------------ text and paths
#ifdef _WIN32
fs::path P(const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); }
#else
fs::path P(const std::string &s) {   // a backslash (the Windows separator in joins and plan files) is a "/" here
    std::u8string u(s.begin(), s.end());
    for (char8_t &c : u)
        if (c == u8'\\') c = u8'/';
    return fs::path(u);
}
#endif
std::string S(const fs::path &p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}
std::string fwd(const fs::path &p) {
    std::string s = S(p.lexically_normal());
    for (char &c : s)
        if (c == '\\') c = '/';
    while (s.size() > 1 && s.back() == '/' && !(s.size() == 3 && s[1] == ':')) s.pop_back();
    return s;
}
std::string lower(std::string s) {
    for (char &c : s) c = char(std::tolower((unsigned char)c));
    return s;
}
bool starts(const std::string &s, const std::string &p) { return s.compare(0, p.size(), p) == 0; }
bool ends(const std::string &s, const std::string &p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }
std::string strip(const std::string &s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
std::vector<std::string> split(const std::string &s, char c) {
    std::vector<std::string> out;
    size_t a = 0;
    while (true) {
        const size_t b = s.find(c, a);
        out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) return out;
        a = b + 1;
    }
}
std::string now_text() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char b[32];
    std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &tm);
    return b;
}
std::string fmt(const char *f, ...) {
    va_list a, b;
    va_start(a, f);
    va_copy(b, a);
    const int n = std::vsnprintf(nullptr, 0, f, a);
    va_end(a);
    std::string s(size_t(n > 0 ? n : 0), '\0');
    std::vsnprintf(s.data(), s.size() + 1, f, b);
    va_end(b);
    return s;
}

// ------------------------------------------------------------------------------------------------ output
namespace {
std::mutex g_out;
}
void log(const std::string &line) {
    std::lock_guard<std::mutex> l(g_out);
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}
const char *g_event_prefix = "@U3MP ";
void event(const Value &kw) { log(g_event_prefix + dumps(kw)); }
Value obj(std::initializer_list<std::pair<std::string, Value>> kv) {
    Value v = Value::object();
    for (const auto &[k, x] : kv) v.set(k, x);
    return v;
}
Value str(const std::string &s) { return Value::text(s); }
Value num(long long v) { return Value::integer(v); }

// ------------------------------------------------------------------------------------------------ JSON
namespace {
void dumps1(std::string &o, const Value &v, bool sort_keys) {
    switch (v.kind) {
    case Value::Null: o += "null"; return;
    case Value::Bool: o += v.b ? "true" : "false"; return;
    case Value::Int: o += std::to_string(v.i); return;
    case Value::Float: o += json::real(v.f); return;
    case Value::String: json::quote(o, v.s); return;
    case Value::Array:
        o += '[';
        for (size_t k = 0; k < v.items.size(); k++) {
            if (k) o += ", ";
            dumps1(o, v.items[k], sort_keys);
        }
        o += ']';
        return;
    case Value::Object: {
        std::vector<const std::pair<std::string, Value> *> f;
        for (const auto &x : v.fields) f.push_back(&x);
        if (sort_keys)   // Python sorts by code point: for UTF-8 text the byte order is the same
            std::stable_sort(f.begin(), f.end(), [](auto *a, auto *b) { return a->first < b->first; });
        o += '{';
        for (size_t k = 0; k < f.size(); k++) {
            if (k) o += ", ";
            json::quote(o, f[k]->first);
            o += ": ";
            dumps1(o, f[k]->second, sort_keys);
        }
        o += '}';
        return;
    }
    }
}
void dump1(std::string &o, const Value &v, int depth) {
    const std::string pad(size_t(depth + 1), ' '), end(size_t(depth), ' ');
    if (v.kind == Value::Array && !v.items.empty()) {
        o += "[\n";
        for (size_t k = 0; k < v.items.size(); k++) {
            o += pad;
            dump1(o, v.items[k], depth + 1);
            o += k + 1 < v.items.size() ? ",\n" : "\n";
        }
        o += end + "]";
    } else if (v.kind == Value::Object && !v.fields.empty()) {
        o += "{\n";
        for (size_t k = 0; k < v.fields.size(); k++) {
            o += pad;
            json::quote(o, v.fields[k].first);
            o += ": ";
            dump1(o, v.fields[k].second, depth + 1);
            o += k + 1 < v.fields.size() ? ",\n" : "\n";
        }
        o += end + "}";
    } else
        dumps1(o, v, false);
}
}  // namespace
std::string dumps(const Value &v, bool sort_keys) {
    std::string o;
    dumps1(o, v, sort_keys);
    return o;
}
std::string dump_indent1(const Value &v) {
    std::string o;
    dump1(o, v, 0);
    return o;
}
Value load_json(const fs::path &p) {
    Value v;
    if (!json::parse(read_text(p), v)) throw u3::Stop("not JSON: " + S(p));
    return v;
}
std::optional<Value> try_json(const fs::path &p) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return std::nullopt;
    try {
        Value v;
        if (json::parse(read_text(p), v)) return v;
    } catch (const std::exception &) {
    }
    return std::nullopt;
}

// ------------------------------------------------------------------------------------------------ files
Bytes read_bytes(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw u3::Stop("[Errno 2] No such file or directory: '" + S(p) + "'");
    f.seekg(0, std::ios::end);
    Bytes b(size_t(f.tellg()));
    f.seekg(0);
    if (!b.empty()) f.read(reinterpret_cast<char *>(b.data()), std::streamsize(b.size()));
    return b;
}
std::string read_text(const fs::path &p) {
    const Bytes b = read_bytes(p);
    return std::string(b.begin(), b.end());
}
void write_bytes(const fs::path &p, const Bytes &b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) throw u3::Stop("cannot write " + S(p));
    if (!b.empty()) f.write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size()));
    if (!f) throw u3::Stop("cannot write " + S(p));
}
void write_text(const fs::path &p, const std::string &t) { write_bytes(p, Bytes(t.begin(), t.end())); }

#ifdef _WIN32
// One SHA-256 provider for the whole process (opening one costs far more than hashing a small file; CNG lets every
// thread create its own hash from the same provider). `alg` stays unused.
static BCRYPT_ALG_HANDLE sha256_provider() {
    static const BCRYPT_ALG_HANDLE h = [] {
        BCRYPT_ALG_HANDLE a = nullptr;
        BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
        return a;
    }();
    return h;
}
Sha256::Sha256() {
    BCryptCreateHash(sha256_provider(), reinterpret_cast<BCRYPT_HASH_HANDLE *>(&hash), nullptr, 0, nullptr, 0, 0);
}
Sha256::~Sha256() {
    if (hash) BCryptDestroyHash(static_cast<BCRYPT_HASH_HANDLE>(hash));
}
void Sha256::update(const void *data, size_t n) {
    const auto *p = static_cast<const unsigned char *>(data);
    while (n) {
        const ULONG k = ULONG(std::min<size_t>(n, 1u << 30));
        BCryptHashData(static_cast<BCRYPT_HASH_HANDLE>(hash), const_cast<PUCHAR>(p), k, 0);
        p += k;
        n -= k;
    }
}
Bytes Sha256::digest() {
    Bytes d(32);
    BCryptFinishHash(static_cast<BCRYPT_HASH_HANDLE>(hash), d.data(), 32, 0);
    return d;
}
#else
// Linux: the shared implementation (launcher-qt/native/sha256.h); `hash` holds it, `alg` stays unused
Sha256::Sha256() { hash = new sha256::Hash(); }
Sha256::~Sha256() { delete static_cast<sha256::Hash *>(hash); }
void Sha256::update(const void *data, size_t n) { static_cast<sha256::Hash *>(hash)->update(data, n); }
Bytes Sha256::digest() {
    Bytes d(32);
    static_cast<sha256::Hash *>(hash)->finish(d.data());
    return d;
}
#endif
std::string Sha256::hex() {
    static const char *H = "0123456789abcdef";
    std::string s;
    for (uint8_t c : digest()) {
        s += H[c >> 4];
        s += H[c & 15];
    }
    return s;
}
std::string sha256_hex(const void *data, size_t n) {
    Sha256 h;
    h.update(data, n);
    return h.hex();
}
Bytes sha256_raw(const void *data, size_t n) {
    Sha256 h;
    h.update(data, n);
    return h.digest();
}
std::string sha256_file(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw u3::Stop("[Errno 2] No such file or directory: '" + S(p) + "'");
    Sha256 h;
    // one read buffer per thread, made once: a fresh zero-filled buffer per file cost more than hashing the small files
    // (46 864 speech files, hashed before and after a step)
    thread_local std::vector<char> buf(1 << 20);
    while (f) {
        f.read(buf.data(), std::streamsize(buf.size()));
        if (f.gcount() > 0) h.update(buf.data(), size_t(f.gcount()));
    }
    return h.hex();
}
namespace {
struct HashCache {
    std::mutex m;
    std::unordered_map<std::string, std::pair<std::pair<uint64_t, int64_t>, std::string>> map;
};
HashCache &hash_cache() {
    static HashCache c;
    return c;
}
// the cache key of a path: one separator, so a path the recipe built ("work/overlay-r3/...") and the same file found by
// a pattern ("work\overlay-r3\...") share their entry
std::string hash_key(const fs::path &p) {
    std::string k = S(p);
    std::replace(k.begin(), k.end(), '\\', '/');
    return k;
}
bool file_stamp(const fs::path &p, uint64_t &size, int64_t &mt) {
    std::error_code ec;
    size = fs::file_size(p, ec);
    if (ec) return false;
    mt = int64_t(fs::last_write_time(p, ec).time_since_epoch().count());
    return !ec;
}
}  // namespace
std::string sha256_cached(const fs::path &p) {
    uint64_t size = 0;
    int64_t mt = 0;
    if (!file_stamp(p, size, mt)) return sha256_file(p);   // reports the missing file
    const std::string key = hash_key(p);
    HashCache &c = hash_cache();
    {
        std::lock_guard<std::mutex> l(c.m);
        auto it = c.map.find(key);
        if (it != c.map.end() && it->second.first == std::make_pair(size, mt)) return it->second.second;
    }
    const std::string h = sha256_file(p);
    std::lock_guard<std::mutex> l(c.m);
    c.map[key] = {{size, mt}, h};
    return h;
}
void sha256_remember(const fs::path &p, const std::string &hex) {
    uint64_t size = 0;
    int64_t mt = 0;
    if (!file_stamp(p, size, mt)) return;
    HashCache &c = hash_cache();
    std::lock_guard<std::mutex> l(c.m);
    c.map[hash_key(p)] = {{size, mt}, hex};
}
// The hash cache between runs (_recipe/hashes.tsv): one line per file below `root`, "size<TAB>time<TAB>sha256<TAB>path"
// with the path relative to root ('/' between names), so it holds when the whole folder is moved (an update's swap). An
// entry counts only while the file's size and modification time are the same; lines that do not parse are skipped.
void hash_cache_load(const fs::path &file, const fs::path &root) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return;
    const std::string base = hash_key(root);
    HashCache &c = hash_cache();
    std::lock_guard<std::mutex> l(c.m);
    for (std::string line; std::getline(f, line);) {
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1),
                     d = b == std::string::npos ? b : line.find('\t', b + 1);
        if (d == std::string::npos || d - b - 1 != 64) continue;
        try {
            const uint64_t size = std::stoull(line.substr(0, a));
            const int64_t mt = std::stoll(line.substr(a + 1, b - a - 1));
            c.map[base + "/" + line.substr(d + 1)] = {{size, mt}, line.substr(b + 1, 64)};
        } catch (const std::exception &) {
        }
    }
}
void hash_cache_save(const fs::path &file, const fs::path &root) {
    const std::string base = hash_key(root) + "/";
    std::string text;
    {
        HashCache &c = hash_cache();
        std::lock_guard<std::mutex> l(c.m);
        std::vector<std::pair<std::string, std::string>> v;   // (relative path, line)
        for (const auto &[k, e] : c.map)
            if (k.compare(0, base.size(), base) == 0)
                v.push_back({k.substr(base.size()), std::to_string(e.first.first) + "\t" + std::to_string(e.first.second) + "\t" + e.second + "\t"});
        std::sort(v.begin(), v.end());
        for (const auto &[rel, head] : v) text += head + rel + "\n";
    }
    try {
        write_text(P(S(file) + ".tmp"), text);
        std::error_code ec;
        fs::rename(P(S(file) + ".tmp"), file, ec);
    } catch (const std::exception &) {   // only a speed-up: a run without it is the same
    }
}
uint64_t tree_size(const fs::path &folder) {
    uint64_t n = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(folder, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        std::error_code e2;
        if (it->is_regular_file(e2)) n += it->file_size(e2);
    }
    return n;
}
#ifdef _WIN32
// One entry and everything below it. A link (a junction, a symbolic link) is removed itself and never entered:
// std::filesystem takes a junction for an ordinary folder, so remove_all would delete the files it points to (the
// hard-link view of earlier versions links the player's own PS4 game folders that way).
static void rmtree_entry(const std::wstring &p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return;
    const bool link = a & FILE_ATTRIBUTE_REPARSE_POINT, dir = a & FILE_ATTRIBUTE_DIRECTORY;
    if (dir && !link) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((p + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring n = fd.cFileName;
                if (n != L"." && n != L"..") rmtree_entry(p + L"\\" + n);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    if (!link && (a & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(p.c_str(), a & ~DWORD(FILE_ATTRIBUTE_READONLY));
    if (dir) RemoveDirectoryW(p.c_str());
    else DeleteFileW(p.c_str());
}
#endif
void rmtree(const fs::path &p) {
#ifdef _WIN32
    std::wstring w = p.native();
    for (wchar_t &c : w)
        if (c == L'/') c = L'\\';
    while (w.size() > 3 && w.back() == L'\\') w.pop_back();
    rmtree_entry(w);
#else
    std::error_code ec;   // here remove_all removes a symbolic link itself, never what it points to
    for (auto it = fs::recursive_directory_iterator(p, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (std::error_code e2; it->is_directory(e2) && !it->is_symlink(e2))   // a read-only folder keeps its files here
            fs::permissions(it->path(), fs::perms::owner_all, fs::perm_options::add, e2);
    fs::remove_all(p, ec);
#endif
}
bool rmtree_retry(const fs::path &p, double seconds) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(int64_t(seconds * 1000));
    std::error_code ec;
    while (fs::exists(p, ec)) {
        rmtree(p);
        if (!fs::exists(p, ec) || std::chrono::steady_clock::now() > deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    return !fs::exists(p, ec);
}
std::string zlib_inflate(const std::string &z) {
    if (z.size() < 6) throw u3::Stop("zlib data too short");
    std::string out;
    try {
        inflate::Inflater(reinterpret_cast<const unsigned char *>(z.data()) + 2, z.size() - 6, out).run();
    } catch (const inflate::InflateError &e) {
        throw u3::Stop("zlib data damaged: " + e.message);
    }
    return out;
}

// ------------------------------------------------------------------------------------------------ processes
#ifdef _WIN32
namespace {
std::wstring wide(const std::string &s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}
std::wstring quote_arg(const std::wstring &a) {   // the rules CommandLineToArgvW reads back
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring o = L"\"";
    for (size_t i = 0;; i++) {
        size_t bs = 0;
        while (i < a.size() && a[i] == L'\\') {
            i++;
            bs++;
        }
        if (i == a.size()) {
            o.append(bs * 2, L'\\');
            break;
        }
        if (a[i] == L'"') o.append(bs * 2 + 1, L'\\');
        else o.append(bs, L'\\');
        o += a[i];
    }
    return o + L"\"";
}
}  // namespace

namespace {
std::wstring env_block(const std::vector<std::pair<std::string, std::string>> &env);

// CreateProcessW passing the child only its standard handles: with every inheritable handle of the process, a child
// also kept the files other threads had open at that moment (a level written while objdump started could not be
// renamed into place until objdump ended, "being used by another process")
BOOL create_process(std::wstring &cmd, std::wstring &block, const std::wstring &cwd, STARTUPINFOW &si0, PROCESS_INFORMATION &pi) {
    std::vector<HANDLE> h;
    for (HANDLE x : {si0.hStdInput, si0.hStdOutput, si0.hStdError})
        if (x && x != INVALID_HANDLE_VALUE && std::find(h.begin(), h.end(), x) == h.end()) h.push_back(x);
    SIZE_T n = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &n);
    std::vector<char> buf(n);
    STARTUPINFOEXW si{};
    si.StartupInfo = si0;
    si.StartupInfo.cb = sizeof si;
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
    if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &n)) return FALSE;
    BOOL ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, h.data(), h.size() * sizeof(HANDLE), nullptr, nullptr);
    if (ok)
        ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                            block.data(), cwd.empty() ? nullptr : cwd.c_str(), &si.StartupInfo, &pi);
    const DWORD e = GetLastError();
    DeleteProcThreadAttributeList(si.lpAttributeList);
    SetLastError(e);
    return ok;
}
}

int run_split(const std::vector<std::string> &argv, const fs::path &cwd, const std::vector<std::pair<std::string, std::string>> &env, std::string &out,
              std::string &err) {
    std::wstring cmd;
    for (const auto &a : argv) cmd += (cmd.empty() ? L"" : L" ") + quote_arg(wide(a));
    std::wstring block = env_block(env);
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE ord = nullptr, owr = nullptr, erd = nullptr, ewr = nullptr;
    if (!CreatePipe(&ord, &owr, &sa, 0) || !CreatePipe(&erd, &ewr, &sa, 0)) throw u3::Stop("cannot create a pipe");
    SetHandleInformation(ord, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(erd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = owr;
    si.hStdError = ewr;
    PROCESS_INFORMATION pi{};
    std::wstring cwdw = cwd.wstring();
    const BOOL ok = create_process(cmd, block, cwdw, si, pi);
    const DWORD e = GetLastError();
    CloseHandle(owr);
    CloseHandle(ewr);
    CloseHandle(nul);
    if (!ok) {
        CloseHandle(ord);
        CloseHandle(erd);
        throw u3::Stop(fmt("[WinError %lu] cannot start %s", e, argv.empty() ? "" : argv[0].c_str()));
    }
    auto drain = [](HANDLE h, std::string *s) {
        char buf[65536];
        DWORD got = 0;
        while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got) s->append(buf, got);
    };
    std::thread t(drain, erd, &err);
    drain(ord, &out);
    t.join();
    CloseHandle(ord);
    CloseHandle(erd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return int(code);
}

namespace {
std::wstring env_block(const std::vector<std::pair<std::string, std::string>> &env) {
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> vars;
    if (wchar_t *block = GetEnvironmentStringsW()) {
        for (wchar_t *p = block; *p; p += wcslen(p) + 1) {
            std::wstring kv(p);
            const size_t eq = kv.find(L'=', 1);
            if (eq == std::wstring::npos) continue;
            std::wstring k = kv.substr(0, eq), up = k;
            for (auto &c : up) c = wchar_t(towupper(c));
            vars[up] = {k, kv.substr(eq + 1)};
        }
        FreeEnvironmentStringsW(block);
    }
    for (const auto &[k, v] : env) {
        std::wstring wk = wide(k), up = wk;
        for (auto &c : up) c = wchar_t(towupper(c));
        vars[up] = {wk, wide(v)};
    }
    std::wstring block;
    for (const auto &[up, kv] : vars) block += kv.first + L"=" + kv.second + L'\0';
    block += L'\0';
    return block;
}
}  // namespace

int run(const std::vector<std::string> &argv, const fs::path &cwd, const std::vector<std::pair<std::string, std::string>> &env,
        const std::function<void(const std::string &)> &on_line) {
    std::wstring cmd;
    for (const auto &a : argv) cmd += (cmd.empty() ? L"" : L" ") + quote_arg(wide(a));
    // environment: ours plus the extra variables (replacing same-named ones, case-insensitive like Windows)
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> vars;
    if (wchar_t *block = GetEnvironmentStringsW()) {
        for (wchar_t *p = block; *p; p += wcslen(p) + 1) {
            std::wstring kv(p);
            const size_t eq = kv.find(L'=', 1);
            if (eq == std::wstring::npos) continue;
            std::wstring k = kv.substr(0, eq), up = k;
            for (auto &c : up) c = wchar_t(towupper(c));
            vars[up] = {k, kv.substr(eq + 1)};
        }
        FreeEnvironmentStringsW(block);
    }
    for (const auto &[k, v] : env) {
        std::wstring wk = wide(k), up = wk;
        for (auto &c : up) c = wchar_t(towupper(c));
        vars[up] = {wk, wide(v)};
    }
    std::wstring block;
    for (const auto &[up, kv] : vars) block += kv.first + L"=" + kv.second + L'\0';
    block += L'\0';
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) throw u3::Stop("cannot create a pipe");
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    std::wstring cwdw = cwd.wstring();
    const BOOL ok = create_process(cmd, block, cwdw, si, pi);
    const DWORD err = GetLastError();
    CloseHandle(wr);
    CloseHandle(nul);
    if (!ok) {
        CloseHandle(rd);
        throw u3::Stop(fmt("[WinError %lu] cannot start %s", err, argv.empty() ? "" : argv[0].c_str()));
    }
    std::string pending;
    char buf[65536];
    DWORD got = 0;
    while (ReadFile(rd, buf, sizeof buf, &got, nullptr) && got) {
        pending.append(buf, got);
        size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            on_line(line);
            pending.erase(0, nl + 1);
        }
    }
    if (!pending.empty()) {
        if (pending.back() == '\r') pending.pop_back();
        on_line(pending);
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return int(code);
}

fs::path exe_dir() {
    wchar_t b[32768];
    const DWORD n = GetModuleFileNameW(nullptr, b, 32768);
    return fs::path(std::wstring(b, n)).parent_path();
}

std::string find_program(const std::vector<fs::path> &dirs, const std::string &name, const std::vector<std::string> &extra) {
    std::error_code ec;
    for (const fs::path &d : dirs)
        if (fs::is_regular_file(d / P(name + ".exe"), ec)) return S(d / P(name + ".exe"));
    wchar_t b[32768];
    if (SearchPathW(nullptr, wide(name).c_str(), L".exe", 32768, b, nullptr)) return S(fs::path(b));
    for (const std::string &e : extra)
        if (fs::is_regular_file(P(e), ec)) return e;
    return "";
}
#else
// Linux: port::spawn with an argv vector (no command line to quote)
namespace {
// this process's environment with the extra variables (replacing same-named ones; names are case-sensitive here)
port::Spawn spawn_of(const std::vector<std::string> &argv, const fs::path &cwd, const std::vector<std::pair<std::string, std::string>> &env) {
    std::map<std::string, std::string> vars;
    for (char **p = environ; p && *p; ++p) {
        const std::string kv = *p;
        const size_t eq = kv.find('=', 1);
        if (eq != std::string::npos) vars[kv.substr(0, eq)] = kv.substr(eq + 1);
    }
    for (const auto &[k, v] : env) vars[k] = v;
    port::Spawn s;
    s.argv = argv;
    s.cwd = S(cwd);
    s.set_env = true;
    for (const auto &[k, v] : vars) s.env.push_back(k + "=" + v);
    return s;   // stdin: /dev/null
}
void drain(int fd, std::string *s) {
    char buf[65536];
    for (long n; (n = port::read_some(fd, buf, sizeof buf, -1)) > 0;) s->append(buf, size_t(n));
}
}  // namespace

int run_split(const std::vector<std::string> &argv, const fs::path &cwd, const std::vector<std::pair<std::string, std::string>> &env, std::string &out,
              std::string &err) {
    port::Spawn s = spawn_of(argv, cwd, env);
    s.out = port::Spawn::pipe;
    s.err = port::Spawn::err_pipe;
    port::Child c;
    std::string why;
    if (!port::spawn(s, c, why)) throw u3::Stop(why);
    std::thread t(drain, c.err, &err);
    drain(c.out, &out);
    t.join();
    port::close(c);
    return port::wait(c);
}

int run(const std::vector<std::string> &argv, const fs::path &cwd, const std::vector<std::pair<std::string, std::string>> &env,
        const std::function<void(const std::string &)> &on_line) {
    port::Spawn s = spawn_of(argv, cwd, env);
    s.out = port::Spawn::pipe;   // stderr too
    port::Child c;
    std::string why;
    if (!port::spawn(s, c, why)) throw u3::Stop(why);
    std::string pending;
    char buf[65536];
    for (long got; (got = port::read_some(c.out, buf, sizeof buf, -1)) > 0;) {
        pending.append(buf, size_t(got));
        size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            on_line(line);
            pending.erase(0, nl + 1);
        }
    }
    if (!pending.empty()) {
        if (pending.back() == '\r') pending.pop_back();
        on_line(pending);
    }
    port::close(c);
    return port::wait(c);
}

fs::path exe_dir() { return port::executable_path().parent_path(); }

// the program next to us (dirs), else on PATH, else one of `extra`; "" when there is none
std::string find_program(const std::vector<fs::path> &dirs, const std::string &name, const std::vector<std::string> &extra) {
    std::error_code ec;
    for (const fs::path &d : dirs)
        if (fs::is_regular_file(d / P(name), ec)) return S(d / P(name));
    const std::string found = port::find_program(name);
    if (found.find('/') != std::string::npos) return found;
    for (const std::string &e : extra)
        if (fs::is_regular_file(P(e), ec)) return e;
    return "";
}
#endif

int online_fetch(const fs::path &library, const std::vector<std::string> &args,
                 const std::function<void(const std::string &)> &on_line, std::string &why) {
    void *lib = port::load_library(library);
    if (!lib) {
        why = "the online library did not load (" + S(library) + ")";
        return -1;
    }
    using Line = void (*)(const char *, void *);
    using Fetch = int (*)(int, const char *const *, Line, void *);
    const auto fetch = (Fetch)port::symbol(lib, "u3_online_fetch");
    if (!fetch) {
        why = "the online library has no game-data download";
        return -1;
    }
    std::vector<const char *> argv;
    for (const std::string &a : args) argv.push_back(a.c_str());
    const Line line = [](const char *text, void *ctx) { (*(const std::function<void(const std::string &)> *)ctx)(text); };
    return fetch((int)argv.size(), argv.data(), line, (void *)&on_line);
}

std::string explain_fetch_fails(const std::vector<std::string> &fails) {
    std::string f;
    bool refused = false;
    for (const std::string &x : fails) {
        f += (f.empty() ? "" : "; ") + x;
        refused |= x.find(" HTTP 403") != std::string::npos;
    }
    if (!refused) return f;
    return "the DNS server sent the game to its original online host, which refuses every request (HTTP 403), not to the "
           "community server: enter the community server's DNS in \"Set up multiplayer\", not a public one or the "
           "router's (" + f + ")";
}

}  // namespace u3imp
