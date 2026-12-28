// cinevale-media: the sandboxed box (build feature "sandbox"; docs/features.md, Sandbox). The app starts it with a role
// and one link (fd 3, or two pipe handles on Windows) and nothing else. It finishes starting, locks itself down
// (Lockdown.h), says Hello with what's in force, then does one job on handles the app passes and exits. Media is parsed
// here only after the lockdown: whatever a hostile file does, it does inside this process.
#include "Channel.h"
#include "Lockdown.h"
#include "MediaJobsBox.h"
#include "Wire.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <arpa/inet.h>
#include <csignal>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

using namespace Sandbox;

namespace {

std::mutex sendLock; // the job's thread and the heartbeat both send
std::atomic<uint64_t> workDone{0};

bool sendFrame(Channel &ch, const Wire::Writer &w)
{
    std::lock_guard lock(sendLock);
    return ch.send(w.frame());
}

#ifndef _WIN32
// Everything but stdin/out/err and the link: a handle the app didn't mean to give never stays open in here.
void closeOthers()
{
    std::vector<int> fds;
    if (DIR *d = opendir("/dev/fd")) {
        while (dirent *e = readdir(d))
            if (e->d_name[0] != '.')
                fds.push_back(std::atoi(e->d_name));
        closedir(d);
    }
    for (int fd : fds)
        if (fd > 3)
            close(fd); // includes the listing's own fd, already closed: harmless (EBADF)
}
#endif

#ifdef CINEVALE_SANDBOX_TESTS
// What an exploit would try (tests/sandbox_test.cpp asks for each): "" when it was blocked, else what got through.
std::string tryEscape(const std::string &what, const std::string &arg)
{
#ifndef _WIN32
    if (what == "read") {
        const int fd = open(arg.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            return {};
        char c;
        const ssize_t n = read(fd, &c, 1);
        close(fd);
        return n >= 0 ? "read " + arg : std::string();
    }
    if (what == "list") {
        DIR *d = opendir(arg.c_str());
        if (!d)
            return {};
        closedir(d);
        return "listed " + arg;
    }
    if (what == "write") {
        const int fd = open(arg.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0)
            return {};
        close(fd);
        return "created " + arg;
    }
    if (what == "connect" || what == "udp") {
        const int s = socket(AF_INET, what == "udp" ? SOCK_DGRAM : SOCK_STREAM, 0);
        if (s < 0)
            return {};
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(uint16_t(std::atoi(arg.c_str())));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        const bool sent = what == "udp" ? sendto(s, "x", 1, 0, reinterpret_cast<sockaddr *>(&a), sizeof(a)) == 1
                                        : connect(s, reinterpret_cast<sockaddr *>(&a), sizeof(a)) == 0;
        close(s);
        return sent ? what + " to port " + arg : std::string();
    }
    if (what == "unix") { // a local socket, to reach another program's control socket
        const int s = socket(AF_UNIX, SOCK_STREAM, 0);
        if (s < 0)
            return {};
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::strncpy(a.sun_path, arg.c_str(), sizeof(a.sun_path) - 1);
        const bool joined = connect(s, reinterpret_cast<sockaddr *>(&a), sizeof(a)) == 0;
        close(s);
        return joined ? "connected to " + arg : std::string();
    }
    if (what == "fork") {
        const pid_t p = fork();
        if (p == 0)
            _exit(0);
        if (p < 0)
            return {};
        waitpid(p, nullptr, 0);
        return "forked";
    }
    if (what == "exec") { // in a child if one can be made (an exec here would end the box), else right here
        const pid_t p = fork();
        char *args[] = {const_cast<char *>(arg.c_str()), nullptr};
        char *envp[] = {nullptr};
        if (p < 0) {
            execve(arg.c_str(), args, envp); // returns only if refused
            return {};
        }
        if (p == 0) {
            execve(arg.c_str(), args, envp);
            _exit(127);
        }
        int status = 0;
        waitpid(p, &status, 0);
        return WIFEXITED(status) && WEXITSTATUS(status) == 127 ? "forked (the exec itself was refused)" : "ran " + arg;
    }
    if (what == "dlopen") {
        void *h = dlopen(arg.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h)
            return {};
        dlclose(h);
        return "loaded " + arg;
    }
    if (what == "crash") // what a decoder bug does: the app must notice, say so and carry on
        std::abort();
    if (what == "spin") // a decoder in an endless loop: busy, alive, never done; the app must notice it's stuck
        for (volatile unsigned long long n = 0;; n = n + 1) {}
    if (what == "signal") // the app, or any other process of the user's
        return ::kill(pid_t(std::atoi(arg.c_str())), 0) == 0 ? "could signal pid " + arg : std::string();
    return "unknown escape " + what;
#else
    (void)arg;
    return "not tried on Windows yet: " + what;
#endif
}
#endif

std::string selfDir(const char *argv0)
{
#ifdef __APPLE__
    char buf[4096];
    uint32_t size = sizeof(buf);
    char real[PATH_MAX];
    if (_NSGetExecutablePath(buf, &size) == 0 && realpath(buf, real)) {
        const std::string s(real);
        return s.substr(0, s.rfind('/'));
    }
#elif defined(__linux__)
    char buf[4096];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        const std::string s(buf, size_t(n));
        return s.substr(0, s.rfind('/'));
    }
#endif
    const std::string s(argv0 ? argv0 : "");
    const size_t slash = s.find_last_of("/\\");
    return slash == std::string::npos ? std::string(".") : s.substr(0, slash);
}

} // namespace

int main(int argc, char **argv)
{
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL); // the app gone: so are we
#endif
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
    closeOthers();
#endif
    Policy policy;
    bool strict = false;
    bool unlocked = false; // tests only: show that the escape tests notice an escape
    Handle in = 3, out = 3;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--job")
            policy.role = Policy::Job;
        else if (a == "--player")
            policy.role = Policy::Player;
        else if (a == "--strict")
            strict = true;
#ifdef CINEVALE_SANDBOX_TESTS
        else if (a == "--no-lockdown")
            unlocked = true;
        else if (a == "--lie")
            MediaJobsBox::lieForTests = true;
#endif
        else if (a == "--app" && i + 1 < argc)
            ++i; // the app's view of its folder: ours is found from our own path, never taken from the command line
        else if (a == "--in" && i + 1 < argc)
            in = Handle(std::strtoull(argv[++i], nullptr, 10));
        else if (a == "--out" && i + 1 < argc)
            out = Handle(std::strtoull(argv[++i], nullptr, 10));
    }
    policy.gpu = !strict; // hardware encoders and decoders, unless Strict
    policy.appDir = selfDir(argc > 0 ? argv[0] : nullptr);
#ifdef _WIN32
    Channel ch(in, out, 0, Channel::Accept::Handles); // the app's handles, already duplicated into this process
#else
    (void)out;
    Channel ch(in, Channel::Accept::Handles);
#endif

    MediaJobsBox::prepare(policy); // what must be loaded before the lockdown
    const Outcome locked = unlocked ? Outcome{false, "not locked (a test)"} : lockdown(policy);
    if (!sendFrame(ch, Wire::Writer(Wire::Hello).u32(Wire::Version).u8(locked.sandboxed ? 1 : 0).str(locked.what)))
        return 1;

    // The heartbeat: how much work is done so far, every 2 s. The app gone (the link closed): exit at once.
    std::thread([&ch] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            if (!sendFrame(ch, Wire::Writer(Wire::Heartbeat).u64(workDone.load())))
                std::_Exit(0);
        }
    }).detach(); // lifetime-ok: the process ends with its job (std::_Exit below); it only sends on the link, under sendLock

    std::string frame;
    std::vector<Handle> handles;
    if (ch.receive(&frame, &handles, -1) != Channel::Ok)
        std::_Exit(0);
    Wire::Reader req(frame);
#ifdef CINEVALE_SANDBOX_TESTS
    if (req.type() == Wire::Escape) {
        const std::string what = req.str(), arg = req.str();
        sendFrame(ch, Wire::Writer(Wire::Done).str(req.done() ? tryEscape(what, arg) : std::string("bad request")));
        std::_Exit(0);
    }
#endif
    const auto send = [&ch](const Wire::Writer &w) { return sendFrame(ch, w); };
    const auto receive = [&ch](std::string *f, int ms) { return ch.receive(f, nullptr, ms) == Channel::Ok; };
    MediaJobsBox::run(req, handles, strict, send, receive, workDone);
    std::_Exit(0); // no static destructors racing the heartbeat thread
}
