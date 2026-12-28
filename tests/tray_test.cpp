// The login items the tray's "Start at login" writes (Autostart.h): paths with odd characters stay one argument, and
// an entry under the name before the rename is carried over to ours (in a scratch home, never the real one).
#include "Autostart.h"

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

#ifndef Q_OS_WIN
static bool put(const QString &file, const QByteArray &text)
{
    QDir().mkpath(QFileInfo(file).path());
    QFile f(file);
    return f.open(QIODevice::WriteOnly) && f.write(text) == text.size();
}

static QByteArray read(const QString &file)
{
    QFile f(file);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

static void carryOver()
{
#ifdef Q_OS_MACOS
    const QString dir = QDir::homePath() + "/Library/LaunchAgents", old = dir + "/org.openchief.openrave.plist",
                  ours = dir + "/io.github.cinevale.cinevale.plist";
#else
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/autostart",
                  old = dir + "/openrave.desktop", ours = dir + "/cinevale.desktop";
#endif
    expect(put(old, "old"), "carry over: set up");
    {
        Autostart a;
        expect(a.enabled() && !QFileInfo::exists(old), "carry over: only the old entry: ours in its place, the old one gone");
        expect(read(ours).contains("--login") && read(ours).contains(QFile::encodeName(AutostartEntry::program())),
               "carry over: ours starts this program");
    }
    expect(put(old, "old") && put(ours, "mine"), "carry over: both, set up");
    {
        Autostart a;
        expect(!QFileInfo::exists(old) && read(ours) == "mine", "carry over: both: the old one goes, ours is left as it was");
    }
    QFile::remove(ours);
    {
        Autostart a;
        expect(!a.enabled() && !QFileInfo::exists(ours), "carry over: neither: nothing is written");
    }
    expect(put(old, "old"), "carry over: CINEVALE_HOME, set up");
    qputenv("CINEVALE_HOME", QDir::homePath().toUtf8());
    {
        Autostart a;
        expect(!a.enabled() && QFileInfo::exists(old), "carry over: a copy with its own CINEVALE_HOME leaves the old entry alone");
    }
    qunsetenv("CINEVALE_HOME");
    QFile::remove(old);
    expect(put(old, "old"), "carry over: can't write, set up");
    QFile::setPermissions(dir, QFile::ReadOwner | QFile::ExeOwner);
    {
        Autostart a;
        if (!QFileInfo::exists(ours)) // root ignores the permissions
            expect(QFileInfo::exists(old), "carry over: ours can't be written: the old one is kept");
    }
    QFile::setPermissions(dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}
#endif

int main(int argc, char *argv[])
{
    const QString plist = AutostartEntry::plist(QStringLiteral("/Apps/Open & <Rave>.app/Contents/MacOS/cinevale"));
    expect(plist.contains(QStringLiteral("<string>/Apps/Open &amp; &lt;Rave&gt;.app/Contents/MacOS/cinevale</string><string>--login</string>")),
           "plist: the path is escaped, then --login");
    expect(plist.contains(QStringLiteral("<key>RunAtLoad</key><true/>")), "plist: runs at login");

    const QString desktop = AutostartEntry::desktop(QStringLiteral("/opt/my apps/\"open$rave\"\\100%"));
    expect(desktop.contains(QStringLiteral("Exec=\"/opt/my apps/\\\"open\\$rave\\\"\\\\100%%\" --login\n")),
           "desktop: quoted, with \", $, \\ escaped and % doubled");
    expect(desktop.startsWith(QStringLiteral("[Desktop Entry]\nType=Application\n")), "desktop: an application entry");

#ifndef Q_OS_WIN
    QTemporaryDir home;
    qputenv("HOME", home.path().toUtf8());
    qunsetenv("CINEVALE_HOME"); // set, nothing would be carried over (checked below)
    qputenv("XDG_CONFIG_HOME", (home.path() + "/.config").toUtf8());
    QCoreApplication app(argc, argv); // AutostartEntry::program()
    carryOver();
#else
    Q_UNUSED(argc) Q_UNUSED(argv) // the Run key is the real one: not tested here
#endif

    std::printf(failures ? "tray: %d failed\n" : "tray: ok\n", failures);
    return failures ? 1 : 0;
}
