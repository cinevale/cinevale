#pragma once

#include "Lifetime.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QThreadPool>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class Downloads;

// Sharing a title we have (build features "available" and "downloads"). The torrent a linked file came from (a VOA
// grab that imported it, or a torrent in Downloads that holds it) becomes an offer (ShareData.h): sent to a room by
// P2PBridge::share, or copied as a magnet outside one. A member who takes an offer without VOA gets it here as a plain
// download, remembered in library.db (shared_downloads) until its file, found by size and fingerprint, is linked to the
// title. With VOA set up, an offer goes to Indexers::grabShared instead. A pending download survives a restart.
class Sharing : public QObject
{
    Q_OBJECT
    Lifetime::Tracked m_tracked{this}; // first member, so it goes last: tasks check it (Lifetime.h)
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit Sharing(QObject *parent = nullptr);
    ~Sharing() override;

    // The offer for a title's linked file that came from a torrent (a movie: season and episode -1): ShareData's
    // fields but the title, which the page adds; or {} when none of its files did.
    Q_INVOKABLE QVariantMap offerFor(const QString &kind, int tmdbId, int season, int episode);
    // Whether a file with this fingerprint is linked here already: an offer then says so instead of offering it.
    Q_INVOKABLE bool have(const QString &hash) const;
    // The offer's magnet (its torrent's ID and name, no trackers) on the clipboard. "" when copied, else why not.
    Q_INVOKABLE QString copyMagnet(const QVariantMap &offer) const;
    // Without VOA: the offer's torrent added to Downloads, its file linked once it's there. "" when added, else why not.
    Q_INVOKABLE QString download(const QVariantMap &offer);

signals:
    void linked(const QString &title, const QString &error); // a downloaded offer: linked (error "") or why not

private:
    Downloads *downloads();
    void load(); // the pending offers, from library.db
    void check(); // Downloads changed: a finished offer's file is looked for
    void found(const QString &info, const QString &path); // a worker's answer; path "" if it wasn't in the download
    void forget(const QString &info);

    QHash<QString, QVariantMap> m_pending; // torrent ID -> offer, waiting for its download
    QSet<QString> m_looking; // torrent IDs whose files a worker is reading now
    bool m_connected = false;
    QThreadPool m_pool; // finished downloads' files read off the main thread; waited for in the destructor
};
