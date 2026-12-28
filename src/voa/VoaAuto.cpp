// VOA's automation: monitored titles are searched when added and on request, every indexer's
// newest releases are read every 15 minutes, and what a title still wants (a first file, or a better one up to its
// profile's cutoff) is grabbed by itself. A download nobody seeds is dropped for the next best, and an upgrade's import
// replaces the file VOA put there before. Part of Indexers, split out to keep each file to one job.
#include "Indexers.h"
#include "Lifetime.h"

#include "Downloads.h"
#include "LibraryDb.h"
#include "MediaLinks.h"
#include "TmdbClient.h"
#include "VoaImport.h"

#include <QDir>
#include <QTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QQmlEngine>
#include <QSqlQuery>
#include <QUrlQuery>

namespace {
constexpr int RssMinutes = 15;
constexpr int BacklogStepMinutes = 10; // one title each time: indexers' limits aren't spent at once
constexpr qint64 BacklogAgainMs = qint64(24) * 3600 * 1000; // a title searched by any means within a day waits
constexpr qint64 MaxAnswer = 16 * 1024 * 1024;

int stallSeconds() // how long a download may have nobody to download from before it's given up
{
#ifdef CINEVALE_HOOKS
    if (const int test = qEnvironmentVariableIntValue("CINEVALE_VOA_STALL_SECONDS"); test > 0) // tests
        return test;
#endif
    return 30 * 60;
}

QString kindOf(bool movie) { return movie ? QStringLiteral("movie") : QStringLiteral("tv"); }

using VoaImport::same;
} // namespace

bool Indexers::monitored(const QString &kind, const QString &id) const
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("SELECT monitored FROM voa_monitor WHERE kind = ? AND id = ?"));
    q.addBindValue(kind);
    q.addBindValue(id);
    return q.exec() && q.next() ? q.value(0).toBool() : has(kind, id); // on the list: monitored unless turned off
}

void Indexers::setMonitored(const QString &kind, const QString &id, bool on)
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("INSERT INTO voa_monitor (kind, id, profile, monitored) VALUES (?, ?, ?, ?)"
                             " ON CONFLICT (kind, id) DO UPDATE SET monitored = excluded.monitored"));
    q.addBindValue(kind);
    q.addBindValue(id);
    q.addBindValue(profileOf(kind, id));
    q.addBindValue(on ? 1 : 0);
    if (!q.exec())
        qWarning("voa: couldn't save a title's monitoring");
    emit monitorChanged();
    if (on)
        searchMissing(kind, id);
}

void Indexers::setAutomation(const QString &line)
{
    m_automation = QStringLiteral("%1: %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm")), line);
    emit automationChanged();
}

bool Indexers::blocked(const QString &release) const
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("SELECT 1 FROM voa_blocklist WHERE title = ?"));
    q.addBindValue(release);
    return q.exec() && q.next();
}

void Indexers::block(const QString &release, const QString &reason)
{
    QSqlQuery q(LibraryDb::db());
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS voa_blocklist (title TEXT PRIMARY KEY, reason TEXT NOT NULL, added INTEGER NOT NULL)"));
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO voa_blocklist (title, reason, added) VALUES (?, ?, ?)"));
    q.addBindValue(release);
    q.addBindValue(reason);
    q.addBindValue(QDateTime::currentMSecsSinceEpoch());
    q.exec();
}

// A grab on its way for this item (or a season's pack, for one of its episodes): nothing more for it until it's in.
// Grabs on their way (downloading or importing): read once per decision, not once per wanted item (audit PERF-2).
QList<QVariantMap> Indexers::inFlight() const
{
    QList<QVariantMap> out;
    QSqlQuery q(LibraryDb::db());
    if (q.exec(QStringLiteral("SELECT grab FROM voa_grabs WHERE state IN ('downloading', 'importing')")))
        while (q.next())
            out.append(QJsonDocument::fromJson(q.value(0).toByteArray()).object().toVariantMap());
    return out;
}

// Something for this item is already on its way: a movie's any grab for it; an episode's, a grab of it or of its
// season's pack (or, for a season pack, any grab in that season).
bool Indexers::busy(const VoaAuto::Item &item, const QList<QVariantMap> &inFlight)
{
    for (const QVariantMap &g : inFlight) {
        if (g.value("kind") != kindOf(item.movie) || g.value("tmdbId").toInt() != item.tmdbId)
            continue;
        if (item.movie)
            return true;
        if (g.value("season").toInt() != item.season)
            continue;
        if (g.value("episode").toInt() < 0 || item.episode < 0 || g.value("episode").toInt() == item.episode)
            return true;
    }
    return false;
}

// What's there now for each of a title's movie or episodes: the best of its linked files, with the quality and score VOA
// recorded when it imported one, else the quality its name gives (and a score that asks for nothing more). Keyed by
// (season, episode); a movie's is (-1, -1). Worked out once per title, not once per episode: each look used to run a
// query and resolve every file's path, seconds per check on a long series (audit PERF-1).
QHash<std::pair<int, int>, std::pair<QString, int>> Indexers::haveAll(const QString &kind, int tmdbId,
                                                                       const QHash<QString, std::pair<QString, int>> &imported) const
{
    QHash<std::pair<int, int>, std::pair<QString, int>> best;
    auto *media = qmlEngine(this) ? qmlEngine(this)->singletonInstance<MediaLinks *>("Cinevale", "MediaLinks") : nullptr;
    if (!media)
        return best;
    const bool movie = kind == QLatin1String("movie");
    for (const QVariant &v : media->files(kind, tmdbId)) {
        const QVariantMap f = v.toMap();
        if (f.value("missing").toBool())
            continue;
        const QString path = f.value("path").toString();
        std::pair<QString, int> quality = imported.value(same(path), {ReleaseParser::qualityName(ReleaseParser::parse(QFileInfo(path).fileName())), 100000});
        if (quality.first.isEmpty())
            quality.first = QStringLiteral("Unknown");
        const std::pair<int, int> key = movie ? std::pair{-1, -1} : std::pair{f.value("season").toInt(), f.value("episode").toInt()};
        const auto it = best.constFind(key);
        if (it == best.cend() || VoaProfiles::qualities().indexOf(quality.first) > VoaProfiles::qualities().indexOf(it->first))
            best.insert(key, quality);
    }
    return best;
}

// The quality and score VOA recorded for each file it imported, by path (one spelling: same()).
QHash<QString, std::pair<QString, int>> Indexers::importedQualities() const
{
    QHash<QString, std::pair<QString, int>> imported;
    QSqlQuery q(LibraryDb::db());
    if (q.exec(QStringLiteral("SELECT grab, files FROM voa_grabs WHERE state = 'imported'")))
        while (q.next()) {
            const QVariantMap g = QJsonDocument::fromJson(q.value(0).toByteArray()).object().toVariantMap();
            for (const QString &f : q.value(1).toString().split(QLatin1Char('\n'), Qt::SkipEmptyParts))
                imported.insert(same(f), {g.value("quality").toString(), g.value("score").toInt()});
        }
    return imported;
}

// A series as TMDB has it, kept 12 hours: its episodes, its Absolute episode group's order (anime), its other titles, and
// whether it looks like anime. then() once it's in (or on failure, with what there was).
void Indexers::loadEpisodes(int tmdbId, std::function<void()> then)
{
    if (const auto it = m_series.constFind(tmdbId); it != m_series.cend() && QDateTime::currentMSecsSinceEpoch() - it->at < 12 * 3600 * 1000) {
        then();
        return;
    }
    auto *tmdb = qmlEngine(this) ? qmlEngine(this)->singletonInstance<TmdbClient *>("Cinevale", "TmdbClient") : nullptr;
    if (!tmdb) {
        then();
        return;
    }
    QPointer<Indexers> self(this);
    tmdb->get(QStringLiteral("tv/%1").arg(tmdbId), {{"append_to_response", "alternative_titles,episode_groups"}}, 12,
              [self, tmdb, tmdbId, then](const QVariant &data, const QString &) {
        if (!self)
            return;
        const QVariantMap show = data.toMap();
        auto series = std::make_shared<Series>();
        for (const QVariant &a : show.value("alternative_titles").toMap().value("results").toList())
            if (const QString t = a.toMap().value("title").toString().simplified().left(200); !t.isEmpty() && series->aliases.size() < 50)
                series->aliases.append(t);
        if (const QString original = show.value("original_name").toString(); !original.isEmpty())
            series->aliases.append(original);
        const QVariantList genres = show.value("genres").toList(); // one list for begin and end (audit MEM-13)
        const bool animation = std::any_of(genres.cbegin(), genres.cend(), [](const QVariant &g) { return g.toMap().value("id").toInt() == 16; });
        series->animeGuess = animation && show.value("origin_country").toList().contains(QStringLiteral("JP"));
        QList<int> seasons;
        for (const QVariant &v : show.value("seasons").toList())
            if (const int n = v.toMap().value("season_number").toInt(); n > 0)
                seasons.append(n);
        QString group; // TMDB's "Absolute" episode group (type 2), if it has one
        static const QRegularExpression groupId(QStringLiteral("^[0-9a-f]{24}$"));
        for (const QVariant &g : show.value("episode_groups").toMap().value("results").toList())
            if (g.toMap().value("type").toInt() == 2 && groupId.match(g.toMap().value("id").toString()).hasMatch())
                group = g.toMap().value("id").toString();
        auto pending = std::make_shared<int>(int(seasons.size()) + (group.isEmpty() ? 0 : 1) + 1);
        auto finish = [self, tmdbId, series, pending, then] {
            if (--*pending > 0 || !self)
                return;
            series->at = QDateTime::currentMSecsSinceEpoch();
            self->m_series.insert(tmdbId, *series);
            emit self->monitorChanged(); // its anime guess is known now
            then();
        };
        for (const int n : seasons)
            tmdb->get(QStringLiteral("tv/%1/season/%2").arg(tmdbId).arg(n), {}, 12, [series, n, finish](const QVariant &season, const QString &) {
                for (const QVariant &e : season.toMap().value("episodes").toList())
                    series->episodes.append({n, e.toMap().value("episode_number").toInt(),
                                             QDate::fromString(e.toMap().value("air_date").toString(), Qt::ISODate),
                                             e.toMap().value("name").toString().simplified().left(200)});
                finish();
            });
        if (!group.isEmpty())
            tmdb->get(QStringLiteral("tv/episode_group/%1").arg(group), {}, 12, [series, finish](const QVariant &g, const QString &) {
                QList<std::tuple<int, int, int, int>> all; // group order, order in it, season, episode
                for (const QVariant &part : g.toMap().value("groups").toList())
                    for (const QVariant &e : part.toMap().value("episodes").toList())
                        all.append({part.toMap().value("order").toInt(), e.toMap().value("order").toInt(),
                                    e.toMap().value("season_number").toInt(), e.toMap().value("episode_number").toInt()});
                std::sort(all.begin(), all.end());
                for (const auto &[a, b, season, episode] : all)
                    if (season > 0)
                        series->absolute.append({season, episode});
                finish();
            });
        finish();
    });
}

VoaAuto::EpisodeMap Indexers::episodeMap(int tmdbId) const
{
    const Series s = m_series.value(tmdbId);
    return VoaAuto::episodeMap(s.episodes, s.absolute);
}

void Indexers::loadMovie(int tmdbId, std::function<void()> then)
{
    if (const auto it = m_movies.constFind(tmdbId); it != m_movies.cend() && QDateTime::currentMSecsSinceEpoch() - it->at < 12 * 3600 * 1000) {
        then();
        return;
    }
    auto *tmdb = qmlEngine(this) ? qmlEngine(this)->singletonInstance<TmdbClient *>("Cinevale", "TmdbClient") : nullptr;
    if (!tmdb) {
        then();
        return;
    }
    QPointer<Indexers> self(this);
    tmdb->get(QStringLiteral("movie/%1/release_dates").arg(tmdbId), {}, 12, [self, tmdbId, then](const QVariant &data, const QString &error) {
        if (!Lifetime::alive(self))
            return;
        if (error.isEmpty()) // a failed answer isn't kept: asked again next time, and meanwhile nothing is held back
            self->m_movies.insert(tmdbId, {QDateTime::currentMSecsSinceEpoch(), VoaAuto::movieDates(data.toMap().value("results").toList())});
        emit self->monitorChanged(); // released() may have changed
        then();
    });
}

QString Indexers::availabilityOf(const QString &id) const
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("SELECT availability FROM voa_monitor WHERE kind = 'movie' AND id = ?"));
    q.addBindValue(id);
    const QString a = q.exec() && q.next() ? q.value(0).toString() : QString();
    return a == QLatin1String("announced") || a == QLatin1String("cinemas") ? a : QStringLiteral("released");
}

void Indexers::setAvailability(const QString &id, const QString &availability)
{
    if (availability != QLatin1String("announced") && availability != QLatin1String("cinemas") && availability != QLatin1String("released"))
        return;
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("INSERT INTO voa_monitor (kind, id, profile, availability) VALUES ('movie', ?, ?, ?)"
                             " ON CONFLICT (kind, id) DO UPDATE SET availability = excluded.availability"));
    q.addBindValue(id);
    q.addBindValue(profileOf(QStringLiteral("movie"), id));
    q.addBindValue(availability);
    if (!q.exec())
        qWarning("voa: couldn't save a movie's minimum availability");
    emit monitorChanged();
}

QString Indexers::episodesOf(const QString &id) const
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("SELECT episodes FROM voa_monitor WHERE kind = 'tv' AND id = ?"));
    q.addBindValue(id);
    const QString rule = q.exec() && q.next() ? q.value(0).toString() : QString();
    return rule.startsWith(QLatin1String("latest:")) ? QStringLiteral("latest")
         : rule.startsWith(QLatin1String("future:")) ? QStringLiteral("future") : QStringLiteral("all");
}

void Indexers::setEpisodes(const QString &id, const QString &choice)
{
    if (choice != QLatin1String("all") && choice != QLatin1String("latest") && choice != QLatin1String("future"))
        return;
    QPointer<Indexers> self(this);
    loadEpisodes(id.toInt(), [self, id, choice] {
        if (Lifetime::alive(self) && self->saveEpisodeRule(id, choice))
            self->searchMissing(QStringLiteral("tv"), id); // what it wants now
    });
}

bool Indexers::saveEpisodeRule(const QString &id, const QString &choice)
{
    QHash<int, int> aired; // season -> episodes aired by today
    const QDate today = QDate::currentDate();
    for (const VoaAuto::Episode &e : m_series.value(id.toInt()).episodes)
        aired[e.season] += e.aired.isValid() && e.aired <= today ? 1 : 0;
    QList<std::pair<int, int>> seasons;
    for (auto it = aired.cbegin(); it != aired.cend(); ++it)
        seasons.append({it.key(), it.value()});
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("INSERT INTO voa_monitor (kind, id, profile, episodes) VALUES ('tv', ?, ?, ?)"
                             " ON CONFLICT (kind, id) DO UPDATE SET episodes = excluded.episodes"));
    q.addBindValue(id);
    q.addBindValue(profileOf(QStringLiteral("tv"), id));
    q.addBindValue(VoaAuto::episodeRule(choice, seasons, today));
    if (!q.exec()) {
        qWarning("voa: couldn't save which episodes a series wants");
        return false;
    }
    q.prepare(QStringLiteral("DELETE FROM voa_episode_monitor WHERE id = ?")); // a choice starts afresh: switches go
    q.addBindValue(id);
    if (!q.exec())
        qWarning("voa: couldn't clear a series' season switches");
    emit monitorChanged();
    return true;
}

QHash<QString, VoaAuto::MonitorSwitches> Indexers::monitorSwitches(const QString &id) const
{
    QHash<QString, VoaAuto::MonitorSwitches> out;
    QSqlQuery q(LibraryDb::db());
    if (id.isEmpty()) {
        if (!q.exec(QStringLiteral("SELECT id, season, episode, monitored FROM voa_episode_monitor")))
            return out;
    } else {
        q.prepare(QStringLiteral("SELECT id, season, episode, monitored FROM voa_episode_monitor WHERE id = ?"));
        q.addBindValue(id);
        if (!q.exec())
            return out;
    }
    while (q.next())
        out[q.value(0).toString()].insert({q.value(1).toInt(), q.value(2).toInt()}, q.value(3).toBool());
    return out;
}

void Indexers::setSeasonMonitored(const QString &id, int season, bool on)
{
    QSqlQuery q(LibraryDb::db());
    if (!LibraryDb::db().transaction())
        return;
    q.prepare(QStringLiteral("DELETE FROM voa_episode_monitor WHERE id = ? AND season = ?")); // its episodes' switches too
    q.addBindValue(id);
    q.addBindValue(season);
    bool ok = q.exec();
    q.prepare(QStringLiteral("INSERT INTO voa_episode_monitor (id, season, episode, monitored) VALUES (?, ?, -1, ?)"));
    q.addBindValue(id);
    q.addBindValue(season);
    q.addBindValue(on ? 1 : 0);
    ok = ok && q.exec();
    if (!(ok && LibraryDb::db().commit())) {
        LibraryDb::db().rollback();
        qWarning("voa: couldn't save a season's switch");
        return;
    }
    emit monitorChanged();
}

void Indexers::setEpisodeMonitored(const QString &id, int season, int episode, bool on)
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO voa_episode_monitor (id, season, episode, monitored) VALUES (?, ?, ?, ?)"));
    q.addBindValue(id);
    q.addBindValue(season);
    q.addBindValue(episode);
    q.addBindValue(on ? 1 : 0);
    if (!q.exec()) {
        qWarning("voa: couldn't save an episode's switch");
        return;
    }
    emit monitorChanged();
}

QVariantList Indexers::seasonsOf(const QString &id)
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("SELECT episodes FROM voa_monitor WHERE kind = 'tv' AND id = ?"));
    q.addBindValue(id);
    const QString rule = q.exec() && q.next() ? q.value(0).toString() : QString();
    const VoaAuto::MonitorSwitches switches = monitorSwitches(id).value(id);
    const auto there = haveAll(QStringLiteral("tv"), id.toInt(), importedQualities());
    const QList<QVariantMap> flying = inFlight();
    const QDate today = QDate::currentDate();
    QMap<int, QVariantList> bySeason; // in order, so the newest is last and the list is built backwards
    QMap<int, std::tuple<int, int, int, int>> counts; // season -> (wanted, of episodes, have, aired)
    for (const VoaAuto::Episode &e : m_series.value(id.toInt()).episodes) {
        const bool wanted = VoaAuto::episodeWanted(rule, switches, e.season, e.episode, e.aired);
        const auto have = there.constFind({e.season, e.episode});
        const bool aired = e.aired.isValid() && e.aired <= today;
        const bool downloading = std::any_of(flying.cbegin(), flying.cend(), [&](const QVariantMap &g) {
            return g.value("kind") == QLatin1String("tv") && g.value("tmdbId").toString() == id && g.value("season").toInt() == e.season
                && (g.value("episode").toInt() == e.episode || g.value("episode").toInt() == -1);
        });
        const QString status = have != there.cend() ? QStringLiteral("downloaded") : downloading ? QStringLiteral("downloading")
                             : aired ? QStringLiteral("missing") : QStringLiteral("unaired");
        bySeason[e.season].append(QVariantMap{{"episode", e.episode}, {"name", e.name}, {"aired", e.aired.toString(Qt::ISODate)},
                                              {"monitored", wanted}, {"status", status},
                                              {"quality", have != there.cend() ? have->first : QString()}});
        auto &[w, n, h, a] = counts[e.season];
        w += wanted ? 1 : 0;
        ++n;
        h += have != there.cend() ? 1 : 0;
        a += aired ? 1 : 0;
    }
    QVariantList out;
    for (auto it = bySeason.cend(); it != bySeason.cbegin();) {
        --it;
        const auto [w, n, h, a] = counts.value(it.key());
        out.append(QVariantMap{{"season", it.key()}, {"monitored", w == n ? "on" : w == 0 ? "off" : "partly"},
                               {"have", h}, {"aired", a}, {"episodes", it.value()}});
    }
    return out;
}

bool Indexers::released(const QString &id) const
{
    return VoaAuto::available(availabilityOf(id), m_movies.value(id.toInt()).dates, QDate::currentDate());
}

bool Indexers::isAnime(const QString &id) const
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("SELECT anime FROM voa_monitor WHERE kind = 'tv' AND id = ?"));
    q.addBindValue(id);
    if (q.exec() && q.next() && !q.value(0).isNull())
        return q.value(0).toBool();
    return m_series.value(id.toInt()).animeGuess; // not set: TMDB's guess
}

void Indexers::setAnime(const QString &id, bool on)
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("INSERT INTO voa_monitor (kind, id, profile, anime) VALUES ('tv', ?, ?, ?)"
                             " ON CONFLICT (kind, id) DO UPDATE SET anime = excluded.anime"));
    q.addBindValue(id);
    q.addBindValue(profileOf(QStringLiteral("tv"), id));
    q.addBindValue(on ? 1 : 0);
    if (!q.exec())
        qWarning("voa: couldn't save a series' type");
    emit monitorChanged();
}

QString Indexers::otherNames(const QString &kind, const QString &id) const
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("SELECT names FROM voa_monitor WHERE kind = ? AND id = ?"));
    q.addBindValue(kind);
    q.addBindValue(id);
    return q.exec() && q.next() ? q.value(0).toString() : QString();
}

void Indexers::setOtherNames(const QString &kind, const QString &id, const QString &names)
{
    QStringList kept;
    for (const QString &n : names.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        if (const QString t = n.simplified().left(200); !t.isEmpty() && kept.size() < 20)
            kept.append(t);
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("INSERT INTO voa_monitor (kind, id, profile, names) VALUES (?, ?, ?, ?)"
                             " ON CONFLICT (kind, id) DO UPDATE SET names = excluded.names"));
    q.addBindValue(kind);
    q.addBindValue(id);
    q.addBindValue(profileOf(kind, id));
    q.addBindValue(kept.join(QLatin1Char('\n')));
    if (!q.exec())
        qWarning("voa: couldn't save a title's other names");
    emit monitorChanged();
}

void Indexers::prepareSeries(const QString &id)
{
    loadEpisodes(id.toInt(), [] {});
}

// An anime episode's straight-through number and the series' other names, for searching it as anime indexers name it.
Indexers::Wanted Indexers::withSeries(Wanted w) const
{
    if (w.movie)
        return w;
    const Series s = m_series.value(w.tmdbId);
    for (const QString &a : otherNames(QStringLiteral("tv"), QString::number(w.tmdbId)).split(QLatin1Char('\n'), Qt::SkipEmptyParts) + s.aliases)
        if (!w.aliases.contains(a))
            w.aliases.append(a);
    w.anime = isAnime(QString::number(w.tmdbId));
    if (w.anime && w.episode >= 0) {
        const VoaAuto::EpisodeMap m = VoaAuto::episodeMap(s.episodes, s.absolute);
        for (auto it = m.absolute.cbegin(); it != m.absolute.cend(); ++it)
            if (it.value() == std::pair<int, int>{w.season, w.episode})
                w.absolute = it.key();
    }
    return w;
}

// What the monitored titles (or just this one) still want: each movie without a good enough file; each aired episode
// of a series without one, and a whole season's pack where none of its aired episodes is there.
QList<VoaAuto::Item> Indexers::wantedItems(const QString &kind, const QString &id)
{
    QList<VoaAuto::Item> out;
    const QDate today = QDate::currentDate();
    const QHash<QString, std::pair<QString, int>> imported = importedQualities(); // once for every title
    struct Settings { bool monitored = true; QString profile, names, availability, episodes; };
    QHash<QString, Settings> settings; // every title's in one query, not three or four each (AGENTS.md section 9)
    QSqlQuery q(LibraryDb::db());
    if (q.exec(QStringLiteral("SELECT kind, id, monitored, profile, names, availability, episodes FROM voa_monitor")))
        while (q.next())
            settings.insert(q.value(0).toString() + QLatin1Char('/') + q.value(1).toString(),
                            {q.value(2).toBool(), q.value(3).toString(), q.value(4).toString(), q.value(5).toString(), q.value(6).toString()});
    const QHash<QString, VoaAuto::MonitorSwitches> switches = monitorSwitches(); // every series', in one query
    for (const QVariant &v : std::as_const(m_titles)) {
        const QVariantMap t = v.toMap();
        const QString k = t.value("kind").toString(), tid = t.value("id").toString();
        const Settings s = settings.value(k + QLatin1Char('/') + tid); // none: monitored, the first profile
        if ((!kind.isEmpty() && (k != kind || tid != id)) || !s.monitored)
            continue;
        const VoaProfiles::Profile *profile = m_profiles.profile(s.profile);
        if (!profile)
            continue;
        const QString title = (t.value("title").toString().isEmpty() ? t.value("name") : t.value("title")).toString();
        const int year = (t.value("release_date").toString().isEmpty() ? t.value("first_air_date") : t.value("release_date")).toString().left(4).toInt();
        const auto there = haveAll(k, tid.toInt(), imported);
        if (k == QLatin1String("movie")) {
            if (!VoaAuto::available(s.availability.isEmpty() ? QStringLiteral("released") : s.availability, m_movies.value(tid.toInt()).dates, today))
                continue; // not out yet for this title's minimum availability: waits, nothing grabbed
            const auto [quality, score] = there.value({-1, -1});
            if (VoaProfiles::wantsMore(*profile, quality, score))
                out.append({true, tid.toInt(), year, -1, -1, title, quality, score, s.names.split(QLatin1Char('\n'), Qt::SkipEmptyParts)});
            continue;
        }
        QHash<int, std::pair<int, int>> seasons; // season -> (aired episodes, of them missing)
        QSet<int> partly; // seasons the episode rule doesn't want whole: no pack for them, only their wanted episodes
        const QStringList aliases = s.names.split(QLatin1Char('\n'), Qt::SkipEmptyParts) + m_series.value(tid.toInt()).aliases;
        for (const VoaAuto::Episode &e : m_series.value(tid.toInt()).episodes) {
            if (!e.aired.isValid() || e.aired > today)
                continue;
            if (!VoaAuto::episodeWanted(s.episodes, switches.value(tid), e.season, e.episode, e.aired)) {
                partly.insert(e.season);
                continue;
            }
            const auto [quality, score] = there.value({e.season, e.episode});
            ++seasons[e.season].first;
            if (quality.isEmpty())
                ++seasons[e.season].second;
            if (VoaProfiles::wantsMore(*profile, quality, score))
                out.append({false, tid.toInt(), year, e.season, e.episode, title, quality, score, aliases});
        }
        for (auto it = seasons.cbegin(); it != seasons.cend(); ++it)
            if (it->first > 0 && it->first == it->second && !partly.contains(it.key()))
                out.append({false, tid.toInt(), year, it.key(), -1, title, {}, 0, aliases});
    }
    return out;
}

// From what was found, grab the best release for each wanted item that isn't already on its way. Returns how many.
int Indexers::decide(const Found &found, const QList<VoaAuto::Item> &items, bool rss)
{
    QList<ReleaseParser::Parsed> parsed;
    QList<bool> blockedRelease; // looked up once per release, not once per release and item (audit PERF-2)
    for (const auto &[r, indexer] : found) {
        parsed.append(ReleaseParser::parse(r.title));
        blockedRelease.append(blocked(r.title));
    }
    // Which releases carry a title's name (or one of its other names): worked out once per title, not per episode.
    QHash<int, QList<bool>> named;
    QHash<int, VoaAuto::EpisodeMap> maps; // and each series' episode map, built once
    QList<QVariantMap> onItsWay = inFlight(); // grabs made below join it, so a season's pack keeps its episodes out
    const auto namesFor = [&](const VoaAuto::Item &item) -> const QList<bool> & {
        auto it = named.find(item.tmdbId);
        if (it == named.end()) {
            QList<bool> matches;
            matches.reserve(parsed.size());
            for (const ReleaseParser::Parsed &p : std::as_const(parsed))
                matches.append(ReleaseParser::sameName(p.title, item.title)
                               || std::any_of(item.aliases.cbegin(), item.aliases.cend(), [&](const QString &a) { return ReleaseParser::sameName(p.title, a); }));
            it = named.insert(item.tmdbId, matches);
        }
        return *it;
    };
    int grabbed = 0;
    // Season packs first: one pack does a whole season's episodes.
    QList<VoaAuto::Item> ordered = items;
    std::stable_sort(ordered.begin(), ordered.end(), [](const VoaAuto::Item &a, const VoaAuto::Item &b) { return (a.episode < 0) > (b.episode < 0); });
    for (const VoaAuto::Item &item : std::as_const(ordered)) {
        if (busy(item, onItsWay))
            continue;
        const VoaProfiles::Profile *profile = m_profiles.profile(profileOf(kindOf(item.movie), QString::number(item.tmdbId)));
        if (!profile)
            continue;
        QList<VoaAuto::Candidate> candidates;
        if (!item.movie && !maps.contains(item.tmdbId))
            maps.insert(item.tmdbId, episodeMap(item.tmdbId));
        const VoaAuto::EpisodeMap map = item.movie ? VoaAuto::EpisodeMap() : maps.value(item.tmdbId);
        const QList<bool> &carries = namesFor(item);
        for (int i = 0; i < found.size(); ++i) {
            if (!carries[i] || blockedRelease[i])
                continue;
            const TorznabData::Release &r = found[i].first;
            ReleaseParser::Parsed placed = parsed[i];
            VoaAuto::resolve(placed, map); // anime numbered straight through, daily shows by date
#ifdef CINEVALE_USENET
            const bool nzbUnusable = r.nzb && m_usenet.client.isEmpty();
#else
            const bool nzbUnusable = r.nzb; // never here: dropped as they come in
#endif
            if (nzbUnusable || !VoaAuto::isFor(placed, item, rss))
                continue;
            candidates.append({i, VoaProfiles::judge(*profile, m_profiles.formats, placed, r.title, r.nzb ? -1 : r.seeders), r.seeders, placed.proper});
        }
        const int pick = VoaAuto::best(candidates, *profile, item);
        if (pick < 0)
            continue;
        Wanted w;
        w.movie = item.movie;
        w.tmdbId = item.tmdbId;
        w.title = item.title;
        w.year = item.year;
        w.season = item.season;
        w.episode = item.episode;
        QVariantMap names; // the season's episode titles, for the import's file names (as the page sends them)
        for (const VoaAuto::Episode &e : m_series.value(item.tmdbId).episodes)
            if (e.season == item.season && !e.name.isEmpty())
                names.insert(QString::number(e.episode), e.name);
        if (grabRelease(found[pick].first, w, {{"year", item.year}, {"episodeNames", names}}).isEmpty()) {
            ++grabbed;
            onItsWay.append({{"kind", kindOf(item.movie)}, {"tmdbId", item.tmdbId}, {"season", item.season}, {"episode", item.episode}});
        }
    }
    return grabbed;
}

// A search for automation: every indexer, as the page's search asks them, but with its own results.
void Indexers::runSearch(const Wanted &w, std::function<void(const Found &)> done)
{
    auto found = std::make_shared<Found>();
    const Wanted full = withSeries(w);
    QList<std::pair<QUrl, QString>> urls;
    for (const Indexer &i : std::as_const(m_indexers))
        for (const QUrl &url : searchUrls(i, full))
            urls.append({url, i.name});
    auto pending = std::make_shared<int>(int(urls.size()));
    if (urls.isEmpty()) {
        done({});
        return;
    }
    QPointer<Indexers> self(this);
    for (const auto &[url, indexerName] : std::as_const(urls)) {
        const QString name = indexerName;
        QNetworkReply *reply = get(url, false);
        connect(reply, &QNetworkReply::finished, this, [self, reply, found, pending, done, name] {
            reply->deleteLater();
            for (const TorznabData::Release &r : TorznabData::parseResults(reply->read(MaxAnswer)).items)
                found->append({r, name});
            if (--*pending == 0 && self)
                done(*found);
        });
    }
}

void Indexers::searchMissing(const QString &kind, const QString &id)
{
    if (!configured() || !monitored(kind, id))
        return;
    QSqlQuery seen(LibraryDb::db()); // whatever asked (added, Search now, a failed download, the backlog), it counts
    seen.prepare(QStringLiteral("INSERT OR REPLACE INTO voa_searched (kind, id, at) VALUES (?, ?, ?)"));
    seen.addBindValue(kind);
    seen.addBindValue(id);
    seen.addBindValue(QDateTime::currentMSecsSinceEpoch());
    if (!seen.exec())
        qWarning("voa: couldn't note a search");
    QPointer<Indexers> self(this);
    auto go = [self, kind, id] {
        if (!self)
            return;
        const QList<VoaAuto::Item> items = self->wantedItems(kind, id);
        // A movie in one search; a series by season (its pack, or its episodes), as Sonarr does.
        QHash<int, QList<VoaAuto::Item>> bySeason;
        for (const VoaAuto::Item &item : items)
            bySeason[item.movie ? -1 : item.season].append(item);
        for (auto it = bySeason.cbegin(); it != bySeason.cend(); ++it) {
            const VoaAuto::Item &first = it->first();
            Wanted w;
            w.movie = first.movie;
            w.tmdbId = first.tmdbId;
            w.title = first.title;
            w.year = first.year;
            w.season = first.movie ? -1 : it.key();
            w.episode = -1;
            self->runSearch(w, [self, list = it.value(), title = first.title](const Found &found) {
                if (self)
                    self->setAutomation(tr("searched for %1: grabbed %2").arg(title).arg(self->decide(found, list, false)));
            });
        }
        if (items.isEmpty())
            self->setAutomation(tr("nothing missing"));
    };
    if (kind == QLatin1String("tv"))
        loadEpisodes(id.toInt(), go);
    else
        loadMovie(id.toInt(), go); // its release dates, for its minimum availability
}

void Indexers::backlogStep()
{
    if (!m_backlog.isActive()) {
        int ms = BacklogStepMinutes * 60 * 1000;
#ifdef CINEVALE_HOOKS
        if (const int test = qEnvironmentVariableIntValue("CINEVALE_VOA_BACKLOG_MS"); test > 0) // tests
            ms = test;
#endif
        connect(&m_backlog, &QTimer::timeout, this, &Indexers::backlogStep, Qt::UniqueConnection);
        m_backlog.start(ms);
    }
    if (!configured() || m_indexers.isEmpty())
        return;
    QHash<QString, qint64> searched; // one query for every title, not one each (AGENTS.md section 9)
    QSqlQuery q(LibraryDb::db());
    if (!q.exec(QStringLiteral("SELECT kind, id, at FROM voa_searched")))
        return;
    while (q.next())
        searched.insert(q.value(0).toString() + QLatin1Char('/') + q.value(1).toString(), q.value(2).toLongLong());
    QSet<QString> off; // titles the user stopped monitoring; the rest on the list are monitored (as monitored() says)
    if (!q.exec(QStringLiteral("SELECT kind, id FROM voa_monitor WHERE monitored = 0")))
        return;
    while (q.next())
        off.insert(q.value(0).toString() + QLatin1Char('/') + q.value(1).toString());
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    qint64 again = BacklogAgainMs;
#ifdef CINEVALE_HOOKS
    if (qEnvironmentVariableIntValue("CINEVALE_VOA_BACKLOG_MS") > 0)
        again = 0;
#endif
    QString kind, id;
    qint64 oldest = now - again + 1;
    for (const QVariant &v : std::as_const(m_titles)) {
        const QVariantMap t = v.toMap();
        const QString k = t.value("kind").toString(), i = t.value("id").toString();
        const QString key = k + QLatin1Char('/') + i;
        const qint64 at = searched.value(key, 0);
        if (at < oldest && !off.contains(key)) {
            oldest = at;
            kind = k;
            id = i;
        }
    }
    if (!id.isEmpty())
        searchMissing(kind, id); // notes the time, so the next step takes the next title
}

void Indexers::rssSync()
{
    if (!m_rss.isActive()) { // from now on every 15 minutes
        connect(&m_rss, &QTimer::timeout, this, &Indexers::rssSync, Qt::UniqueConnection);
        m_rss.start(RssMinutes * 60 * 1000);
    }
    if (!configured() || m_indexers.isEmpty())
        return;
    // Every monitored series' episodes first, so its wanted list is whole.
    auto left = std::make_shared<int>(1);
    QPointer<Indexers> self(this);
    auto feeds = [self] {
        if (!self)
            return;
        const QList<VoaAuto::Item> items = self->wantedItems();
        if (items.isEmpty())
            return self->setAutomation(tr("RSS: nothing wanted"));
        auto found = std::make_shared<Found>();
        auto pending = std::make_shared<int>(int(self->m_indexers.size()));
        for (const Indexer &i : std::as_const(self->m_indexers)) {
            QUrl url = self->m_base.resolved(QUrl(i.path));
            url.setQuery(QUrlQuery{{"t", "search"}, {"cat", "2000,5000"}, {"limit", "100"}, {"apikey", self->m_key}}); // the newest
            QNetworkReply *reply = self->get(url, false);
            connect(reply, &QNetworkReply::finished, self, [self, reply, found, pending, items, name = i.name] {
                reply->deleteLater();
                for (const TorznabData::Release &r : TorznabData::parseResults(reply->read(MaxAnswer)).items)
                    found->append({r, name});
                if (--*pending == 0 && self)
                    self->setAutomation(tr("RSS: %1 new releases, grabbed %2").arg(found->size()).arg(self->decide(*found, items, true)));
            });
        }
    };
    for (const QVariant &v : std::as_const(m_titles)) {
        const QString k = v.toMap().value("kind").toString(), i = v.toMap().value("id").toString();
        if (!monitored(k, i))
            continue;
        ++*left;
        if (k == QLatin1String("tv"))
            loadEpisodes(i.toInt(), [left, feeds] { if (--*left == 0) feeds(); });
        else // a movie's release dates (minimum availability); cached, so this asks TMDB twice a day at most
            loadMovie(i.toInt(), [left, feeds] { if (--*left == 0) feeds(); });
    }
    if (--*left == 0)
        feeds();
}

// A download with nobody to download from (no seeds, no peers) for too long: given up, its release blocked, and the next
// best looked for. A grab whose torrent isn't in the client at all for as long (removed there, or lost) is marked
// failed too, saying so, without blocking its release: it would otherwise say "downloading" for ever.
void Indexers::checkStalled(const QVariantList &torrents)
{
    QSqlQuery q(LibraryDb::db());
    if (!q.exec(QStringLiteral("SELECT id, ids, grab FROM voa_grabs WHERE state = 'downloading'")))
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    auto *downloads = qmlEngine(this) ? qmlEngine(this)->singletonInstance<Downloads *>("Cinevale", "Downloads") : nullptr;
    const bool clientOk = downloads && downloads->problem().isEmpty(); // an unreachable client lists nothing: not "gone"
    QList<std::tuple<qint64, QString, QVariantMap>> stalled;
    QList<std::pair<qint64, QVariantMap>> gone;
    QSet<qint64> seen;
    while (q.next()) {
        const qint64 grabId = q.value(0).toLongLong();
        seen.insert(grabId);
        const QStringList ids = q.value(1).toString().split(QLatin1Char(','));
        bool listed = false;
        for (const QVariant &v : torrents)
            listed = listed || ids.contains(v.toMap().value("id").toString());
        const QVariantMap grab = QJsonDocument::fromJson(q.value(2).toByteArray()).object().toVariantMap();
        if (listed || !clientOk || grab.value("protocol") == QLatin1String("usenet")) { // Usenet jobs: checkUsenet's
            m_goneSince.remove(grabId);
        } else if (!m_goneSince.contains(grabId)) {
            m_goneSince.insert(grabId, now);
        } else if (now - m_goneSince.value(grabId) > qint64(stallSeconds()) * 1000) {
            gone.append({grabId, grab});
        }
        for (const QVariant &v : torrents) {
            const QVariantMap t = v.toMap();
            if (!ids.contains(t.value("id").toString()))
                continue;
            if (t.value("progress").toDouble() >= 1 || t.value("seeds").toInt() > 0 || t.value("peers").toInt() > 0
                || t.value("state") == QLatin1String("paused")) {
                m_stalledSince.remove(grabId);
            } else if (!m_stalledSince.contains(grabId)) {
                m_stalledSince.insert(grabId, now);
            } else if (now - m_stalledSince.value(grabId) > qint64(stallSeconds()) * 1000) {
                stalled.append({grabId, t.value("id").toString(), QJsonDocument::fromJson(q.value(2).toByteArray()).object().toVariantMap()});
            }
        }
    }
    for (auto it = m_goneSince.begin(); it != m_goneSince.end();) // grabs done or failed meanwhile
        it = seen.contains(it.key()) ? std::next(it) : m_goneSince.erase(it);
    for (const auto &[grabId, grab] : gone) {
        m_goneSince.remove(grabId);
        setGrabState(grabId, QStringLiteral("failed"), tr("Its download isn't in the download client any more."));
        if (monitored(grab.value("kind").toString(), grab.value("tmdbId").toString()))
            searchMissing(grab.value("kind").toString(), grab.value("tmdbId").toString());
    }
    for (const auto &[grabId, torrent, grab] : stalled) {
        m_stalledSince.remove(grabId);
        if (downloads)
            downloads->remove(torrent, true);
        block(grab.value("release").toString(), QStringLiteral("no peers"));
        setGrabState(grabId, QStringLiteral("failed"), tr("Nobody to download from for %1 minutes: dropped for the next best.").arg(qMax(1, stallSeconds() / 60)));
        if (monitored(grab.value("kind").toString(), grab.value("tmdbId").toString()))
            searchMissing(grab.value("kind").toString(), grab.value("tmdbId").toString());
    }
}

// After an upgrade is in: the file VOA put there before for the same movie or episodes goes (one the user put there,
// or linked from their own library, is never touched).
void Indexers::replaceOld(const QVariantMap &grab, const QStringList &newFiles)
{
    auto *media = qmlEngine(this) ? qmlEngine(this)->singletonInstance<MediaLinks *>("Cinevale", "MediaLinks") : nullptr;
    if (!media || newFiles.isEmpty())
        return;
    const QString kind = grab.value("kind").toString();
    const int tmdbId = grab.value("tmdbId").toInt();
    QSet<QString> ours; // files VOA imported before
    QSqlQuery q(LibraryDb::db());
    if (q.exec(QStringLiteral("SELECT files FROM voa_grabs WHERE state = 'imported'")))
        while (q.next())
            for (const QString &f : q.value(0).toString().split(QLatin1Char('\n'), Qt::SkipEmptyParts))
                ours.insert(same(f));
    QSet<QString> fresh;
    for (const QString &f : newFiles)
        fresh.insert(same(f));
    QSet<std::pair<int, int>> replaced; // the episodes the new files are for
    for (const QVariant &v : media->files(kind, tmdbId)) {
        const QVariantMap f = v.toMap();
        if (fresh.contains(same(f.value("path").toString())))
            replaced.insert({f.value("season").toInt(), f.value("episode").toInt()});
    }
    for (const QVariant &v : media->files(kind, tmdbId)) {
        const QVariantMap f = v.toMap();
        const QString path = f.value("path").toString();
        if (fresh.contains(same(path)) || !ours.contains(same(path)))
            continue;
        if (kind == QLatin1String("tv") && !replaced.contains({f.value("season").toInt(), f.value("episode").toInt()}))
            continue;
        if (QFile::remove(path) || !QFileInfo::exists(path)) // still there (locked, read-only)? then it stays linked
            media->unlink(f.value("id").toInt());
        const QString stem = path.left(path.size() - VoaImport::extension(path).size());
        for (const QString &sub : QDir(QFileInfo(path).absolutePath()).entryList({QFileInfo(stem).fileName() + QStringLiteral(".*")}, QDir::Files))
            if (VoaImport::isSubtitle(sub))
                QFile::remove(QFileInfo(path).absoluteDir().filePath(sub));
    }
}
