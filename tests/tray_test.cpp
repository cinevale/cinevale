// The login items the tray's "Start at login" writes (Autostart.h): paths with odd characters stay one argument.
#include "Autostart.h"

#include <cstdio>

static int failures = 0;

static void expect(bool ok, const char *what)
{
    if (ok)
        return;
    ++failures;
    std::printf("FAIL %s\n", what);
}

int main()
{
    const QString plist = AutostartEntry::plist(QStringLiteral("/Apps/Open & <Rave>.app/Contents/MacOS/openrave"));
    expect(plist.contains(QStringLiteral("<string>/Apps/Open &amp; &lt;Rave&gt;.app/Contents/MacOS/openrave</string><string>--login</string>")),
           "plist: the path is escaped, then --login");
    expect(plist.contains(QStringLiteral("<key>RunAtLoad</key><true/>")), "plist: runs at login");

    const QString desktop = AutostartEntry::desktop(QStringLiteral("/opt/my apps/\"open$rave\"\\100%"));
    expect(desktop.contains(QStringLiteral("Exec=\"/opt/my apps/\\\"open\\$rave\\\"\\\\100%%\" --login\n")),
           "desktop: quoted, with \", $, \\ escaped and % doubled");
    expect(desktop.startsWith(QStringLiteral("[Desktop Entry]\nType=Application\n")), "desktop: an application entry");

    std::printf(failures ? "tray: %d failed\n" : "tray: ok\n", failures);
    return failures ? 1 : 0;
}
