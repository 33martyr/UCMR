// Recomp Achievements (src/runtime_achievements.cpp) against a stand-in for RecompLauncher's side of the channel: a
// named pipe on Windows, a Unix socket elsewhere. Checks hello, the launcher's "quiet", the earlier trophies from the
// saved trophy files (platinum and the trophy earned while connecting left out of them), a trophy earned while
// connected, and that the platinum never goes out.
#include "../src/runtime_achievements.cpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

static char user_dir[600];
extern "C" const char *runtime_file_user_dir(void) { return user_dir; }
static int tlou = 0;
extern "C" int runtime_is_tlou(void) { return tlou; }

namespace {

void write_file(const std::string &path, const char *text) {
    FILE *f = std::fopen(path.c_str(), "w");
    assert(f);
    std::fputs(text, f);
    std::fclose(f);
}

void make_dir(const std::string &path) {
#ifdef _WIN32
    _mkdir(path.c_str());
#else
    mkdir(path.c_str(), 0700);
#endif
}

// The launcher's end: listen, accept, read lines, write lines.
struct Launcher {
#ifdef _WIN32
    HANDLE pipe = INVALID_HANDLE_VALUE;
    std::string name;
    void listen() {
        name = "\\\\.\\pipe\\ucmr-achievements-test-" + std::to_string(GetCurrentProcessId());
        pipe = CreateNamedPipeA(name.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 2,
                                4096, 4096, 0, nullptr);
        assert(pipe != INVALID_HANDLE_VALUE);
    }
    void accept() {
        const BOOL ok = ConnectNamedPipe(pipe, nullptr);
        assert(ok || GetLastError() == ERROR_PIPE_CONNECTED);
    }
    bool read_byte(char &c) {
        DWORD got = 0;
        return ReadFile(pipe, &c, 1, &got, nullptr) && got == 1;
    }
    void write(const std::string &s) {
        DWORD done = 0;
        WriteFile(pipe, s.data(), (DWORD)s.size(), &done, nullptr);
    }
    void close_all() { CloseHandle(pipe); }
#else
    int server = -1, conn = -1;
    std::string name;
    void listen() {
        name = "/tmp/ucmr-ach-test-" + std::to_string(getpid()) + ".sock";
        unlink(name.c_str());
        server = socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", name.c_str());
        assert(bind(server, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0);
        assert(::listen(server, 2) == 0);
    }
    void accept() {
        conn = ::accept(server, nullptr, nullptr);
        assert(conn >= 0);
    }
    bool read_byte(char &c) { return recv(conn, &c, 1, 0) == 1; }
    void write(const std::string &s) { assert(send(conn, s.data(), s.size(), 0) == (ssize_t)s.size()); }
    void close_all() {
        close(conn);
        close(server);
        unlink(name.c_str());
    }
#endif
    std::string line() {
        std::string out;
        char c;
        while (read_byte(c) && c != '\n') out += c;
        return out;
    }
};

}  // namespace

int main() {
    // A user folder with saved trophies: U1 1, 5 and the platinum, U3 2, The Last of Us 3; U2 9 is earned while connecting.
    std::snprintf(user_dir, sizeof(user_dir), "%s/ucmr-ach-test-user", std::getenv("TMPDIR") ? std::getenv("TMPDIR")
                  : std::getenv("TEMP") ? std::getenv("TEMP") : "/tmp");
    make_dir(user_dir);
    make_dir(std::string(user_dir) + "/trophy");
    write_file(std::string(user_dir) + "/trophy/trophy01.txt", "1 100\n0 101\n5 102\n");
    write_file(std::string(user_dir) + "/trophy/trophy02.txt", "9 103\n");
    write_file(std::string(user_dir) + "/trophy/trophy03.txt", "2 104\n");
    write_file(std::string(user_dir) + "/trophy/trophy00.txt", "3 105\n0 106\n");

    // before start (no session yet) nothing is kept
    runtime_achievements_trophy(1, 7);

    Launcher launcher;
    launcher.listen();
#ifdef _WIN32
    _putenv_s("RL_SESSION", launcher.name.c_str());
#else
    setenv("RL_SESSION", launcher.name.c_str(), 1);
#endif
    runtime_achievements_start();
    runtime_achievements_start();   // only once
    runtime_achievements_trophy(2, 9);   // earned while connecting: sent as new, not as earlier
    runtime_achievements_trophy(2, 0);   // the platinum: never sent
    launcher.accept();
    const std::string hello = launcher.line();
    std::printf("hello: %s\n", hello.c_str());
    assert(hello.find("\"t\":\"hello\"") != std::string::npos);
    assert(hello.find("\"console\":\"ps3\"") != std::string::npos);
    assert(!runtime_achievements_quiet());
    launcher.write("{\"t\":\"quiet\"}\n");

    const std::vector<std::string> expected = {
        "{\"t\":\"native\",\"id\":101,\"earlier\":true}",
        "{\"t\":\"native\",\"id\":105,\"earlier\":true}",
        "{\"t\":\"native\",\"id\":302,\"earlier\":true}",
        "{\"t\":\"event\",\"name\":\"tlou_403\",\"frame\":0,\"earlier\":true}",
        "{\"t\":\"native\",\"id\":209}",
    };
    for (const std::string &want : expected) {
        const std::string got = launcher.line();
        std::printf("got: %s\n", got.c_str());
        assert(got == want);
    }
    for (int i = 0; i < 100 && !runtime_achievements_quiet(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    assert(runtime_achievements_quiet());   // the launcher shows the toasts now

    runtime_achievements_trophy(3, 0);    // platinum: nothing
    runtime_achievements_trophy(3, 58);   // live
    const std::string live = launcher.line();
    std::printf("got: %s\n", live.c_str());
    assert(live == "{\"t\":\"native\",\"id\":358}");

    runtime_achievements_trophy(0, 12);   // no such list in the Collection: nothing
    tlou = 1;
    runtime_achievements_trophy(0, 13);   // The Last of Us' own list
    const std::string last = launcher.line();
    std::printf("got: %s\n", last.c_str());
    assert(last == "{\"t\":\"event\",\"name\":\"tlou_413\",\"frame\":0}");
    tlou = 0;

    // the launcher goes away: the next trophy finds the channel closed, and the popups come back
    launcher.close_all();
    runtime_achievements_trophy(1, 2);
    runtime_achievements_trophy(1, 3);
    assert(!runtime_achievements_quiet());

    for (const char *f : {"trophy00.txt", "trophy01.txt", "trophy02.txt", "trophy03.txt"}) std::remove((std::string(user_dir) + "/trophy/" + f).c_str());
    std::printf("achievements-test: ok\n");
    return 0;
}
