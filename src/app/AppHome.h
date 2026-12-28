#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>

// Where Cinevale keeps everything it saves: ~/.cinevale, or $CINEVALE_HOME when set (~/.openrave until moved: moveOld).
namespace AppHome {

// The folder before the rename, when it couldn't be moved this run (moveOld). Set in main before any other thread starts.
inline QString &oldInUse()
{
    static QString folder;
    return folder;
}

inline QString path()
{
    const QString env = qEnvironmentVariable("CINEVALE_HOME");
    if (!env.isEmpty())
        return QDir(env).absolutePath();
    return oldInUse().isEmpty() ? QDir::homePath() + QStringLiteral("/.cinevale") : oldInUse();
}

// Before the rename the folder was ~/.openrave: moved to ~/.cinevale once, in one rename, so nothing is copied or lost.
// Only when $CINEVALE_HOME isn't set, ~/.cinevale isn't there and ~/.openrave is. If the old app still runs (main then
// leaves it to that copy), or the rename fails, the old folder stays in use (oldInUse) and the move is tried at the next
// start. oldAppRunning() is asked only when there's something to move. Returns why it didn't move, or an empty string.
template <typename Running>
inline QString moveOld(const QString &home, Running oldAppRunning)
{
    if (!qEnvironmentVariableIsEmpty("CINEVALE_HOME"))
        return {};
    const QString from = home + QStringLiteral("/.openrave"), to = home + QStringLiteral("/.cinevale");
    if (QFileInfo(to).exists() || QFileInfo(to).isSymLink() || !QFileInfo(from).isDir())
        return {};
    const bool running = oldAppRunning();
    if (!running && QDir().rename(from, to)) // QDir: QFile::rename doesn't take folders
        return {};
    oldInUse() = from;
    return running ? QStringLiteral("OpenRave is still running on %1, so its window is shown instead; quit it, then start Cinevale "
                                    "again to move that folder to %2").arg(from, to)
                         : QStringLiteral("could not move %1 to %2, so it's used where it is").arg(from, to);
}

// Creates the folder if needed, private to the user: it holds the identity key (NodeKey.h).
// Created with the permissions rather than given them after, because on Windows only creation turns them into an
// owner-only ACL; setPermissions there just toggles read-only. On Unix the chmod also fixes an older, wider folder.
inline bool ensure()
{
    const QString dir = path();
    const auto ownerOnly = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
    if (!QDir(dir).exists()
        && !(QDir().mkpath(QFileInfo(dir).absolutePath()) && QDir().mkdir(dir, ownerOnly)))
        return false;
    return QFile::setPermissions(dir, ownerOnly);
}

inline QString configFile() { return path() + QStringLiteral("/config.ini"); }
inline QString nodeKeyFile() { return path() + QStringLiteral("/node_priv_key.json"); } // identity (NodeKey.h)
inline QString libraryFile() { return path() + QStringLiteral("/library.db"); } // favourites, linked files (LibraryDb.h)
inline QString metadataDir() { return path() + QStringLiteral("/metadata"); } // TMDB responses and artwork

} // namespace AppHome
