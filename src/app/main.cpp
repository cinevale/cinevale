#include "AppHome.h"
#include "CacheTrim.h"
#include "Features.h"
#ifdef OPENRAVE_LIBRARY
#include "ArtworkProvider.h"
#endif
#ifdef OPENRAVE_HOOKS
#include "DevHooks.h"
#endif
#ifdef OPENRAVE_VOA
#include "Indexers.h"
#endif

#if defined(OPENRAVE_DOWNLOADS) || defined(OPENRAVE_TRAY)
#include <QCryptographicHash>
#include <QLocalServer>
#include <QLocalSocket>
#endif
#include <QDirIterator>
#include <QFile>
#include <QThreadPool>
#include <QFontDatabase>
#include <QGuiApplication>
#ifdef OPENRAVE_TRAY
#include <QApplication>
#include <QSettings>
#endif
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSurfaceFormat>
#include <clocale>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

#if defined(OPENRAVE_DOWNLOADS) || defined(OPENRAVE_TRAY)
// A real quit (Ctrl+Q, the tray's or the Dock's Quit, logging out), not the window's button, which only hides it:
// Main.qml may ask first (a TV playing from us), even with the window hidden, which gets no close event then.
struct QuitWatch : QObject {
    QObject *root = nullptr;
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched != qApp || event->type() != QEvent::Quit || !root)
            return false;
        QVariant go = true;
        QMetaObject::invokeMethod(root, "confirmQuit", Q_RETURN_ARG(QVariant, go));
        if (go.toBool())
            return false;
        event->ignore(); // the quit is called off
        return true;
    }
};
#endif

int main(int argc, char *argv[])
{
    // libmpv renders through OpenGL (MpvPlayer), so the scene graph must use it too, not Metal/D3D/Vulkan.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
#ifdef Q_OS_MACOS
    QSurfaceFormat format; // macOS only gives a modern GL as a 3.2+ core profile; the default is legacy 2.1
    format.setVersion(4, 1);
    format.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(format);
#endif
#ifdef OPENRAVE_TRAY
    QApplication app(argc, argv); // the tray's menu on Linux is a Qt Widgets one
#else
    QGuiApplication app(argc, argv);
#endif
    std::setlocale(LC_NUMERIC, "C"); // libmpv refuses to start otherwise (it parses numbers itself)
    app.setApplicationName("OpenRave");
    app.setWindowIcon(QIcon(QStringLiteral(":/src/assets/app-icon/app-icon.svg"))); // title bars and taskbars; macOS uses the bundle's .icns

    // The bundled UI font (Theme.fontFamily); without it Qt falls back to the system font.
    for (QDirIterator it(QStringLiteral(":/src/assets/fonts"), {QStringLiteral("*.ttf")}); it.hasNext();) {
        if (QFontDatabase::addApplicationFont(it.next()) < 0)
            qWarning("could not load font %s", qPrintable(it.filePath()));
    }

    // Everything we save lives in ~/.openrave (or $OPENRAVE_HOME): settings, favourites, caches.
    if (!AppHome::ensure())
        qWarning("could not create %s; settings won't be saved", qPrintable(AppHome::path()));
    QThreadPool trims; // its own, never the global pool (AGENTS.md section 7); waited for when main returns
    trims.start([home = AppHome::path()] { CacheTrim::run(home); }); // old cache files go

#if defined(OPENRAVE_DOWNLOADS) || defined(OPENRAVE_TRAY)
    // Closing the window leaves downloads and VOA running, so starting OpenRave again shows that copy's window
    // instead of running a second one on the same torrents and library. One per data folder.
    QString onlyCopy = QStringLiteral("openrave-") + QString::fromLatin1(QCryptographicHash::hash(AppHome::path().toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
#ifdef Q_OS_UNIX
    // In the owner-only home, not the shared temp folder, where another user could take the name first and keep
    // OpenRave from starting (audit SEC-9). A socket's path has a length limit: a home too deep for it keeps the name.
    if (const QString inHome = AppHome::path() + QStringLiteral("/instance.sock"); QFile::encodeName(inHome).size() < 100)
        onlyCopy = inHome;
#endif
    {
        QLocalSocket running;
        running.connectToServer(onlyCopy);
        if (running.waitForConnected(1000))
            return 0; // the running copy shows its window when we connect
    }
    QLocalServer showServer;
    showServer.setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(onlyCopy); // left behind by a copy that crashed
    if (!showServer.listen(onlyCopy))
        qWarning("could not listen as %s: %s", qPrintable(onlyCopy), qPrintable(showServer.errorString()));
    QuitWatch quitWatch;
    app.installEventFilter(&quitWatch);
#endif

    QQmlApplicationEngine engine;
#ifdef OPENRAVE_LIBRARY
    engine.addImageProvider(QStringLiteral("art"), new ArtworkProvider); // TMDB artwork and IPTV logos, cached on disk; the engine owns it
#endif
    QVariantMap initial{{QStringLiteral("configFile"), QUrl::fromLocalFile(AppHome::configFile())}};
#ifdef OPENRAVE_TRAY
    // Started at login (Autostart.h) with Settings → Tray's "stay in the tray": no window until it's asked for.
    if (app.arguments().contains(QStringLiteral("--login"))
        && QSettings(AppHome::configFile(), QSettings::IniFormat).value(QStringLiteral("trayStartHidden")).toBool())
        initial.insert(QStringLiteral("visibility"), int(QWindow::Hidden)); // Main.qml starts maximized otherwise
#endif
    engine.setInitialProperties(initial);
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed,
                     &app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("OpenRave", "Main");
#ifdef OPENRAVE_VOA
    // Made now, not when its page first opens: VOA's RSS checks and imports run from the start, whatever is on screen.
    engine.singletonInstance<Indexers *>("OpenRave", "Indexers");
#endif

    // No working OpenGL (some VMs and remote desktops; Windows falls back to Qt's software OpenGL when it ships
    // opengl32sw.dll): the window can't draw anything, so say why instead of showing a blank window or nothing.
    if (auto *window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(engine.rootObjects().first())) {
        QObject::connect(window, &QQuickWindow::sceneGraphError, &app, [](QQuickWindow::SceneGraphError, const QString &why) {
            const QString text = QStringLiteral("OpenRave needs OpenGL to show its window and video, and it couldn't start:\n\n") + why;
            qCritical("%s", qPrintable(text));
#ifdef Q_OS_WIN
            MessageBoxW(nullptr, reinterpret_cast<const wchar_t *>(text.utf16()), L"OpenRave", MB_ICONERROR);
#endif
            QCoreApplication::exit(1);
        });
    }

#if defined(OPENRAVE_DOWNLOADS) || defined(OPENRAVE_TRAY)
    if (QObject *root = engine.rootObjects().value(0)) {
        quitWatch.root = root;
        QObject::connect(&showServer, &QLocalServer::newConnection, root, [&showServer, root] {
            while (QLocalSocket *other = showServer.nextPendingConnection())
                other->deleteLater();
            QMetaObject::invokeMethod(root, "showAgain");
        });
    }
#endif

#ifdef OPENRAVE_HOOKS
    DevHooks::run(engine); // opt-in builds only: screenshots and scripted watch parties (DevHooks.h)
#endif

    return app.exec();
}
