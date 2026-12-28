#pragma once

// Starting Cinevale when the user logs in (build feature "tray", Settings → Tray). The one thing Cinevale writes
// outside its home, because each system looks for login items in its own place: a LaunchAgent on macOS, an autostart
// .desktop file on Linux, the Run key on Windows. The entry starts it with --login, so it can stay in the tray.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QtQml/qqmlregistration.h>

namespace AutostartEntry {

inline const QString kLabel = QStringLiteral("io.github.cinevale.cinevale");

// A LaunchAgent that runs the program once at login.
inline QString plist(const QString &program)
{
    return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                          "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                          "<plist version=\"1.0\">\n<dict>\n"
                          "    <key>Label</key><string>%1</string>\n"
                          "    <key>ProgramArguments</key><array><string>%2</string><string>--login</string></array>\n"
                          "    <key>RunAtLoad</key><true/>\n"
                          "</dict>\n</plist>\n").arg(kLabel, program.toHtmlEscaped());
}

// An XDG autostart entry. Exec's argument is quoted, with ", `, $ and \ escaped, as the Desktop Entry spec asks.
inline QString desktop(const QString &program)
{
    QString quoted;
    for (const QChar c : program) {
        if (c == u'"' || c == u'`' || c == u'$' || c == u'\\')
            quoted += u'\\';
        quoted += c;
    }
    quoted.replace(u'%', QStringLiteral("%%")); // % starts a field code there
    return QStringLiteral("[Desktop Entry]\nType=Application\nName=Cinevale\nExec=\"%1\" --login\nX-GNOME-Autostart-enabled=true\n").arg(quoted);
}

// What to start: this program, or the AppImage it runs from (its own path is a temporary mount).
inline QString program()
{
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    return appImage.isEmpty() ? QCoreApplication::applicationFilePath() : appImage;
}

} // namespace AutostartEntry

class Autostart : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)

public:
    explicit Autostart(QObject *parent = nullptr) : QObject(parent) { carryOver(); }

    bool enabled() const { return exists(false); }

    void setEnabled(bool on)
    {
        if (on == enabled())
            return;
        if (on)
            write();
        else
            remove(false);
        emit changed();
    }

signals:
    void changed();

private:
    // Start at login turned on before the rename: that entry, under the old name, starts the old program and isn't
    // seen here. Ours is written in its place, and the old one (which only the old app wrote) removed once it is. Not
    // by a copy with its own CINEVALE_HOME (a second copy, or a test): that one isn't the app the user starts at login.
    void carryOver()
    {
        if (qEnvironmentVariableIsEmpty("CINEVALE_HOME") && exists(true) && (exists(false) || write()))
            remove(true);
    }

#ifdef Q_OS_WIN
    static QString runKey() { return QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run"); }
    static QString value(bool old) { return old ? QStringLiteral("OpenRave") : QStringLiteral("Cinevale"); }
    bool exists(bool old) const { return QSettings(runKey(), QSettings::NativeFormat).contains(value(old)); }

    bool write()
    {
        QSettings key(runKey(), QSettings::NativeFormat);
        key.setValue(value(false), QStringLiteral("\"%1\" --login").arg(QDir::toNativeSeparators(AutostartEntry::program())));
        key.sync();
        return key.status() == QSettings::NoError;
    }

    void remove(bool old)
    {
        QSettings key(runKey(), QSettings::NativeFormat);
        key.remove(value(old));
    }
#else
    static QString file(bool old)
    {
#ifdef Q_OS_MACOS
        const QString label = old ? QStringLiteral("org.openchief.openrave") : AutostartEntry::kLabel;
        return QDir::homePath() + QStringLiteral("/Library/LaunchAgents/") + label + QStringLiteral(".plist");
#else
        return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
            + (old ? QStringLiteral("/autostart/openrave.desktop") : QStringLiteral("/autostart/cinevale.desktop"));
#endif
    }

    bool exists(bool old) const { return QFileInfo::exists(file(old)); }

    bool write()
    {
        QDir().mkpath(QFileInfo(file(false)).path());
        QSaveFile out(file(false));
#ifdef Q_OS_MACOS
        const QString text = AutostartEntry::plist(AutostartEntry::program());
#else
        const QString text = AutostartEntry::desktop(AutostartEntry::program());
#endif
        if (!out.open(QIODevice::WriteOnly) || out.write(text.toUtf8()) < 0 || !out.commit()) {
            qWarning("could not write %s: %s", qPrintable(file(false)), qPrintable(out.errorString()));
            return false;
        }
        return true;
    }

    void remove(bool old)
    {
        if (QFile f(file(old)); !f.remove() && f.exists())
            qWarning("could not remove %s: %s", qPrintable(file(old)), qPrintable(f.errorString()));
    }
#endif
};
