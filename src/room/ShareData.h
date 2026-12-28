#pragma once

#include "PeerName.h"

#include <QJsonObject>
#include <QRegularExpression>
#include <QVariantMap>

// A title shared into a room (build features "rooms" and "downloads"): which movie or episode (and its year), the
// torrent it came from, and the file in it, so another member can add the same file to their collection. IDs only, never a URL or a path
// (AGENTS.md): the TMDB IDs, the file's fingerprint (MediaLinksData::fileHash), the torrent's ID (DownloadsData::
// isTorrentId), and a name and title to show, cleaned like chat. Checked here as it's sent and as it arrives, as
// p2p/index.js checks it too (cleanShare).
namespace ShareData {

constexpr int MaxText = 200; // the name and title shown, in characters
constexpr qint64 MaxSize = qint64(1) << 50; // a petabyte: any real file is under it

inline bool hex40(const QString &s)
{
    static const QRegularExpression re(QStringLiteral("^[0-9a-f]{40}$"));
    return re.match(s).hasMatch();
}

inline bool episodeOk(const QJsonValue &v)
{
    if (!v.isDouble())
        return false;
    const double n = v.toDouble();
    return n == double(qint64(n)) && n >= -1 && n <= 9999; // -1: a movie
}

// A clean copy, or an empty map if anything's missing or wrong. A movie has season and episode -1; an episode both >= 0.
inline QVariantMap clean(const QJsonObject &o)
{
    const QString kind = o.value("kind").toString();
    if (kind != QLatin1String("movie") && kind != QLatin1String("tv"))
        return {};
    const double id = o.value("id").toDouble(-1);
    if (!o.value("id").isDouble() || id != double(qint64(id)) || id <= 0 || id >= 1e12)
        return {};
    if (!episodeOk(o.value("season")) || !episodeOk(o.value("episode")))
        return {};
    const int season = o.value("season").toInt(), episode = o.value("episode").toInt();
    if (kind == QLatin1String("movie") ? (season != -1 || episode != -1) : (season < 0 || episode < 0))
        return {};
    const QString hash = o.value("hash").toString(), info = o.value("info").toString();
    if (!hex40(hash) || !hex40(info))
        return {};
    const double size = o.value("size").toDouble(-1);
    if (!o.value("size").isDouble() || size != double(qint64(size)) || size <= 0 || size > double(MaxSize))
        return {};
    const QString name = PeerName::clean(o.value("name").toString(), MaxText);
    if (name.isEmpty())
        return {};
    const double year = o.value("year").toDouble(0); // for the names VOA files it under; 0 (none) unless it's a year
    return {{"kind", kind}, {"id", qint64(id)}, {"season", season}, {"episode", episode}, {"hash", hash}, {"info", info},
            {"name", name}, {"title", PeerName::clean(o.value("title").toString(), MaxText)}, {"size", qint64(size)},
            {"year", year == double(int(year)) && year >= 1800 && year <= 9999 ? int(year) : 0}};
}

} // namespace ShareData
