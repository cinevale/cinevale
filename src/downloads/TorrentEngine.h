#pragma once

#include "DownloadBackend.h"
#include "TorrentStream.h"

#include <QHash>
#include <QSet>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QVariantMap>
#include <memory>

namespace libtorrent {
struct session;
struct torrent_handle;
struct add_torrent_params;
} // namespace libtorrent

// The built-in torrent client (build feature "downloads"): a libtorrent session, polled once a second on the GUI
// thread (libtorrent does its work on its own threads, so nothing here blocks). Torrents and the session's state are
// saved in <home>/downloads/ (<id>.resume, session.dat), so downloads carry on after a restart; files go to the folder.
class TorrentEngine : public DownloadBackend
{
    Q_OBJECT

public:
    // libtorrent shutdowns still running once their 5 s at quit ran out: main then ends the process itself, so none of
    // libtorrent's threads runs on into the app's exit (AGENTS.md section 7).
    static int stillClosing();
    TorrentEngine(const QString &folder, const DownloadsData::Options &options, QObject *parent = nullptr);
    ~TorrentEngine() override; // saves what changed, waiting a few seconds at most

    QVariantList items() const override { return m_items; }
    QString addMagnet(const QString &magnet) override;
    QString addTorrentFile(const QByteArray &data) override;
    void pause(const QString &id) override;
    void resume(const QString &id) override;
    void remove(const QString &id, bool deleteFiles) override;
    void apply(const DownloadsData::Options &options) override;
    QVariantMap stream(const QString &id, qint64 size) override;
    void setFolder(const QString &folder) { m_folder = folder; } // for torrents added after

private:
    // A file being watched while it downloads: its stream (shared with the players reading it), and what we changed on
    // its torrent for that, put back when nobody has read it for a while (feedStreams).
    struct Watched
    {
        std::shared_ptr<TorrentStream> stream;
        QString url;
        qint64 idleSince = 0; // ms since the epoch; 0 while a player has it open
        QSet<int> asked; // pieces put at top priority for the readers (feedStreams), set back to normal once passed
        bool forced = false; // it was queued: started for watching, given back to the queue after
    };
    void feedStreams(); // each poll: the pieces readers wait for go first; streams nobody reads are let go
    void unwatch(const QString &id, Watched &w);

    QString add(libtorrent::add_torrent_params &params);
    void poll();
    void saveResume(bool all);
    void handleAlerts();
    void rebuild(); // m_items from m_status, in m_order
    static QString stateDir();

    void applyLocalLimits();

    std::unique_ptr<libtorrent::session> m_session;
    QHash<QString, libtorrent::torrent_handle> m_handles; // by id
    QHash<QString, QVariantMap> m_status; // by id: its item (libtorrent reports only what changed)
    QStringList m_order; // ids, newest first
    QSet<QString> m_stopped; // paused here for reaching a seeding limit: "done"
    QVariantList m_items;
    QString m_folder;
    DownloadsData::Options m_options;
    int m_pendingSaves = 0; // resume data asked for and not in yet
    int m_pendingAdds = 0; // torrents handed to libtorrent whose add_torrent_alert hasn't come: saved before we go
    QHash<QString, QString> m_adding; // hashes as handed to libtorrent (keyOf) -> the ID they go by, until their alert
    QHash<std::uint32_t, QString> m_idOf; // libtorrent's own ID for a torrent -> ours, for good (see idOf)
    QHash<QString, Watched> m_streams; // "<id>/<file index>"
    QHash<QString, QString> m_savePaths; // id -> where libtorrent last said it saves
    QTimer m_poll;
    QThreadPool m_writes; // resume files written off the GUI thread, one at a time, in order
    int m_ticks = 0;
};
