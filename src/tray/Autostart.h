#pragma once

// Starting OpenRave when the user logs in (build feature "tray", Settings → Tray). The one thing OpenRave writes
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

inline const QString kLabel = QStringLiteral("org.openchief.openrave");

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
    return QStringLiteral("[Desktop Entry]\nType=Application\nName=OpenRave\nExec=\"%1\" --login\nX-GNOME-Autostart-enabled=true\n").arg(quoted);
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
    using QObject::QObject;

    bool enabled() const
    {
#ifdef Q_OS_WIN
        return QSettings(runKey(), QSettings::NativeFormat).contains(QStringLiteral("OpenRave"));
#else
        return QFileInfo::exists(file());
#endif
    }

    void setEnabled(bool on)
    {
        if (on == enabled())
            return;
#ifdef Q_OS_WIN
        QSettings key(runKey(), QSettings::NativeFormat);
        if (on)
            key.setValue(QStringLiteral("OpenRave"), QStringLiteral("\"%1\" --login").arg(QDir::toNativeSeparators(AutostartEntry::program())));
        else
            key.remove(QStringLiteral("OpenRave"));
#else
        if (!on) {
            QFile::remove(file());
        } else {
            QDir().mkpath(QFileInfo(file()).path());
            QSaveFile out(file());
#ifdef Q_OS_MACOS
            const QString text = AutostartEntry::plist(AutostartEntry::program());
#else
            const QString text = AutostartEntry::desktop(AutostartEntry::program());
#endif
            if (!out.open(QIODevice::WriteOnly) || out.write(text.toUtf8()) < 0 || !out.commit())
                qWarning("could not write %s: %s", qPrintable(file()), qPrintable(out.errorString()));
        }
#endif
        emit changed();
    }

signals:
    void changed();

private:
#ifdef Q_OS_WIN
    static QString runKey() { return QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run"); }
#else
    static QString file()
    {
#ifdef Q_OS_MACOS
        return QDir::homePath() + QStringLiteral("/Library/LaunchAgents/") + AutostartEntry::kLabel + QStringLiteral(".plist");
#else
        return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/autostart/openrave.desktop");
#endif
    }
#endif
};
