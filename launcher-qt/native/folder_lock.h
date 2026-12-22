// folder_lock.h: one importer at a time in a multiplayer data folder (u2import, u3import). The launcher can start one
// before the game, the game starts one when it goes online, and one started by a launcher that was closed keeps running:
// two at once write the same files. The second waits here until the first is done, then finds its work in place.
// The system drops the lock when the program ends, however it ends. Where a lock can't be made (a file system without
// them, a folder that can't be written to), the importer runs as without it.
#pragma once
#include <filesystem>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace port {

class FolderLock {
public:
    explicit FolderLock(const std::filesystem::path &folder) {
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        const std::filesystem::path file = folder / "import.lock";
#ifdef _WIN32
        // not inheritable: the programs an importer starts don't hold it
        h = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        OVERLAPPED at{};
        LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &at);
#else
        fd = open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd < 0) return;
        while (flock(fd, LOCK_EX) != 0 && errno == EINTR) {}
#endif
    }
    ~FolderLock() {
#ifdef _WIN32
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
#else
        if (fd >= 0) close(fd);
#endif
    }
    FolderLock(const FolderLock &) = delete;
    FolderLock &operator=(const FolderLock &) = delete;

private:
#ifdef _WIN32
    HANDLE h = INVALID_HANDLE_VALUE;
#else
    int fd = -1;
#endif
};

}  // namespace port
