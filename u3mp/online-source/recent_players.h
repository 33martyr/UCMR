// recent_players.h - the "Recently played" files: the players this PC met in online matches, for the launcher's
// list in the RPCN section (online_section.cpp reads them). One file per game in the launcher's user folder:
//   u3-recent-players.txt  written by the Uncharted 3 helper in the game (u3x_fixes.cpp, block "v7.254 recent")
//   u2-recent-players.txt  written by u2_online.dll (the members of the rooms it joins), with add() below
// Text, one line per player, oldest first: "YYYY-MM-DDTHH:MM:SSZ<TAB>name<LF>" (UTC). A player met again loses the old
// line and gets a new one at the end; the newest 100 lines are kept. A file is written whole to "<file>.tmp" and moved
// over the old one, so a reader never sees half a file; read() opens with every share mode, so that move still works.
#pragma once
#ifdef _WIN32
#include <windows.h>
#else
#include "online_port.h"
#endif

#include <cstdio>
#include <string>
#include <vector>

namespace recent_players {

constexpr size_t KEEP = 100;

struct Entry {
    std::string time, name;   // time as written ("2026-11-24T09:05:07Z"), name the RPCN name
};

// an RPCN name: 3..16 of A-Z a-z 0-9 _ -
inline bool name_ok(const std::string &n) {
    if (n.size() < 3 || n.size() > 16) return false;
    for (char c : n)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    return true;
}

// the file's lines in file order (oldest first); lines not in the form are left out; empty when there is no file
inline std::vector<Entry> read(const std::wstring &path) {
    std::vector<Entry> out;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    std::string data;
    char buf[4096];
    DWORD got = 0;
    while (data.size() < (1u << 20) && ReadFile(h, buf, sizeof buf, &got, nullptr) && got) data.append(buf, got);
    CloseHandle(h);
    size_t a = 0;
    while (a < data.size()) {
        size_t b = data.find('\n', a);
        if (b == std::string::npos) b = data.size();
        std::string line = data.substr(a, b - a);
        a = b + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0) continue;
        Entry e{line.substr(0, tab), line.substr(tab + 1)};
        if (name_ok(e.name)) out.push_back(std::move(e));
    }
    return out;
}

// now in the file's form (UTC)
inline std::string now_text() {
    SYSTEMTIME st;
    GetSystemTime(&st);
    char t[32];
    std::snprintf(t, sizeof t, "%04u-%02u-%02uT%02u:%02u:%02uZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                  st.wSecond);
    return t;
}

inline bool write_whole(const std::wstring &path, const std::string &text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const bool ok = text.empty() || (WriteFile(h, text.data(), DWORD(text.size()), &put, nullptr) && put == text.size());
    CloseHandle(h);
    return ok;
}

// The players `names` (other names, empty ones and duplicates are skipped) were met now: they go to the end of the
// file at `path`. False when nothing was written.
inline bool add(const std::wstring &path, const std::vector<std::string> &names, const std::string &when = now_text()) {
    std::vector<std::string> fresh;
    for (const std::string &n : names) {
        bool twice = false;
        for (const std::string &f : fresh) twice = twice || f == n;
        if (name_ok(n) && !twice) fresh.push_back(n);
    }
    if (path.empty() || fresh.empty()) return false;
    std::vector<Entry> kept;
    for (Entry &e : read(path)) {
        bool again = false;
        for (const std::string &f : fresh) again = again || f == e.name;
        if (!again) kept.push_back(std::move(e));
    }
    for (const std::string &f : fresh) kept.push_back({when, f});
    const size_t from = kept.size() > KEEP ? kept.size() - KEEP : 0;
    std::string text;
    for (size_t i = from; i < kept.size(); ++i) text += kept[i].time + "\t" + kept[i].name + "\n";
    // the folder of a community server's own list may not exist yet: every missing folder above the file is made
    for (size_t at = path.find_first_of(L"\\/", 1); at != std::wstring::npos; at = path.find_first_of(L"\\/", at + 1))
        CreateDirectoryW(path.substr(0, at).c_str(), nullptr);
    const std::wstring tmp = path + L".tmp";
    if (!write_whole(tmp, text)) return false;
    if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(tmp.c_str());
    return write_whole(path, text);   // the move can fail while another program holds the file: write it in place
}

}  // namespace recent_players
