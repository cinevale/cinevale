#pragma once

#include "TorznabData.h"
#include "VoaAuto.h"
#include "VoaProfiles.h"

#include <QHash>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QDate>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <memory>
#include <functional>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class QNetworkReply;

// VOA's indexers (build feature "voa"): the user's own Prowlarr or Jackett, set up once with its address
// and API key. Its indexers are read from its API, and each is searched through its Torznab (torrents) or Newznab (Usenet)
// feed with what its caps say it takes. Results are parsed (ReleaseParser.h), matched to what was asked for, ranked,
// and a chosen one goes to the download client (Downloads). The address and key live in config.ini's [voa].
class Indexers : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString manager READ manager NOTIFY setupChanged) // the indexer manager: "prowlarr" or "jackett"
    Q_PROPERTY(QString managerName READ managerName NOTIFY setupChanged) // "Prowlarr" or "Jackett", for the UI
    Q_PROPERTY(QString prowlarrUrl READ prowlarrUrl NOTIFY setupChanged) // the manager's address, either one
    Q_PROPERTY(bool configured READ configured NOTIFY setupChanged) // an address and a key are saved
    // [{ id, name, protocol: "torrent" | "usenet", search: "how it's searched, e.g. tmdbid or q" }], enabled ones only
    Q_PROPERTY(QVariantList list READ list NOTIFY listChanged)
    Q_PROPERTY(QString problem READ problem NOTIFY listChanged) // why Prowlarr can't be used; "" when it can
    // The last search's releases, best first: [{ key, title, indexer, protocol, size, seeders, peers, age (days),
    // quality, resolution, source, codec, group, proper, seasons, episodes, fullSeason, matches, why }]
    Q_PROPERTY(QVariantList results READ results NOTIFY resultsChanged)
    Q_PROPERTY(int pending READ pending NOTIFY resultsChanged) // indexers not yet answered
    Q_PROPERTY(QStringList failures READ failures NOTIFY resultsChanged) // "Name: why", for those that failed
    // VOA's own movies and series, newest first (library.db): [{ kind: "movie" | "tv", id, added, ...FavoritesData::entry }]
    Q_PROPERTY(QVariantList titles READ titles NOTIFY titlesChanged)
#ifdef CINEVALE_REQUESTS
    // What was requested from the library (VoaRequests.cpp), newest first, each with its status: state "available",
    // "downloading" (with progress 0..1), "requested" (looking for it) or "waiting" (nothing it wants is out yet).
    Q_PROPERTY(QVariantList requests READ requests NOTIFY requestsChanged)
#endif
    // Where imports go (config.ini [voa] moviesFolder, seriesFolder); "" until set, and nothing's imported then.
    Q_PROPERTY(QString moviesFolder READ moviesFolder NOTIFY setupChanged)
    Q_PROPERTY(QString seriesFolder READ seriesFolder NOTIFY setupChanged)
    // What was grabbed and how its import went, newest first: [{ release, title, kind, season, episode, protocol, state:
    // "downloading" | "importing" | "imported" | "failed", message, files: [paths in the library] }]
    Q_PROPERTY(QVariantList imports READ imports NOTIFY importsChanged)
    // Quality profiles and custom formats (VoaProfiles.h; <home>/voa-profiles.json), as maps for Settings:
    // profiles [{ name, allowed, cutoff, upgrades, scores: { format: score }, minScore, cutoffScore }],
    // formats [{ name, specs: [{ type, value, negate, required }] }]; qualities: every quality, worst first.
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY profilesChanged)
    Q_PROPERTY(QVariantList formats READ formats NOTIFY profilesChanged)
    Q_PROPERTY(QStringList qualities READ qualities CONSTANT)
    // What the automation did last ("RSS checked at 10:02: grabbed 2"), for the page.
    Q_PROPERTY(QString automation READ automation NOTIFY automationChanged)
#ifdef CINEVALE_USENET
    // The user's Usenet client (build feature "usenet", VoaUsenet.cpp): "" none, "sabnzbd" or "nzbget"; NZB releases go to it.
    Q_PROPERTY(QString usenetClient READ usenetClient NOTIFY setupChanged)
    Q_PROPERTY(QString usenetUrl READ usenetUrl NOTIFY setupChanged)
    Q_PROPERTY(QString usenetUser READ usenetUser NOTIFY setupChanged)
    Q_PROPERTY(QString usenetProblem READ usenetProblem NOTIFY usenetChanged) // why it can't be reached; "" when it can
#endif

public:
    explicit Indexers(QObject *parent = nullptr);
    ~Indexers() override; // stops a copy in progress and waits for it

    QString prowlarrUrl() const { return m_base.toString(); }
    QString manager() const { return m_jackett ? QStringLiteral("jackett") : QStringLiteral("prowlarr"); }
    QString managerName() const { return m_jackett ? QStringLiteral("Jackett") : QStringLiteral("Prowlarr"); }
    bool configured() const { return m_base.isValid() && !m_key.isEmpty(); }
    QVariantList list() const;
    QString problem() const { return m_problem; }
    QVariantList results() const { return m_results; }
    int pending() const { return m_pending; }
    QStringList failures() const { return m_failures; }
    QVariantList titles() const { return m_titles; }
    QString moviesFolder() const { return m_moviesFolder; }
    QString seriesFolder() const { return m_seriesFolder; }
    QVariantList imports() const;
    QVariantList profiles() const;
    QVariantList formats() const;
    QStringList qualities() const { return VoaProfiles::qualities(); }
    // Save edited profiles and formats (as the properties give them), checked as the file is; "" when saved.
    Q_INVOKABLE QString saveProfiles(const QVariantList &profiles, const QVariantList &formats);
    // A title's profile (by name; the first profile when it has none) and whether it's monitored (stage 4b).
    Q_INVOKABLE QString profileOf(const QString &kind, const QString &id) const;
    Q_INVOKABLE void setProfile(const QString &kind, const QString &id, const QString &profile);
    // Monitored titles (on by default when added) are grabbed and upgraded by themselves (VoaAuto.cpp).
    Q_INVOKABLE bool monitored(const QString &kind, const QString &id) const;
    Q_INVOKABLE void setMonitored(const QString &kind, const QString &id, bool on);
    Q_INVOKABLE void searchMissing(const QString &kind, const QString &id); // look for what it still wants, now
    // The backlog: every 10 minutes the monitored title searched longest ago (a day ago at least) is searched again,
    // so what a new-releases feed never shows (an old release, a season out before it was added) is found too.
    Q_INVOKABLE void backlogStep();
    // A series is anime (numbered straight through, searched by that number too): set here, else guessed from TMDB
    // (Animation, from Japan) once its episodes are in; prepareSeries() fetches them (monitorChanged when it has).
    Q_INVOKABLE bool isAnime(const QString &id) const;
    Q_INVOKABLE void setAnime(const QString &id, bool on);
    // A movie's minimum availability: "announced", "cinemas" or "released" (the default), as Radarr has it
    // (VoaAuto::available); and whether it has reached it, from TMDB's release dates once loaded.
    Q_INVOKABLE QString availabilityOf(const QString &id) const;
    Q_INVOKABLE void setAvailability(const QString &id, const QString &availability);
    Q_INVOKABLE bool released(const QString &id) const;
    Q_INVOKABLE void prepareMovie(const QString &id) { loadMovie(id.toInt(), [] {}); } // its dates (monitorChanged when in)
    // Which episodes of a monitored series are wanted: "all", "latest" (its latest season and those after) or "future"
    // (only what airs from the day it's set), as Sonarr has it (VoaAuto::wantsEpisode). Setting it loads the series'
    // seasons first, to know which is the latest, then searches for what it wants now.
    Q_INVOKABLE QString episodesOf(const QString &id) const;
    Q_INVOKABLE void setEpisodes(const QString &id, const QString &choice);
    // A series' seasons for its page, each { season, monitored: "on" | "off" | "partly", have, aired, episodes: [{ episode,
    // name, aired, monitored, status: "downloaded" | "downloading" | "missing" | "unaired", quality }] }, newest season
    // first. Its episodes must be loaded (prepareSeries; monitorChanged when they are). Switching a season or an
    // episode wins over the series' rule (VoaAuto::episodeWanted); choosing all/latest/future clears the switches.
    Q_INVOKABLE QVariantList seasonsOf(const QString &id);
    Q_INVOKABLE void setSeasonMonitored(const QString &id, int season, bool on);
    Q_INVOKABLE void setEpisodeMonitored(const QString &id, int season, int episode, bool on);
    // What VOA's page shows (VoaViews.cpp). A title's files ({ path, name, size, season, episode, quality, missing }); its
    // history, newest first ({ release, state, message, added, season, episode, quality, blocked }); unblock lets a
    // failed release be grabbed again.
    Q_INVOKABLE QVariantList filesOf(const QString &kind, const QString &id) const;
    Q_INVOKABLE QVariantList historyOf(const QString &kind, const QString &id) const;
    Q_INVOKABLE void unblock(const QString &release);
    // Wanted, across the library: each item still missing ("missing") or below its profile's cutoff ("cutoff"), as
    // { kind, id, title, year, season, episode, why, quality }. Calendar: what airs or comes out in the next days, from
    // the dates loaded (prepareCalendar loads them for every monitored title; monitorChanged as they come in).
    Q_INVOKABLE QVariantList wanted();
    // Each title's line on VOA's grid, by "kind/id": { monitored, waiting (a movie not out yet for its minimum
    // availability), quality (a movie's best file), have (a movie's files, a series' episodes with a file; aired ones
    // once its episodes are loaded), aired (a series' aired episodes; -1 until loaded) }. A few queries for the whole
    // list, and no file checks: the title's page (filesOf) says which files are missing.
    Q_INVOKABLE QVariantMap overview() const;
    Q_INVOKABLE QVariantList calendar(int days = 30) const;
    Q_INVOKABLE void prepareCalendar();
    // Every monitored title still missing something, searched one at a time 20 s apart so indexers' limits hold.
    Q_INVOKABLE void searchAllMissing();
    Q_PROPERTY(int searchAllLeft READ searchAllLeft NOTIFY searchAllChanged) // titles still to search
    int searchAllLeft() const { return int(m_searchAll.size()); }
#ifdef CINEVALE_REQUESTS
    // A request from a title page: added to VOA with the requests profile, a series with which episodes (all, latest,
    // future), searched at once and monitored. Cancel takes it off VOA's list; files and downloads stay.
    Q_INVOKABLE void request(const QString &kind, const QString &id, const QVariantMap &info, const QString &episodes = QStringLiteral("all"));
    Q_INVOKABLE void cancelRequest(const QString &kind, const QString &id);
    QVariantList requests() const { return m_requests; }
    Q_INVOKABLE QVariantMap requestStatus(const QString &kind, const QString &id) const; // {} when not requested
    Q_INVOKABLE QString requestProfile(const QString &kind) const; // Settings: the profile requests get
    Q_INVOKABLE QString setRequestProfile(const QString &kind, const QString &profile); // "" saved, else why not
#endif
    Q_INVOKABLE void prepareSeries(const QString &id);
    // Names releases use that TMDB doesn't know (a fansub group's romanization), one per line: matched like its title.
    Q_INVOKABLE QString otherNames(const QString &kind, const QString &id) const;
    Q_INVOKABLE void setOtherNames(const QString &kind, const QString &id, const QString &names);
    Q_INVOKABLE void rssSync(); // read the indexers' newest releases for anything wanted (every 15 minutes anyway)
    QString automation() const { return m_automation; }
#ifdef CINEVALE_USENET
    QString usenetClient() const { return m_usenet.client; }
    QString usenetUrl() const { return m_usenet.url.toString(); }
    QString usenetUser() const { return m_usenet.user; }
    QString usenetProblem() const { return m_usenet.problem; }
    // client "" (none), "sabnzbd" (secret: its API key) or "nzbget" (user and secret: its login); secret "" keeps the
    // saved one. "" when it can try (and it's tested at once: usenetProblem).
    Q_INVOKABLE QString setupUsenet(const QString &client, const QString &url, const QString &user, const QString &secret);
#endif
    Q_INVOKABLE QString setFolder(const QString &kind, const QUrl &folder); // kind "movie" or "tv"; "" when saved, else why not
    // An existing library: what's in the Movies (kind "movie") or Series folder, by folder: [{ path, title, year,
    // files: [{ path, season, episode }] }], for the page to match to TMDB.
    Q_INVOKABLE QVariantList scan(const QString &kind) const;
    // The same, off the GUI thread: answered by scanned(kind, entries). The page uses this one.
    Q_INVOKABLE void scanLater(const QString &kind);
    // Link a scanned folder's files to a TMDB title where they are (nothing moves), and add it to VOA's list.
    Q_INVOKABLE int linkExisting(const QString &kind, const QString &id, const QVariantMap &info, const QVariantList &files);
    Q_INVOKABLE bool sameTitle(const QString &a, const QString &b) const; // ReleaseParser::normalize
    // Bind through titles: Indexers.titles.length >= 0 && Indexers.has(...)
    Q_INVOKABLE bool has(const QString &kind, const QString &id) const;
    Q_INVOKABLE void add(const QString &kind, const QString &id, const QVariantMap &info);
    // A title shared in a room (ShareData.h): onto the list (unmonitored if new) and that very torrent grabbed, so the
    // file filed and linked is the one the room shares. "" when sent to the client, else why not.
    Q_INVOKABLE QString grabShared(const QVariantMap &offer);
    Q_INVOKABLE void remove(const QString &kind, const QString &id);

    // Save the indexer manager ("prowlarr" or "jackett"), its address and key (key "" keeps the saved one, for the same
    // manager) and read its indexers. "" if it can try.
    Q_INVOKABLE QString setup(const QString &url, const QString &key, const QString &manager = QStringLiteral("prowlarr"));
    Q_INVOKABLE void refresh(); // the indexer list and their caps, again
    // A movie (its TMDB and IMDb IDs where known), or a series' episode (episode -1: the whole season, as packs).
    // aliases: other names it goes by (TMDB's original and alternative titles), which count as a match too.
    Q_INVOKABLE void searchMovie(int tmdbId, const QString &imdbId, const QString &title, int year, const QStringList &aliases = {});
    Q_INVOKABLE void searchEpisode(int tmdbId, int tvdbId, const QString &title, int season, int episode,
                                   const QStringList &aliases = {});
    Q_INVOKABLE void cancel();
    // Send a result (its key) to the download client. "" when it's on its way, else why not.
    // context: what the page knows that a file name needs, for a series { year, episodeNames: { "<episode>": "<name>" } }.
    Q_INVOKABLE QString grab(const QString &key, const QVariantMap &context = {});

signals:
    void setupChanged();
    void listChanged();
    void resultsChanged();
    void titlesChanged();
    void searchAllChanged();
#ifdef CINEVALE_REQUESTS
    void requestsChanged();
#endif
    void importsChanged();
    void profilesChanged();
    void monitorChanged(); // a title's profile or monitoring
    void automationChanged();
#ifdef CINEVALE_USENET
    void usenetChanged();
#endif
    void grabbed(const QString &title, const QString &error); // after grab(): error "" when the client took it
    void scanned(const QString &kind, const QVariantList &entries); // after scanLater()

private:
    bool addTitle(const QString &kind, const QString &id, const QVariantMap &info);
    struct Indexer
    {
        int id = 0;
        QString name, protocol;
        QString path; // its Torznab endpoint, relative to m_base: Prowlarr's "<id>/api", Jackett's "api/v2.0/indexers/<id>/results/torznab/api"
        TorznabData::Caps caps;
        bool capsKnown = false;
    };
    struct Wanted
    {
        bool movie = true;
        int tmdbId = 0, tvdbId = 0, year = 0, season = -1, episode = -1;
        QString imdbId, title;
        QStringList aliases;
        int absolute = 0; // an anime episode's straight-through number, searched for too
        bool anime = false;
    };
    QNetworkReply *get(const QUrl &url, bool apiKeyHeader);
    void start(const Wanted &wanted);
    QUrl searchUrl(const Indexer &indexer, const Wanted &wanted) const;
    QList<QUrl> searchUrls(const Indexer &indexer, const Wanted &wanted) const; // with an anime's extra searches
    Wanted withSeries(Wanted w) const; // an anime episode's number, and its other names, from what's known of it
    VoaAuto::EpisodeMap episodeMap(int tmdbId) const;
    void take(const Indexer &indexer, const QByteArray &xml);
    void rank();
    void sendToClient(const QString &title, const QString &magnet, const QByteArray &torrent, const QVariantMap &grab);
    QString grabRelease(const TorznabData::Release &r, const Wanted &wanted, const QVariantMap &context);
    // Automation (VoaAuto.cpp)
    using Found = QList<std::pair<TorznabData::Release, QString>>; // release, indexer
    void runSearch(const Wanted &w, std::function<void(const Found &)> done);
    QList<VoaAuto::Item> wantedItems(const QString &kind = {}, const QString &id = {});
    QHash<QString, std::pair<QString, int>> importedQualities() const;
    QHash<std::pair<int, int>, std::pair<QString, int>> haveAll(const QString &kind, int tmdbId,
                                                                 const QHash<QString, std::pair<QString, int>> &imported) const;
    int decide(const Found &found, const QList<VoaAuto::Item> &items, bool rss);
    QList<QVariantMap> inFlight() const;
    static bool busy(const VoaAuto::Item &item, const QList<QVariantMap> &inFlight);
    bool blocked(const QString &release) const;
    void block(const QString &release, const QString &reason);
    void loadEpisodes(int tmdbId, std::function<void()> then);
    void checkStalled(const QVariantList &torrents);
    void replaceOld(const QVariantMap &grab, const QStringList &newFiles);
    void setAutomation(const QString &line);
#ifdef CINEVALE_USENET
    // Usenet (VoaUsenet.cpp)
    // SABnzbd: its api with these query items (and an .nzb to upload); NZBGet: this JSON-RPC method and params.
    QNetworkReply *usenetCall(const QList<std::pair<QString, QString>> &sab, const QString &method, const QJsonArray &params,
                              const QByteArray &nzb = {}, const QString &name = {});
    void testUsenet(); // sets usenetProblem
    void sendNzb(const QString &title, const QByteArray &nzb, const QVariantMap &grab);
    void checkUsenet();
#endif
    // A reply's error for the user: Qt's text has the URL, and the manager's and SABnzbd's URLs carry their keys.
    QString errorOf(QNetworkReply *reply) const;
    QString savedNot() const;
    void fetchTorrent(const QUrl &url, const QString &title, const QVariantMap &grab, int hops);
    void watchDownloads();
    void checkDownloads();
    void import(qint64 grabId, const QVariantMap &grab, const QString &path);
    void finishImport(qint64 grabId, const QVariantMap &grab, const QStringList &files, const QVariantList &links, const QString &error,
                      bool clash);
    void setGrabState(qint64 grabId, const QString &state, const QString &message, const QStringList &files = {});

    QNetworkAccessManager m_net;
    // Imports copy here, one at a time, off the shared pool: a copy can take minutes (audit THR-4, THR-5). At quit the
    // copy stops (m_stopImports) and is imported again at the next start.
    QThreadPool m_imports;
    QThreadPool m_scans; // scanLater's folder walks
    bool m_checkingDownloads = false; // checkDownloads is running (it mustn't re-enter itself)
    struct Ranked { QVariantMap map; bool matches; bool seeded; int quality; int score; int proper; int seeders; qint64 size; };
    QHash<QString, Ranked> m_ranked; // rank()'s row for each release of this search, by key
    mutable QVariantList m_imports50; // imports(), as last read
    mutable bool m_importsFresh = false; // and still true
    // voa_grabs changed: imports() reads it again, and QML hears so. Not a slot on importsChanged: QML bindings are
    // told before any slot runs, and would read the old list.
    void importsTouched()
    {
        m_importsFresh = false;
        emit importsChanged();
    }
    std::shared_ptr<std::atomic<bool>> m_stopImports = std::make_shared<std::atomic<bool>>(false);
    QUrl m_base;
    QString m_key, m_problem;
    bool m_jackett = false; // the indexer manager is Jackett (torrents only), not Prowlarr
    QList<Indexer> m_indexers;
    Wanted m_wanted;
    int m_generation = 0; // a newer search drops answers to an older one
    QList<QPointer<QNetworkReply>> m_inFlight;
    QHash<QString, std::pair<TorznabData::Release, QString>> m_releases; // key -> (release, indexer name)
    QVariantList m_results;
    int m_pending = 0;
    QStringList m_failures;
    QVariantList m_titles;
    QString m_moviesFolder, m_seriesFolder;
    VoaProfiles::Set m_profiles;
    QVariantMap m_context; // the page's, for the grab on its way
    bool m_watching = false;
    struct Series
    {
        qint64 at = 0; // fetched
        QList<VoaAuto::Episode> episodes;
        QList<std::pair<int, int>> absolute; // TMDB's Absolute episode group, in order; empty without one
        QStringList aliases; // its other titles
        bool animeGuess = false; // Animation, from Japan
    };
    QHash<int, Series> m_series; // from TMDB, kept 12 hours
    struct Movie
    {
        qint64 at = 0; // fetched
        VoaAuto::MovieDates dates;
    };
    QHash<int, Movie> m_movies; // release dates from TMDB, kept 12 hours
    void loadMovie(int tmdbId, std::function<void()> then); // its release dates (minimum availability), then then
    bool saveEpisodeRule(const QString &id, const QString &choice); // the series must be loaded; true when saved
    QHash<QString, VoaAuto::MonitorSwitches> monitorSwitches(const QString &id = {}) const; // series id -> its switches
#ifdef CINEVALE_REQUESTS
    void refreshRequests(); // m_requests again, at most every 2 s (Downloads changes about every second)
    void buildRequests();
    QVariantList m_requests;
    QHash<QString, QVariantMap> m_requestStatus; // "kind/id" -> its status, for the buttons
    QHash<QString, double> m_progress; // torrent id -> progress, from the last downloads check
    QTimer m_requestsLater;
#endif
    QHash<qint64, qint64> m_stalledSince; // grab -> when its torrent last had nobody to download from
    QHash<qint64, qint64> m_goneSince; // grab -> since when its torrent hasn't been in the client's list
#ifdef CINEVALE_USENET
    struct Usenet { QString client, user, secret, problem; QUrl url; bool checking = false; qint64 lastCheck = 0; } m_usenet;
#endif
    QTimer m_rss, m_tick; // tick: downloads checked though nothing changed (a stalled one doesn't)
    QTimer m_backlog;
    QList<std::pair<QString, QString>> m_searchAll; // (kind, id) still to search for Search all missing
    QTimer m_searchAllTimer;
    void searchAllStep(); // the next title for Search all missing
    QString m_automation;
};
