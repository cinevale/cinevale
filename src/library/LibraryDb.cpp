#include "LibraryDb.h"
#include "AppHome.h"

#include <QSqlQuery>

QSqlDatabase LibraryDb::db()
{
    static const QString name = QStringLiteral("library");
    if (QSqlDatabase::contains(name))
        return QSqlDatabase::database(name);
    QSqlDatabase d = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
    d.setDatabaseName(AppHome::libraryFile());
    if (!AppHome::ensure() || !d.open()) {
        qWarning("library: couldn't open %s", qPrintable(AppHome::libraryFile()));
        return d;
    }
    QFile::setPermissions(AppHome::libraryFile(), QFile::ReadOwner | QFile::WriteOwner);
    QSqlQuery(d).exec(QStringLiteral("PRAGMA foreign_keys = ON"));
    // Writes come from the GUI thread (VOA's states, links): a write-ahead log, synced at checkpoints, makes each a
    // quick append instead of a full sync, and stays crash-safe for the database (audit PERF-11). Its -wal and -shm
    // files sit beside it in the owner-only home.
    QSqlQuery(d).exec(QStringLiteral("PRAGMA journal_mode = WAL"));
    QSqlQuery(d).exec(QStringLiteral("PRAGMA synchronous = NORMAL"));
    return d;
}
