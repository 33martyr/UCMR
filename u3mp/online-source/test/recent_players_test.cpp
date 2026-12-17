// recent_players_test.cpp - the "Recently played" file (recent_players.h): u2_online.dll's writer and the reader of
// the online section, on a file in a temporary folder; also reads a file as the Uncharted 3 helper writes it.
#include "recent_players.h"

#include <cstdio>
#include <string>

static int g_pass = 0, g_fail = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static std::string slurp(const std::wstring &p) {
    std::string s;
    if (FILE *f = _wfopen(p.c_str(), L"rb")) {
        char b[4096];
        size_t n;
        while ((n = std::fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
        std::fclose(f);
    }
    return s;
}
static void put(const std::wstring &p, const std::string &s) {
    if (FILE *f = _wfopen(p.c_str(), L"wb")) { std::fwrite(s.data(), 1, s.size(), f); std::fclose(f); }
}

int main() {
    using namespace recent_players;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"recent_players_test_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring path = dir + L"\\u2-recent-players.txt";

    // no file: nothing read; nothing to add writes nothing
    CHECK(read(path).empty());
    CHECK(!add(path, {"", "ab", "bad name"}, "2026-11-24T09:00:00Z"));
    CHECK(GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(!add(L"", {"Alpha"}, "2026-11-24T09:00:00Z"));

    // the first room: bad names and the second Alpha left out
    CHECK(add(path, {"Alpha", "Beta_2", "Alpha", "x y", "Gamma-3"}, "2026-11-24T09:00:00Z"));
    CHECK(slurp(path) == "2026-11-24T09:00:00Z\tAlpha\n2026-11-24T09:00:00Z\tBeta_2\n2026-11-24T09:00:00Z\tGamma-3\n");
    CHECK(GetFileAttributesW((path + L".tmp").c_str()) == INVALID_FILE_ATTRIBUTES);

    // met again: to the end with the new time
    CHECK(add(path, {"Beta_2"}, "2026-11-25T10:00:00Z"));
    auto e = read(path);
    CHECK(e.size() == 3 && e[0].name == "Alpha" && e[1].name == "Gamma-3" && e[2].name == "Beta_2" &&
          e[2].time == "2026-11-25T10:00:00Z");

    // the newest 100 are kept
    for (int i = 0; i < 120; ++i) add(path, {"P" + std::to_string(1000 + i)}, "2026-11-26T00:00:00Z");
    e = read(path);
    CHECK(e.size() == 100 && e.front().name == "P1020" && e.back().name == "P1119");

    // a file as the helper writes it, with lines not in the form and a CRLF line: those are left out / read right
    put(path, "garbage\n\n2026-11-24T09:05:07Z\tZed\r\n\tNoTime\n2026-11-24T09:05:08Z\tx\n2026-11-24T09:05:09Z\tLast");
    e = read(path);
    CHECK(e.size() == 2 && e[0].name == "Zed" && e[0].time == "2026-11-24T09:05:07Z" && e[1].name == "Last");

    // the writer replaces the file while the reader's kind of handle is open (every share mode)
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    CHECK(add(path, {"Held"}, "2026-11-27T00:00:00Z"));
    CloseHandle(h);
    e = read(path);
    CHECK(e.size() == 3 && e.back().name == "Held");

    // now_text has the form
    const std::string now = now_text();
    CHECK(now.size() == 20 && now[4] == '-' && now[10] == 'T' && now[19] == 'Z');

    DeleteFileW(path.c_str());
    DeleteFileW((path + L".tmp").c_str());
    RemoveDirectoryW(dir.c_str());
    std::printf("recent players: %d checks, %d failed\n", g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
