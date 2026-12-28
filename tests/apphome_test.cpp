// The one-time move of the data folder from ~/.openrave (the name before the rename) to ~/.cinevale (AppHome::moveOld),
// in a scratch home: it moves only when there's nothing in the way, and keeps the old folder when it can't.
#include "AppHome.h"

#include <QTemporaryDir>
#include <cstdio>

static int failures = 0;

static void expect(bool ok, const char *what)
{
    if (ok)
        return;
    ++failures;
    std::printf("FAIL %s\n", what);
}

static bool put(const QString &file)
{
    QDir().mkpath(QFileInfo(file).path());
    QFile f(file);
    return f.open(QIODevice::WriteOnly) && f.write("x") == 1;
}

int main()
{
    qunsetenv("CINEVALE_HOME");
    const auto notRunning = [] { return false; };

    {
        QTemporaryDir home;
        expect(put(home.path() + "/.openrave/library.db"), "only old: set up");
        const QString why = AppHome::moveOld(home.path(), notRunning);
        expect(why.isEmpty() && AppHome::oldInUse().isEmpty(), "only old: moved, with nothing to say");
        expect(QFileInfo::exists(home.path() + "/.cinevale/library.db"), "only old: its files are in ~/.cinevale");
        expect(!QFileInfo::exists(home.path() + "/.openrave"), "only old: ~/.openrave is gone");
    }
    {
        QTemporaryDir home;
        expect(put(home.path() + "/.openrave/old") && put(home.path() + "/.cinevale/new"), "both: set up");
        bool asked = false;
        const QString why = AppHome::moveOld(home.path(), [&asked] { asked = true; return false; });
        expect(why.isEmpty() && !asked, "both: nothing to move, the old app isn't even looked for");
        expect(QFileInfo::exists(home.path() + "/.openrave/old") && QFileInfo::exists(home.path() + "/.cinevale/new")
                   && !QFileInfo::exists(home.path() + "/.cinevale/old"),
               "both: each stays as it was");
    }
    {
        QTemporaryDir home;
        expect(put(home.path() + "/.openrave/old"), "CINEVALE_HOME: set up");
        qputenv("CINEVALE_HOME", (home.path() + "/elsewhere").toUtf8());
        AppHome::moveOld(home.path(), notRunning);
        qunsetenv("CINEVALE_HOME");
        expect(QFileInfo::exists(home.path() + "/.openrave/old") && !QFileInfo::exists(home.path() + "/.cinevale"),
               "CINEVALE_HOME set: nothing moves");
    }
    {
        QTemporaryDir home;
        expect(put(home.path() + "/.openrave/old"), "running: set up");
        const QString why = AppHome::moveOld(home.path(), [] { return true; });
        expect(!why.isEmpty() && QFileInfo::exists(home.path() + "/.openrave/old") && !QFileInfo::exists(home.path() + "/.cinevale"),
               "old app running: nothing moves, and it says why");
        expect(AppHome::path() == home.path() + "/.openrave", "old app running: this run uses the old folder");
        AppHome::oldInUse().clear();
    }
    {
        QTemporaryDir home;
        expect(put(home.path() + "/.openrave/old") && QFile::link(home.path() + "/nowhere", home.path() + "/.cinevale"),
               "dangling link: set up");
        AppHome::moveOld(home.path(), notRunning);
        expect(QFileInfo::exists(home.path() + "/.openrave/old"), "a dangling link at ~/.cinevale: nothing moves");
        AppHome::oldInUse().clear();
    }
#ifdef Q_OS_UNIX
    {
        QTemporaryDir home;
        expect(put(home.path() + "/.openrave/old"), "can't rename: set up");
        const auto all = QFile::permissions(home.path());
        QFile::setPermissions(home.path(), QFile::ReadOwner | QFile::ExeOwner); // no new names in it
        const QString why = AppHome::moveOld(home.path(), notRunning);
        const QString inUse = AppHome::oldInUse();
        QFile::setPermissions(home.path(), all);
        AppHome::oldInUse().clear();
        // Root ignores the permissions, so the rename works there: nothing to check then.
        if (QFileInfo::exists(home.path() + "/.openrave/old")) {
            expect(!why.isEmpty() && inUse == home.path() + "/.openrave", "can't rename: says so, and uses the old folder");
            expect(!QFileInfo::exists(home.path() + "/.cinevale"), "can't rename: nothing half-made");
        }
    }
#endif

    std::printf(failures ? "apphome: %d failed\n" : "apphome: ok\n", failures);
    return failures ? 1 : 0;
}
