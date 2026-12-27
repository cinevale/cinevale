#pragma once

#include "ReleaseParser.h"
#include "VoaProfiles.h"

#include <QDate>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <algorithm>
#include <tuple>

// What VOA's automation decides (build feature "voa"), apart from the network and the database so
// it's tested in tests/voa_test.cpp: whether a release is for something wanted, and which of the candidates to grab.
namespace VoaAuto {

// A series' episodes as TMDB has them, to place releases that don't say SxxEyy: anime numbered straight through
// ("Frieren - 12"), by TMDB's "Absolute" episode group or, without one, by counting aired episodes in order (specials
// left out); and daily shows by air date.
struct EpisodeMap
{
    QHash<int, std::pair<int, int>> absolute; // straight-through number -> (season, episode)
    QHash<QDate, std::pair<int, int>> byDate;
};

struct Episode
{
    int season = 0, episode = 0;
    QDate aired;
    QString name; // its title, for file names
};

// order: the Absolute group's episodes in its order, as (season, episode); empty when TMDB has no such group.
inline EpisodeMap episodeMap(QList<Episode> episodes, const QList<std::pair<int, int>> &order)
{
    EpisodeMap m;
    std::sort(episodes.begin(), episodes.end(), [](const Episode &a, const Episode &b) { return std::tie(a.season, a.episode) < std::tie(b.season, b.episode); });
    int n = 0;
    for (const Episode &e : episodes) {
        if (e.aired.isValid())
            m.byDate.insert(e.aired, {e.season, e.episode});
        if (order.isEmpty() && e.season > 0)
            m.absolute.insert(++n, {e.season, e.episode});
    }
    for (int i = 0; i < order.size(); ++i)
        m.absolute.insert(i + 1, order[i]);
    return m;
}

// Gives a release that's numbered straight through, or by air date, its season and episodes (those in the first season
// it reaches); one already saying SxxEyy is left as it is.
inline void resolve(ReleaseParser::Parsed &p, const EpisodeMap &m)
{
    if (!p.seasons.isEmpty())
        return;
    if (p.airDate.isValid() && m.byDate.contains(p.airDate)) {
        const auto [season, episode] = m.byDate.value(p.airDate);
        p.seasons = {season};
        p.episodes = {episode};
        return;
    }
    for (const int n : std::as_const(p.absolute)) {
        if (!m.absolute.contains(n))
            continue;
        const auto [season, episode] = m.absolute.value(n);
        if (p.seasons.isEmpty())
            p.seasons = {season};
        if (season == p.seasons.first())
            p.episodes.append(episode);
    }
}

// A movie's dates from TMDB's release_dates (every country): the first showing in cinemas (types 2 limited, 3 theatrical)
// and the first release to watch at home (4 digital, 5 physical, 6 TV). Invalid when TMDB has none.
struct MovieDates
{
    QDate cinema, home;
};

inline MovieDates movieDates(const QVariantList &results)
{
    MovieDates d;
    for (const QVariant &country : results)
        for (const QVariant &r : country.toMap().value("release_dates").toList()) {
            const int type = r.toMap().value("type").toInt();
            const QDate at = QDate::fromString(r.toMap().value("release_date").toString().left(10), Qt::ISODate);
            if (!at.isValid() || type < 2 || type > 6) // 1, a premiere: not something anyone could have copied
                continue;
            QDate &slot = type <= 3 ? d.cinema : d.home;
            if (!slot.isValid() || at < slot)
                slot = at;
        }
    return d;
}

// Minimum availability, as Radarr has it: when a monitored movie may be grabbed. "announced": any time; "cinemas": from
// its first showing; "released" (the default): once it's out to watch at home, so cinema recordings aren't taken. With
// no home date known, 90 days after the cinema date stands in (Radarr's estimate); with no dates at all it's allowed,
// or an old film TMDB knows little about would never be grabbed.
inline bool available(const QString &availability, const MovieDates &d, const QDate &today)
{
    if (availability == QLatin1String("announced"))
        return true;
    const QDate home = d.home.isValid() ? d.home : d.cinema.isValid() ? d.cinema.addDays(90) : QDate();
    if (availability == QLatin1String("cinemas") && d.cinema.isValid())
        return d.cinema <= today || (home.isValid() && home <= today);
    if (availability == QLatin1String("cinemas"))
        return !home.isValid() || home <= today;
    return !home.isValid() || home <= today; // "released", and anything unknown
}

// Which episodes of a monitored series are wanted, as stored: "all" (or empty), "latest:<n>" (season n, the latest when
// it was chosen, and every season after it), or "future:<yyyy-mm-dd>" (only episodes airing from that day). Resolved
// when chosen, so "latest" and "future" don't move as time passes.
inline bool wantsEpisode(const QString &rule, int season, const QDate &aired)
{
    if (rule.startsWith(QLatin1String("latest:")))
        return season >= rule.mid(7).toInt();
    if (rule.startsWith(QLatin1String("future:"))) {
        const QDate from = QDate::fromString(rule.mid(7), Qt::ISODate);
        return from.isValid() && aired.isValid() && aired >= from;
    }
    return true;
}

// Season and episode switches set on a series' page win over its rule: an episode's own switch first, then its
// season's (episode -1), then the rule. Keys are (season, episode).
using MonitorSwitches = QHash<std::pair<int, int>, bool>;
inline bool episodeWanted(const QString &rule, const MonitorSwitches &switches, int season, int episode, const QDate &aired)
{
    if (const auto it = switches.constFind({season, episode}); it != switches.cend())
        return *it;
    if (const auto it = switches.constFind({season, -1}); it != switches.cend())
        return *it;
    return wantsEpisode(rule, season, aired);
}

// The rule a choice resolves to: "all", "latest" (the latest season with an aired episode, else the highest there is)
// or "future" (from today). Seasons are (number, aired episodes) pairs.
inline QString episodeRule(const QString &choice, const QList<std::pair<int, int>> &seasons, const QDate &today)
{
    if (choice == QLatin1String("future"))
        return QStringLiteral("future:") + today.toString(Qt::ISODate);
    if (choice != QLatin1String("latest"))
        return QStringLiteral("all");
    int latest = 0, highest = 0;
    for (const auto &[n, aired] : seasons) {
        highest = std::max(highest, n);
        if (aired > 0)
            latest = std::max(latest, n);
    }
    return QStringLiteral("latest:") + QString::number(latest > 0 ? latest : std::max(highest, 1));
}

// Something a monitored title still wants: a movie, a series' episode, or a whole season (episode -1, as a pack).
struct Item
{
    bool movie = true;
    int tmdbId = 0, year = 0, season = -1, episode = -1;
    QString title;
    QString haveQuality; // what's there now ("" nothing)
    int haveScore = 0;
    QStringList aliases; // other names it goes by (anime's romanized title)
};

// Is this release for that item? From an RSS feed (rss) a movie must name its year: feeds are full of other films with
// the same name. A season pack counts for a season; an episode (or a range holding it) for an episode.
inline bool isFor(const ReleaseParser::Parsed &p, const Item &item, bool rss)
{
    if (!ReleaseParser::sameName(p.title, item.title)
        && std::none_of(item.aliases.cbegin(), item.aliases.cend(), [&](const QString &a) { return ReleaseParser::sameName(p.title, a); }))
        return false;
    if (item.movie) {
        if (!p.seasons.isEmpty() || !p.absolute.isEmpty() || p.airDate.isValid())
            return false;
        if (p.year == 0)
            return !rss;
        return item.year == 0 || qAbs(p.year - item.year) <= 1;
    }
    if (!p.seasons.contains(item.season))
        return false;
    return item.episode < 0 ? p.fullSeason : (!p.fullSeason && p.episodes.contains(item.episode));
}

struct Candidate
{
    int index = -1; // in the caller's list
    VoaProfiles::Verdict verdict;
    int seeders = 0;
    int proper = 0;
};

// The best candidate that improves on what's there (index -1 if none): the profile's quality order, then the custom
// formats' score, then PROPER, then seeds.
inline int best(const QList<Candidate> &candidates, const VoaProfiles::Profile &profile, const Item &item)
{
    int found = -1;
    const Candidate *top = nullptr;
    for (const Candidate &c : candidates) {
        if (!VoaProfiles::improves(profile, c.verdict, item.haveQuality, item.haveScore))
            continue;
        if (!top || std::tie(c.verdict.rank, c.verdict.score, c.proper, c.seeders)
                        > std::tie(top->verdict.rank, top->verdict.score, top->proper, top->seeders)) {
            top = &c;
            found = c.index;
        }
    }
    return found;
}

} // namespace VoaAuto
