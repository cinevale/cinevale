// What VOA's page shows: a title's files and history, the Wanted list (missing, or below the cutoff) and the Calendar
// (what airs or comes out soon), and Search all missing. Part of Indexers, split out to keep each file to one job.
#include "Indexers.h"
#include "Lifetime.h"

#include "LibraryDb.h"
#include "MediaLinks.h"
#include "ReleaseParser.h"
#include "VoaImport.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>
#include <QQmlEngine>
#include <QSet>
#include <QSqlQuery>

namespace {
constexpr int SearchAllGapMs = 20 * 1000;
} // namespace

QVariantList Indexers::filesOf(const QString &kind, const QString &id) const
{
    QVariantList out;
    auto *media = qmlEngine(this) ? qmlEngine(this)->singletonInstance<MediaLinks *>("Cinevale", "MediaLinks") : nullptr;
    if (!media)
        return out;
    const QHash<QString, std::pair<QString, int>> imported = importedQualities();
    for (const QVariant &v : media->files(kind, id.toInt())) {
        QVariantMap f = v.toMap();
        const QString path = f.value("path").toString();
        QString quality = imported.value(VoaImport::same(path)).first; // what VOA recorded, else read from the name
        if (quality.isEmpty())
            quality = ReleaseParser::qualityName(ReleaseParser::parse(QFileInfo(path).fileName()));
        f.insert(QStringLiteral("quality"), quality.isEmpty() ? QStringLiteral("Unknown") : quality);
        out.append(f);
    }
    return out;
}

QVariantList Indexers::historyOf(const QString &kind, const QString &id) const
{
    QVariantList out;
    QSet<QString> blocked; // failed releases kept from being grabbed again
    QSqlQuery q(LibraryDb::db());
    if (q.exec(QStringLiteral("SELECT title FROM voa_blocklist")))
        while (q.next())
            blocked.insert(q.value(0).toString());
    // Read and filtered here rather than by SQLite's JSON functions, which older systems' SQLite lacks; a title page is
    // opened by hand, and failed grabs are pruned to 200.
    if (!q.exec(QStringLiteral("SELECT grab, state, message, added FROM voa_grabs ORDER BY added DESC")))
        return out;
    while (q.next()) {
        const QVariantMap g = QJsonDocument::fromJson(q.value(0).toByteArray()).object().toVariantMap();
        if (g.value("kind").toString() != kind || g.value("tmdbId").toString() != id)
            continue;
        const QString release = g.value("release").toString();
        out.append(QVariantMap{{"release", release}, {"state", q.value(1)}, {"message", q.value(2)}, {"added", q.value(3).toLongLong()},
                               {"season", g.value("season").toInt()}, {"episode", g.value("episode").toInt()},
                               {"quality", g.value("quality")}, {"protocol", g.value("protocol")}, {"blocked", blocked.contains(release)}});
    }
    return out;
}

void Indexers::unblock(const QString &release)
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("DELETE FROM voa_blocklist WHERE title = ?"));
    q.addBindValue(release);
    if (!q.exec()) {
        qWarning("voa: couldn't unblock a release");
        return;
    }
    emit importsChanged(); // the history's "blocked" changed
}

QVariantList Indexers::wanted()
{
    QVariantList out;
    for (const VoaAuto::Item &item : wantedItems())
        if (item.movie || item.episode >= 0) // a whole season (-1) is how a pack is asked for, not something to list
        out.append(QVariantMap{{"kind", item.movie ? QStringLiteral("movie") : QStringLiteral("tv")}, {"id", QString::number(item.tmdbId)},
                               {"title", item.title}, {"year", item.year}, {"season", item.season}, {"episode", item.episode},
                               {"why", item.haveQuality.isEmpty() ? QStringLiteral("missing") : QStringLiteral("cutoff")},
                               {"quality", item.haveQuality}});
    return out;
}

QVariantMap Indexers::overview() const
{
    struct Line { bool monitored = true; QString availability; };
    QHash<QString, Line> lines;
    QSqlQuery q(LibraryDb::db());
    if (q.exec(QStringLiteral("SELECT kind, id, monitored, availability FROM voa_monitor")))
        while (q.next())
            lines.insert(q.value(0).toString() + QLatin1Char('/') + q.value(1).toString(), {q.value(2).toBool(), q.value(3).toString()});
    // Every linked file once (not a query per title), kept only for titles on VOA's list.
    QHash<QString, QStringList> moviePaths;
    QHash<QString, QSet<std::pair<int, int>>> episodes;
    QSet<QString> ours;
    for (const QVariant &v : std::as_const(m_titles))
        ours.insert(v.toMap().value("kind").toString() + QLatin1Char('/') + v.toMap().value("id").toString());
    if (q.exec(QStringLiteral("SELECT media_type, tmdb_id, path, season, episode FROM files")))
        while (q.next()) {
            const QString key = q.value(0).toString() + QLatin1Char('/') + q.value(1).toString();
            if (!ours.contains(key))
                continue;
            if (q.value(0).toString() == QLatin1String("movie"))
                moviePaths[key].append(q.value(2).toString());
            else if (!q.value(3).isNull() && !q.value(4).isNull())
                episodes[key].insert({q.value(3).toInt(), q.value(4).toInt()});
        }
    const QHash<QString, std::pair<QString, int>> imported = importedQualities();
    QSet<QString> downloading; // titles with a grab on its way (downloading or importing): not "missing", one query
    if (q.exec(QStringLiteral("SELECT grab FROM voa_grabs WHERE state IN ('downloading', 'importing')")))
        while (q.next()) {
            const QJsonObject g = QJsonDocument::fromJson(q.value(0).toByteArray()).object();
            downloading.insert(g.value("kind").toString() + QLatin1Char('/') + QString::number(g.value("tmdbId").toInteger()));
        }
    const QDate today = QDate::currentDate();
    QVariantMap out;
    for (const QString &key : std::as_const(ours)) {
        const Line line = lines.value(key); // none: monitored, released
        const int id = key.section(QLatin1Char('/'), 1).toInt();
        QVariantMap o{{"monitored", line.monitored}, {"downloading", downloading.contains(key)}};
        if (key.startsWith(QLatin1String("movie/"))) {
            QString best;
            for (const QString &path : moviePaths.value(key)) {
                QString quality = imported.value(VoaImport::same(path)).first;
                if (quality.isEmpty())
                    quality = ReleaseParser::qualityName(ReleaseParser::parse(QFileInfo(path).fileName()));
                if (best.isEmpty() || VoaProfiles::qualities().indexOf(quality) > VoaProfiles::qualities().indexOf(best))
                    best = quality;
            }
            o.insert(QStringLiteral("have"), int(moviePaths.value(key).size()));
            o.insert(QStringLiteral("quality"), best);
            o.insert(QStringLiteral("waiting"), !VoaAuto::available(line.availability.isEmpty() ? QStringLiteral("released") : line.availability,
                                                                   m_movies.value(id).dates, today));
        } else {
            const QSet<std::pair<int, int>> got = episodes.value(key);
            const auto series = m_series.constFind(id);
            int have = 0, aired = -1;
            if (series != m_series.cend() && !series->episodes.isEmpty()) {
                aired = 0;
                for (const VoaAuto::Episode &e : series->episodes)
                    if (e.season > 0 && e.aired.isValid() && e.aired <= today) {
                        ++aired;
                        have += got.contains({e.season, e.episode}) ? 1 : 0;
                    }
            } else {
                have = int(got.size());
            }
            o.insert(QStringLiteral("have"), have);
            o.insert(QStringLiteral("aired"), aired);
        }
        out.insert(key, o);
    }
    return out;
}

QVariantList Indexers::calendar(int days) const
{
    QVariantList out;
    const QDate today = QDate::currentDate(), last = today.addDays(std::clamp(days, 1, 366));
    QHash<QString, QVariantMap> titles;
    for (const QVariant &v : std::as_const(m_titles))
        titles.insert(v.toMap().value("kind").toString() + QLatin1Char('/') + v.toMap().value("id").toString(), v.toMap());
    const auto name = [&](const QString &key) {
        const QVariantMap t = titles.value(key);
        return (t.value("title").toString().isEmpty() ? t.value("name") : t.value("title")).toString();
    };
    for (auto it = m_series.cbegin(); it != m_series.cend(); ++it) {
        const QString key = QStringLiteral("tv/") + QString::number(it.key());
        if (!titles.contains(key))
            continue;
        for (const VoaAuto::Episode &e : it->episodes)
            if (e.aired.isValid() && e.aired >= today && e.aired <= last)
                out.append(QVariantMap{{"date", e.aired.toString(Qt::ISODate)}, {"kind", "tv"}, {"id", QString::number(it.key())},
                                       {"title", name(key)}, {"season", e.season}, {"episode", e.episode}, {"name", e.name}});
    }
    for (auto it = m_movies.cbegin(); it != m_movies.cend(); ++it) {
        const QString key = QStringLiteral("movie/") + QString::number(it.key());
        if (!titles.contains(key))
            continue;
        for (const auto &[date, what] : {std::pair{it->dates.cinema, QStringLiteral("cinemas")}, std::pair{it->dates.home, QStringLiteral("home")}})
            if (date.isValid() && date >= today && date <= last)
                out.append(QVariantMap{{"date", date.toString(Qt::ISODate)}, {"kind", "movie"}, {"id", QString::number(it.key())},
                                       {"title", name(key)}, {"release", what}});
    }
    std::sort(out.begin(), out.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value("date").toString() < b.toMap().value("date").toString();
    });
    return out;
}

void Indexers::prepareCalendar()
{
    for (const QVariant &v : std::as_const(m_titles)) {
        const QString k = v.toMap().value("kind").toString();
        const int id = v.toMap().value("id").toInt();
        if (k == QLatin1String("tv"))
            loadEpisodes(id, [] {}); // each emits monitorChanged once in; cached 12 hours
        else
            loadMovie(id, [] {});
    }
}

void Indexers::searchAllStep()
{
    if (m_searchAll.isEmpty()) {
        m_searchAllTimer.stop();
        return;
    }
    const auto [kind, id] = m_searchAll.takeFirst();
    searchMissing(kind, id);
    emit searchAllChanged();
}

void Indexers::searchAllMissing()
{
    if (!configured())
        return setAutomation(tr("Connect Prowlarr or Jackett in Settings first."));
    QSet<QString> seen;
    QSet<QString> queued;
    for (const auto &[k, i] : std::as_const(m_searchAll))
        queued.insert(k + QLatin1Char('/') + i);
    for (const VoaAuto::Item &item : wantedItems()) {
        const QString kind = item.movie ? QStringLiteral("movie") : QStringLiteral("tv"), id = QString::number(item.tmdbId);
        const QString key = kind + QLatin1Char('/') + id;
        if (item.haveQuality.isEmpty() && !seen.contains(key) && !queued.contains(key)) {
            seen.insert(key);
            m_searchAll.append({kind, id});
        }
    }
    if (!m_searchAllTimer.isActive() && !m_searchAll.isEmpty()) {
        m_searchAllTimer.start(SearchAllGapMs);
        searchAllStep(); // the first at once
    }
    setAutomation(m_searchAll.isEmpty() && seen.isEmpty() ? tr("nothing missing") : tr("searching for everything missing"));
    emit searchAllChanged();
}
