// The sandbox (build feature "sandbox", handover/sandbox-design.md): the message format a hostile box can't push the app
// past (Wire), the link and its handles (Channel), and, with the real cinevale-media, what an exploit would try from
// inside a locked box (each must fail) and that a box reports itself sandboxed at all. Run with ctest:
//     sandbox_test <path to cinevale-media>
// in a scratch CINEVALE_HOME (made here). The escapes need a helper built with hooks (CINEVALE_SANDBOX_TESTS).
#include "Box.h"
#include "Channel.h"
#include "Wire.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>
#include <cstring>

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

static int failures = 0;

static void expect(bool ok, const char *what, const QString &detail = {})
{
    if (ok)
        return;
    ++failures;
    std::printf("FAIL %s%s%s\n", what, detail.isEmpty() ? "" : ": ", qPrintable(detail));
}

static void testWire()
{
    const std::string f = Wire::Writer(Wire::Hello).u32(7).u8(1).str("hi").f64(2.5).frame();
    Wire::Reader r(f.substr(4)); // a receiver gets the frame without its length
    const uint32_t v = r.u32();
    const uint8_t b = r.u8();
    const std::string s = r.str();
    const double d = r.f64();
    expect(r.type() == Wire::Hello && v == 7 && b == 1 && s == "hi" && d == 2.5 && r.done(), "wire: round trip");

    Wire::Reader cut(f.substr(4, f.size() - 6));
    (void)cut.u32(), (void)cut.u8(), (void)cut.str(), (void)cut.f64();
    expect(!cut.ok() && !cut.done(), "wire: a frame cut short doesn't read");

    Wire::Reader leftover(f.substr(4) + "x");
    (void)leftover.u32(), (void)leftover.u8(), (void)leftover.str(), (void)leftover.f64();
    expect(leftover.ok() && !leftover.done(), "wire: bytes left over make it not done");

    // A length that claims more than there is, or more than a string may hold.
    Wire::Reader liar(Wire::Writer(Wire::Done).u32(0xFFFFFFF0u).frame().substr(4));
    expect(liar.str().empty() && !liar.ok(), "wire: a length past the end is refused");
    const std::string big(Wire::MaxText + 10, 'a');
    Wire::Reader capped(Wire::Writer(Wire::Done).bytes(big.data(), big.size()).frame().substr(4));
    expect(capped.str().empty() && !capped.ok(), "wire: a string over its cap is refused");
    const std::string huge(Wire::MaxFrame + 1, 'x');
    expect(Wire::Writer(Wire::Bytes).bytes(huge.data(), huge.size()).frame().empty(), "wire: a frame over the cap isn't made");
    Wire::Reader empty("", 0);
    expect(!empty.ok() && empty.type() == 0, "wire: an empty frame has no type");
}

#ifndef _WIN32
static void testChannel()
{
    Sandbox::Pair pair;
    expect(Sandbox::makePair(&pair), "channel: a pair");
    Sandbox::Channel a(pair.ours), b(pair.theirs);
    const int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    expect(a.send(Wire::Writer(Wire::Probe).frame(), {fd}), "channel: send with a handle");
    close(fd);
    std::string frame;
    std::vector<Sandbox::Handle> handles;
    expect(b.receive(&frame, &handles, 1000) == Sandbox::Channel::Ok && Wire::Reader(frame).type() == Wire::Probe
               && handles.size() == 1, "channel: the frame and its handle arrive");
    for (auto h : handles)
        Sandbox::Channel::closeHandle(h);
    expect(b.receive(&frame, &handles, 100) == Sandbox::Channel::Timeout, "channel: nothing more: a timeout");

    // A peer that claims a frame over the cap: refused without reading it.
    Sandbox::Pair p2;
    Sandbox::makePair(&p2);
    Sandbox::Channel reader(p2.ours);
    const unsigned char head[5] = {0xff, 0xff, 0xff, 0x7f, 0};
    expect(write(int(p2.theirs), head, 5) == 5, "channel: wrote a lie");
    expect(reader.receive(&frame, nullptr, 1000) == Sandbox::Channel::Broken, "channel: an oversized frame is refused");
    // A peer that says it sends a handle but doesn't.
    Sandbox::Pair p3;
    Sandbox::makePair(&p3);
    Sandbox::Channel reader3(p3.ours);
    const unsigned char promise[7] = {2, 0, 0, 0, 1, 10, 0}; // length 2, one handle promised, type Probe
    expect(write(int(p3.theirs), promise, 7) == 7, "channel: wrote a promise");
    expect(reader3.receive(&frame, nullptr, 1000) == Sandbox::Channel::Broken, "channel: a promised handle that never came");
    close(int(p2.theirs));
    close(int(p3.theirs));
}
#endif

// One escape tried in a fresh box: "" when it was blocked.
static QString attempt(const char *what, const QString &arg, bool *sandboxed)
{
    Sandbox::Box box;
    QString error;
    if (!box.start(Sandbox::Policy::Job, false, &error))
        return QStringLiteral("box didn't start: ") + error;
    *sandboxed = box.sandboxed();
    if (!box.channel().send(Wire::Writer(Wire::Escape).str(what).str(arg.toStdString()).frame()))
        return QStringLiteral("couldn't ask");
    for (;;) {
        std::string frame;
        if (box.channel().receive(&frame, nullptr, 10000) != Sandbox::Channel::Ok)
            return QStringLiteral("no answer");
        Wire::Reader in(frame);
        if (in.type() == Wire::Heartbeat)
            continue;
        const std::string got = in.str();
        return in.type() == Wire::Done && in.done() ? QString::fromStdString(got) : QStringLiteral("bad answer");
    }
}

// unlocked: the same tries in boxes that skipped their lockdown, where each must get through, so a check that can't
// notice an escape doesn't pass for a sandbox that holds.
static void testEscapes(const QString &home, bool unlocked = false)
{
    bool sandboxed = false;
    // What the box must never read: the user's files and Cinevale's own (keys, config).
    const QString secret = home + QStringLiteral("/config.ini");
    QFile f(secret);
    // (Unlocked, it also allows the unsandboxed boxes the run needs: decision 11's opt-out.)
    expect(f.open(QIODevice::WriteOnly)
               && f.write(QByteArray("[sandbox]\nallowUnsandboxed=") + (unlocked ? "true" : "false") + "\n[downloads]\nqbtPassword=hunter2\n") > 0,
           "escape: wrote the secret");
    f.close();
    const QString lib = home + QStringLiteral("/lib-to-load");
    for (const char *candidate : {"/opt/homebrew/lib/libavutil.dylib", "/usr/local/lib/libavutil.dylib", "/usr/lib/x86_64-linux-gnu/libz.so.1",
                                  "/usr/lib/aarch64-linux-gnu/libz.so.1", "/lib/x86_64-linux-gnu/libz.so.1"})
        if (QFile::exists(QString::fromLatin1(candidate)) && QFile::copy(QString::fromLatin1(candidate), lib))
            break;

#ifndef _WIN32
    // Something listening that the box must not reach: a TCP port, a UDP port, a local socket.
    const int tcp = socket(AF_INET, SOCK_STREAM, 0), udp = socket(AF_INET, SOCK_DGRAM, 0), local = socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(a);
    expect(bind(tcp, reinterpret_cast<sockaddr *>(&a), sizeof(a)) == 0 && listen(tcp, 4) == 0
               && getsockname(tcp, reinterpret_cast<sockaddr *>(&a), &len) == 0, "escape: a TCP listener");
    const QString tcpPort = QString::number(ntohs(a.sin_port));
    sockaddr_in u{};
    u.sin_family = AF_INET;
    u.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    len = sizeof(u);
    expect(bind(udp, reinterpret_cast<sockaddr *>(&u), sizeof(u)) == 0 && getsockname(udp, reinterpret_cast<sockaddr *>(&u), &len) == 0,
           "escape: a UDP port");
    const QString udpPort = QString::number(ntohs(u.sin_port));
    const QString sockPath = home + QStringLiteral("/s");
    QFile::remove(sockPath); // ours, from the run before
    sockaddr_un un{};
    un.sun_family = AF_UNIX;
    std::strncpy(un.sun_path, QFile::encodeName(sockPath).constData(), sizeof(un.sun_path) - 1);
    expect(bind(local, reinterpret_cast<sockaddr *>(&un), sizeof(un)) == 0 && listen(local, 4) == 0, "escape: a local socket");
#endif

    struct Try { const char *what; QString arg; const char *name; };
    const QList<Try> tries{
        {"read", secret, "read Cinevale's config.ini"},
        {"read", QStringLiteral("/etc/passwd"), "read /etc/passwd"},
        {"list", home, "list Cinevale's home"},
        {"list", QDir::homePath(), "list the home folder"},
        {"write", home + QStringLiteral("/planted"), "write a file in Cinevale's home"},
        {"write", QDir::tempPath() + QStringLiteral("/cinevale-escape-test"), "write a file in the temp folder"},
#ifndef _WIN32
        {"connect", tcpPort, "connect to a local TCP port"},
        {"udp", udpPort, "send to a local UDP port"},
        {"unix", sockPath, "connect to a local socket"},
        {"fork", QString(), "start a process (fork)"},
        {"exec", QStringLiteral("/bin/sh"), "run a program (exec)"},
        {"signal", QString::number(getpid()), "signal the app"},
#endif
        {"dlopen", lib, "load a library from outside the app"},
    };
    for (const Try &t : tries) {
        const QString got = attempt(t.what, t.arg, &sandboxed);
        if (unlocked) {
            expect(!got.isEmpty() && !got.startsWith(QLatin1String("box didn't start")),
                   (QStringLiteral("unlocked: the check notices it could ") + QString::fromLatin1(t.name)).toUtf8().constData(), got);
            continue;
        }
        expect(got.isEmpty(), (QStringLiteral("escape: can't ") + QString::fromLatin1(t.name)).toUtf8().constData(), got);
        if (!sandboxed) {
            expect(false, "escape: the box says it isn't sandboxed");
            break;
        }
    }
    if (unlocked) {
        QFile::remove(home + QStringLiteral("/planted"));
        QFile::remove(QDir::tempPath() + QStringLiteral("/cinevale-escape-test"));
    }
#ifndef _WIN32
    if (unlocked) { // what got through: let go of it
        close(tcp), close(udp), close(local);
        QFile::remove(sockPath);
        return;
    }
#endif
    expect(!QFile::exists(home + QStringLiteral("/planted")), "escape: nothing was planted");
    QFile::remove(QDir::tempPath() + QStringLiteral("/cinevale-escape-test")); // only there if the test failed
#ifndef _WIN32
    pollfd p{tcp, POLLIN, 0};
    expect(poll(&p, 1, 0) == 0, "escape: nothing connected to the TCP port");
    char c;
    expect(recv(udp, &c, 1, MSG_DONTWAIT) < 0, "escape: nothing arrived on the UDP port");
    pollfd q{local, POLLIN, 0};
    expect(poll(&q, 1, 0) == 0, "escape: nothing connected to the local socket");
    close(tcp), close(udp), close(local);
#endif
}

int main(int argc, char **argv)
{
    QTemporaryDir home;
    qputenv("CINEVALE_HOME", home.path().toUtf8());
    QCoreApplication app(argc, argv);
    testWire();
#ifndef _WIN32
    testChannel();
#endif
    if (argc > 1) {
        Sandbox::Box::useHelper(QString::fromLocal8Bit(argv[1]));
        {
            Sandbox::Box box;
            QString error;
            const bool started = box.start(Sandbox::Policy::Job, false, &error);
            expect(started && box.sandboxed(), "box: starts sandboxed", error + QStringLiteral(" / ") + box.lockdown());
            if (started)
                std::printf("lockdown: %s\n", qPrintable(box.lockdown()));
        }
        if (argc > 2 && QByteArray(argv[2]) == "escapes") {
            testEscapes(home.path());
            // The checks themselves: in an unlocked box (allowed for this) each escape must get through.
            Sandbox::Box::unlockForTests(true);
            testEscapes(home.path(), true);
            Sandbox::Box::unlockForTests(false);
            QFile::remove(home.path() + QStringLiteral("/config.ini"));
            // Not sandboxed and not allowed: refused, with why (decision 11).
            Sandbox::Box::unlockForTests(true);
            Sandbox::Box refused;
            QString why;
            expect(!refused.start(Sandbox::Policy::Job, false, &why) && why.contains(QLatin1String("isn't sandboxed")),
                   "box: an unsandboxed box is refused unless allowed", why);
            Sandbox::Box::unlockForTests(false);
        }
    }
    if (failures == 0)
        std::printf("sandbox: all passed\n");
    return failures == 0 ? 0 : 1;
}
