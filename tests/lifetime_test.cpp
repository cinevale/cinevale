// Lifetime.h: an owner counts as alive exactly while its Tracked member exists, and in debug builds a task that
// checks a destroyed owner stops the app (`lifetime_test dead` runs that in a child and expects it to abort).
#include "Lifetime.h"

#include <QCoreApplication>
#include <QObject>
#include <QProcess>
#include <QThread>
#include <cstdio>
#include <cstring>
#include <memory>

namespace {
int failures = 0;
void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

struct Owner
{
    Lifetime::Tracked tracked{this};
    int value = 1;
};
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
#ifdef QT_NO_DEBUG
    std::printf("SKIP release build: the checks compile away\n");
    return 0;
#else
    if (argc > 1 && std::strcmp(argv[1], "dead-child") == 0) {
        const void *gone;
        {
            Owner o;
            gone = &o;
        }
        Lifetime::check(gone, "Owner"); // qFatal: aborts here
        return 0; // reached only if the check let it through
    }
    if (argc > 1 && std::strcmp(argv[1], "dead") == 0) {
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("dead-child")});
        const bool ended = child.waitForFinished(30000);
        const QByteArray said = child.readAllStandardError() + child.readAllStandardOutput();
        check(ended && (child.exitStatus() == QProcess::CrashExit || child.exitCode() != 0), "a task using a destroyed owner stops the app");
        check(said.contains("lifetime: a task used Owner after it was destroyed"), "and says which class");
        return failures ? 1 : 0;
    }

    const void *address;
    {
        auto owner = std::make_unique<Owner>();
        address = owner.get();
        check(Lifetime::isAlive(address), "alive while it exists");
        Lifetime::check(address, "Owner"); // returns quietly
        // From another thread too: the registry is locked.
        bool seen = false;
        QThread *t = QThread::create([&] { seen = Lifetime::isAlive(address); });
        t->start();
        t->wait();
        delete t;
        check(seen, "seen alive from a worker thread");
    }
    check(!Lifetime::isAlive(address), "gone once destroyed");

    QObject object;
    QPointer<QObject> p(&object);
    check(Lifetime::alive(p), "a QPointer to a live object, on its thread");
    QPointer<QObject> none;
    check(!Lifetime::alive(none), "a null QPointer");

    std::printf("%s\n", failures ? "FAIL" : "PASS: all");
    return failures ? 1 : 0;
#endif
}
