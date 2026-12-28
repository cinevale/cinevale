#include "Sharing.h"
#include "Downloads.h"
#include "DownloadsData.h"
#include "LibraryDb.h"
#include "MediaLinks.h"
#include "MediaLinksData.h"
#include "ShareData.h"

#include <QClipboard>
#include <QDateTime>
#include <QDirIterator>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlEngine>
#include <QSqlQuery>
#include <QUrl>

namespace {

constexpr int MaxFiles = 5000; // a download's files looked through for the shared one: a season pack, not a disk

QSqlDatabase db()
{
    QSqlDatabase d = LibraryDb::db();
    static bool made = false;
    if (!made && d.isOpen()) // offers taken without VOA, until their file is linked (a crash keeps them for the next start)
        made = QSqlQuery(d).exec(QStringLiteral("CREATE TABLE IF NOT EXISTS shared_downloads (info TEXT PRIMARY KEY,"
                                                " offer TEXT NOT NULL, added INTEGER NOT NULL)"));
    return d;
}

QString titleOf(const QVariantMap &offer)
{
    const QString t = offer.value("title").toString();
    return t.isEmpty() ? offer.value("name").toString() : t;
}

// The file in a finished download (a file, or a folder of them) with this size and fingerprint, or "". On a worker.
QString findFile(const QString &path, qint64 size, const QString &hash)
{
    const QFileInfo top(path);
    if (top.isFile())
        return top.size() == size && MediaLinksData::fileHash(path) == hash ? top.absoluteFilePath() : QString();
    QDirIterator it(path, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    for (int n = 0; it.hasNext() && n < MaxFiles; ++n) {
        const QString file = it.next();
        if (it.fileInfo().size() == size && MediaLinksData::fileHash(file) == hash) // the size first: no reading for most
            return file;
    }
    return {};
}

} // namespace

Sharing::Sharing(QObject *parent) : QObject(parent)
{
    // The engine owns us (a QML singleton), but only once we're made: Downloads is looked up after that.
    QMetaObject::invokeMethod(this, &Sharing::load, Qt::QueuedConnection);
}

Sharing::~Sharing()
{
    m_pool.waitForDone(); // a worker reading a download's files: its answer is dropped with us
}

Downloads *Sharing::downloads()
{
    QQmlEngine *engine = qmlEngine(this);
    auto *d = engine ? engine->singletonInstance<Downloads *>("Cinevale", "Downloads") : nullptr;
    if (d && !m_connected) {
        connect(d, &Downloads::changed, this, &Sharing::check);
        m_connected = true;
    }
    return d;
}

void Sharing::load()
{
    QSqlQuery q(db());
    if (!q.exec(QStringLiteral("SELECT info, offer FROM shared_downloads")))
        return;
    while (q.next()) {
        const QVariantMap offer = ShareData::clean(QJsonDocument::fromJson(q.value(1).toByteArray()).object());
        if (!offer.isEmpty())
            m_pending.insert(q.value(0).toString(), offer);
    }
    if (!m_pending.isEmpty())
        downloads(); // to hear when they finish
    check();
}

QVariantMap Sharing::offerFor(const QString &kind, int tmdbId, int season, int episode)
{
    if (!MediaLinksData::validKind(kind) || !MediaLinksData::validId(tmdbId))
        return {};
    const bool movie = kind == QLatin1String("movie");
    struct File { QString path, hash; qint64 size; int season, episode; };
    QList<File> files; // this title's (an episode's) linked files, newest first
    QSqlQuery q(LibraryDb::db());
    q.prepare(movie ? QStringLiteral("SELECT path, hash, size, season, episode FROM files WHERE media_type = ? AND tmdb_id = ?"
                                     " ORDER BY added DESC")
                    : QStringLiteral("SELECT path, hash, size, season, episode FROM files WHERE media_type = ? AND tmdb_id = ?"
                                     " AND season = ? AND episode = ? ORDER BY added DESC"));
    q.addBindValue(kind);
    q.addBindValue(tmdbId);
    if (!movie) {
        q.addBindValue(season);
        q.addBindValue(episode);
    }
    if (!q.exec())
        return {};
    while (q.next())
        files.append({q.value(0).toString(), q.value(1).toString(), q.value(2).toLongLong(), movie ? -1 : season, movie ? -1 : episode});
    if (files.isEmpty())
        return {};

    // Which torrent each of them came from: a VOA grab that imported it, or a torrent in Downloads that holds it.
    QHash<QString, std::pair<QString, QString>> torrentOf; // path -> (torrent ID, its name)
#ifdef CINEVALE_VOA
    QSet<QString> paths;
    for (const File &f : std::as_const(files))
        paths.insert(f.path);
    QSqlQuery g(LibraryDb::db());
    if (g.exec(QStringLiteral("SELECT ids, grab, files FROM voa_grabs WHERE state = 'imported'"))) { // one pass, then in memory
        while (g.next()) {
            const QStringList ids = g.value(0).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
            const QString id = ids.isEmpty() ? QString() : ids.first();
            if (!DownloadsData::isTorrentId(id))
                continue;
            const QString release = QJsonDocument::fromJson(g.value(1).toByteArray()).object().value("release").toString();
            for (const QString &p : g.value(2).toString().split(QLatin1Char('\n'), Qt::SkipEmptyParts))
                if (paths.contains(p))
                    torrentOf.insert(p, {id, release});
        }
    }
#endif
    if (Downloads *d = downloads()) {
        for (const QVariant &v : d->items()) {
            const QVariantMap t = v.toMap();
            const QString id = t.value("id").toString(), path = t.value("path").toString();
            if (!DownloadsData::isTorrentId(id) || path.isEmpty())
                continue;
            for (const File &f : std::as_const(files))
                if (!torrentOf.contains(f.path) && (f.path == path || f.path.startsWith(path + QLatin1Char('/'))))
                    torrentOf.insert(f.path, {id, t.value("name").toString()});
        }
    }
    for (const File &f : std::as_const(files)) {
        const auto it = torrentOf.constFind(f.path);
        if (it == torrentOf.cend() || !QFileInfo(f.path).isFile())
            continue;
        const QString name = it->second.isEmpty() ? QFileInfo(f.path).fileName() : it->second;
        return {{"kind", kind}, {"id", tmdbId}, {"season", f.season}, {"episode", f.episode}, {"hash", f.hash},
                {"info", it->first}, {"name", name}, {"size", f.size}};
    }
    return {};
}

bool Sharing::have(const QString &hash) const
{
    if (!ShareData::hex40(hash))
        return false;
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("SELECT 1 FROM files WHERE hash = ? LIMIT 1"));
    q.addBindValue(hash);
    return q.exec() && q.next();
}

QString Sharing::copyMagnet(const QVariantMap &offer) const
{
    const QString magnet = DownloadsData::magnetFor(offer.value("info").toString(), offer.value("name").toString());
    if (magnet.isEmpty())
        return tr("This title's torrent isn't known.");
    QClipboard *clipboard = QGuiApplication::clipboard();
    if (!clipboard)
        return tr("The clipboard can't be used here.");
    clipboard->setText(magnet);
    return {};
}

QString Sharing::download(const QVariantMap &raw)
{
    const QVariantMap offer = ShareData::clean(QJsonObject::fromVariantMap(raw));
    if (offer.isEmpty())
        return tr("This offer can't be added.");
    Downloads *d = downloads();
    if (!d)
        return tr("Downloads isn't there.");
    const QString info = offer.value("info").toString();
    const QString why = d->add(DownloadsData::magnetFor(info, offer.value("name").toString()));
    if (!why.isEmpty())
        return why;
    QSqlQuery q(db()); // remembered first: a restart before the download finishes still links it
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO shared_downloads (info, offer, added) VALUES (?, ?, ?)"));
    q.addBindValue(info);
    q.addBindValue(QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(offer)).toJson(QJsonDocument::Compact)));
    q.addBindValue(QDateTime::currentMSecsSinceEpoch());
    if (!q.exec())
        return tr("It's downloading, but couldn't be remembered, so it won't be linked to the title by itself.");
    m_pending.insert(info, offer);
    check();
    return {};
}

void Sharing::check()
{
    if (m_pending.isEmpty())
        return; // nothing waited for: the once-a-second tick costs nothing
    Downloads *d = downloads();
    if (!d)
        return;
    for (const QVariant &v : d->items()) {
        const QVariantMap t = v.toMap();
        const QString info = t.value("id").toString();
        const auto it = m_pending.constFind(info);
        if (it == m_pending.cend() || m_looking.contains(info) || t.value("progress").toDouble() < 1.0)
            continue;
        m_looking.insert(info);
        m_pool.start([this, info, path = t.value("path").toString(), size = it->value("size").toLongLong(),
                      hash = it->value("hash").toString()] {
            Lifetime::check(this, "Sharing");
            const QString file = findFile(path, size, hash);
            QMetaObject::invokeMethod(this, [this, info, file] { found(info, file); }, Qt::QueuedConnection);
        });
    }
}

void Sharing::found(const QString &info, const QString &path)
{
    m_looking.remove(info);
    const auto it = m_pending.constFind(info);
    if (it == m_pending.cend())
        return;
    const QVariantMap offer = *it;
    if (path.isEmpty()) {
        forget(info); // finished without the file shared (a different release under the same torrent?): nothing to wait for
        emit linked(titleOf(offer), tr("The download finished, but the shared file wasn't in it."));
        return;
    }
    QQmlEngine *engine = qmlEngine(this);
    auto *links = engine ? engine->singletonInstance<MediaLinks *>("Cinevale", "MediaLinks") : nullptr;
    if (!links)
        return; // tried again at the next change
    const QString kind = offer.value("kind").toString();
    const QVariantMap info2{{kind == QLatin1String("movie") ? "title" : "name", titleOf(offer)}};
    const QString why = links->link(kind, int(offer.value("id").toLongLong()), QUrl::fromLocalFile(path), info2,
                                    offer.value("season").toInt(), offer.value("episode").toInt());
    forget(info); // either way: a link that failed is said once, not again every second (the download stays)
    emit linked(titleOf(offer), why);
}

void Sharing::forget(const QString &info)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("DELETE FROM shared_downloads WHERE info = ?"));
    q.addBindValue(info);
    if (!q.exec())
        qWarning("sharing: couldn't forget a linked download");
    m_pending.remove(info);
}
