// The sandbox (build feature "sandbox"; docs/features.md, Sandbox): the message format a hostile box can't push the app
// past (Wire), the link and its handles (Channel), and, with the real cinevale-media, what an exploit would try from
// inside a locked box (each must fail) and that a box reports itself sandboxed at all. Run with ctest:
//     sandbox_test <path to cinevale-media>
// in a scratch CINEVALE_HOME (made here). The escapes need a helper built with hooks (CINEVALE_SANDBOX_TESTS).
#include "Box.h"
#include "Channel.h"
#include "MediaJobs.h"
#include "RecordingTrim.h"
#include "Wire.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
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
    const std::string body = f.substr(4); // a receiver gets the frame without its length
    Wire::Reader r(body);
    const uint32_t v = r.u32();
    const uint8_t b = r.u8();
    const std::string s = r.str();
    const double d = r.f64();
    expect(r.type() == Wire::Hello && v == 7 && b == 1 && s == "hi" && d == 2.5 && r.done(), "wire: round trip");

    const std::string shortBody = f.substr(4, f.size() - 6);
    Wire::Reader cut(shortBody);
    (void)cut.u32(), (void)cut.u8(), (void)cut.str(), (void)cut.f64();
    expect(!cut.ok() && !cut.done(), "wire: a frame cut short doesn't read");

    const std::string longer = f.substr(4) + "x";
    Wire::Reader leftover(longer);
    (void)leftover.u32(), (void)leftover.u8(), (void)leftover.str(), (void)leftover.f64();
    expect(leftover.ok() && !leftover.done(), "wire: bytes left over make it not done");

    // A length that claims more than there is, or more than a string may hold.
    const std::string lie = Wire::Writer(Wire::Done).u32(0xFFFFFFF0u).frame().substr(4);
    Wire::Reader liar(lie);
    expect(liar.str().empty() && !liar.ok(), "wire: a length past the end is refused");
    const std::string big(Wire::MaxText + 10, 'a');
    const std::string bigBody = Wire::Writer(Wire::Done).bytes(big.data(), big.size()).frame().substr(4);
    Wire::Reader capped(bigBody);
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
    Sandbox::Channel a(pair.ours), b(pair.theirs, Sandbox::Channel::Accept::Handles); // b: as the box's end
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

    // The app's end takes no handles at all: a real one sent to it is refused (and closed), and so is a frame that only
    // claims one, before anything in it is read.
    Sandbox::Pair p4;
    Sandbox::makePair(&p4);
    Sandbox::Channel appEnd(p4.ours), boxEnd(p4.theirs, Sandbox::Channel::Accept::Handles);
    const int fd2 = open("/dev/null", O_RDONLY | O_CLOEXEC);
    expect(boxEnd.send(Wire::Writer(Wire::Done).str("").frame(), {fd2}), "channel: a box sends a handle back");
    close(fd2);
    expect(appEnd.receive(&frame, nullptr, 1000) == Sandbox::Channel::Broken, "channel: the app's end refuses a handle from the box");
    Sandbox::Pair p5;
    Sandbox::makePair(&p5);
    Sandbox::Channel appEnd5(p5.ours);
    const unsigned char claim[7] = {2, 0, 0, 0, 1, 21, 0}; // length 2, one handle claimed, type Done
    expect(write(int(p5.theirs), claim, 7) == 7, "channel: wrote a claim");
    expect(appEnd5.receive(&frame, nullptr, 1000) == Sandbox::Channel::Broken, "channel: the app's end refuses a claimed handle");
    close(int(p5.theirs));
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
    // (Unlocked, it also allows the unsandboxed boxes the run needs: the opt-out.)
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

// A box that crashes, and one stuck in a loop (alive, busy, never done): each ends with a message, never a hang.
static void testFailures()
{
    for (const char *what : {"crash", "spin"}) {
        Sandbox::Box box;
        QString error;
        expect(box.start(Sandbox::Policy::Job, false, &error), "failures: a box", error);
        const long long t0 = Sandbox::nowMs();
        expect(box.channel().send(Wire::Writer(Wire::Escape).str(what).str("").frame()), "failures: asked");
        std::string frame;
        error.clear();
        const bool answered = box.next(&frame, &error);
        const long long took = Sandbox::nowMs() - t0;
        if (QByteArray(what) == "crash")
            expect(!answered && error.contains(QLatin1String("stopped the player")) && took < 5000, "failures: a crash is noticed at once",
                   error + QStringLiteral(" after %1 ms").arg(took));
        else
            expect(!answered && error.contains(QLatin1String("progress")) && took >= Sandbox::Box::StuckMs && took < Sandbox::Box::StuckMs + 5000,
                   "failures: a box stuck in a loop is killed once it stops making progress", error + QStringLiteral(" after %1 ms").arg(took));
    }
}

// The jobs end to end, each in a real box, on a film ffmpeg makes here (skipped, and said, without ffmpeg).
static void testJobs(const QString &dir)
{
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
        std::printf("skipped the jobs: no ffmpeg to make a film\n");
        return;
    }
    const QString film = dir + QStringLiteral("/film.mkv"), srt = dir + QStringLiteral("/film.srt");
    QFile sub(srt);
    expect(sub.open(QIODevice::WriteOnly) && sub.write("1\n00:00:01,000 --> 00:00:02,000\n<i>Hello</i> there\n\n") > 0, "jobs: an srt");
    sub.close();
    expect(QProcess::execute(ffmpeg, {"-loglevel", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=25", "-f", "lavfi",
                                      "-i", "sine", "-t", "6", "-c:v", "mpeg2video", "-c:a", "ac3", film}) == 0, "jobs: ffmpeg made a film");
    QString error;
#ifdef CINEVALE_CAST
    const auto probe = MediaJobs::probe(film, &error);
    expect(probe && probe->video && probe->video->codec == QLatin1String("mpeg2video") && probe->audio.size() == 1
               && probe->audio[0].codec == QLatin1String("ac3") && probe->duration > 5, "jobs: probe in a box", error);
    error.clear();
    const QByteArray vtt = MediaJobs::webvtt(srt, -1, 0, &error);
    expect(vtt.startsWith("WEBVTT") && vtt.contains("Hello there") && !vtt.contains("<i>"), "jobs: subtitles in a box", error + QString::fromUtf8(vtt));
    CastFormats::Plan plan;
    plan.mode = CastFormats::Plan::Convert;
    plan.convertVideo = plan.convertAudio = true;
    plan.audio = 1;
    QByteArray made;
    error = MediaJobs::convert(film, plan, 0, 1080, [&made](const char *data, qsizetype size) { made.append(data, size); return true; });
    expect(error.isEmpty() && made.size() > 10000 && made.mid(4, 4) == "ftyp", "jobs: conversion in a box (fragmented MP4)",
           error + QStringLiteral(" (%1 bytes)").arg(made.size()));
    error.clear();
    const auto none = MediaJobs::probe(srt + QStringLiteral(".missing"), &error);
    expect(!none && !error.isEmpty(), "jobs: a missing file says so", error);
    // Not a film at all: the box finds nothing and says so, and the app carries on.
    error.clear();
    QFile junk(dir + QStringLiteral("/junk.mkv"));
    expect(junk.open(QIODevice::WriteOnly) && junk.write(QByteArray(100000, '\x1a')) > 0, "jobs: junk");
    junk.close();
    const auto nothing = MediaJobs::probe(junk.fileName(), &error);
    expect(!nothing, "jobs: junk isn't a film", error);
#endif
    // A recording cut to its first keyframe: the copy replaces it only once complete; nothing is left beside it.
    error.clear();
    const QString rec = dir + QStringLiteral("/rec.mkv");
    expect(QProcess::execute(ffmpeg, {"-loglevel", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=25", "-t", "6",
                                      "-c:v", "libx264", "-g", "50", rec}) == 0, "jobs: ffmpeg made a recording");
    const qint64 before = QFileInfo(rec).size();
    const double length = MediaJobs::trim(rec, 1, 4, -1, &error);
    expect(length > 1 && length < 4 && QFileInfo(rec).size() < before, "jobs: a recording cut in a box", error + QStringLiteral(" %1").arg(length));
    expect(QDir(dir).entryList({QStringLiteral("*.part")}, QDir::Files).isEmpty(), "jobs: no copy left beside it");

    // Cuts left over from a crash, in Cinevale's recordings folder: swept by the next cut; nothing else there is touched.
    const QString recordings = dir + QStringLiteral("/recordings");
    QDir().mkpath(recordings);
    const QString rec2 = recordings + QStringLiteral("/show.mkv");
    expect(QFile::copy(rec, rec2), "jobs: a recording in the recordings folder");
    const QString leftover = rec2 + QStringLiteral(".cut-0123456789abcdef.part");
    for (const QString &name : {leftover, recordings + QStringLiteral("/keep.part"), recordings + QStringLiteral("/show.mkv.cut-zz.part")}) {
        QFile f(name);
        expect(f.open(QIODevice::WriteOnly) && f.write("x") == 1, "jobs: a file beside it");
    }
    error.clear();
    (void)MediaJobs::trim(rec2, 1, 4, -1, &error);
    expect(!QFile::exists(leftover), "jobs: a cut left over from before is swept");
    expect(QFile::exists(recordings + QStringLiteral("/keep.part")) && QFile::exists(recordings + QStringLiteral("/show.mkv.cut-zz.part")),
           "jobs: files that aren't such a leftover are kept");
}

// A box that lies about a cut (as a broken-into one might): a "copy" bigger than the recording never replaces it.
static void testLyingTrim(const QString &dir)
{
    const QString rec = dir + QStringLiteral("/lie.mkv");
    QFile f(rec);
    expect(f.open(QIODevice::WriteOnly) && f.write(QByteArray(200000, 'r')) == 200000, "lie: a recording");
    f.close();
    Sandbox::Box::testArgs({QStringLiteral("--lie")});
    QString error;
    const double length = MediaJobs::trim(rec, 1, 4, -1, &error);
    Sandbox::Box::testArgs({});
    QFile back(rec);
    expect(back.open(QIODevice::ReadOnly) && back.readAll() == QByteArray(200000, 'r'), "lie: the recording is untouched");
    expect(length == 0 && !error.isEmpty(), "lie: the cut is refused, and says so", error + QStringLiteral(" %1").arg(length));
    expect(QDir(dir).entryList({QStringLiteral("lie.mkv.cut-*.part")}, QDir::Files).isEmpty(), "lie: its copy isn't left behind");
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
        testJobs(home.path());
        if (argc > 2 && QByteArray(argv[2]) == "escapes") {
            testLyingTrim(home.path());
            testFailures();
            testEscapes(home.path());
            // The checks themselves: in an unlocked box (allowed for this) each escape must get through.
            Sandbox::Box::testArgs({QStringLiteral("--no-lockdown")});
            testEscapes(home.path(), true);
            Sandbox::Box::testArgs({});
            QFile::remove(home.path() + QStringLiteral("/config.ini"));
            // Not sandboxed and not allowed: refused, with why.
            Sandbox::Box::testArgs({QStringLiteral("--no-lockdown")});
            Sandbox::Box refused;
            QString why;
            expect(!refused.start(Sandbox::Policy::Job, false, &why) && why.contains(QLatin1String("isn't sandboxed")),
                   "box: an unsandboxed box is refused unless allowed", why);
            Sandbox::Box::testArgs({});
        }
    }
    if (failures == 0)
        std::printf("sandbox: all passed\n");
    return failures == 0 ? 0 : 1;
}
