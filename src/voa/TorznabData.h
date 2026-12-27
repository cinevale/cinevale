#pragma once

#include "DownloadsData.h"

#include <QDateTime>
#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QXmlStreamReader>

// Reading Torznab and Newznab answers (build feature "voa"): an indexer's caps and its search results, as Prowlarr
// serves them at <base>/<indexer id>/api. Everything in them is untrusted: sizes are capped, hashes and magnets
// checked, and download links only ever point back at the user's own Prowlarr or Jackett (downloadUrl). Tested in
// tests/voa_test.cpp.
namespace TorznabData {

constexpr int MaxItems = 1000; // per answer
constexpr int MaxText = 512; // a title or name

// Which searches an indexer offers and with what (Torznab's supportedParams): empty when that search isn't there.
struct Caps
{
    QStringList search, tv, movie;
    QString error; // the indexer's own <error description=...>, or why the answer couldn't be read
};

struct Release
{
    QString title, guid, link, magnet, infoHash, comments;
    qint64 size = 0;
    int seeders = -1, peers = -1; // -1: not given (Usenet has neither)
    int grabs = -1;
    QDateTime published;
    QList<int> categories;
    bool nzb = false; // a Usenet release: link is the .nzb
};

struct Results
{
    QList<Release> items;
    QString error;
};

inline QString capped(const QString &text) { return text.simplified().left(MaxText); }

// A v1 info hash, as 40 lower-case hex digits, from hex or base32; "" if it's neither.
inline QString infoHash(const QString &text)
{
    static const QRegularExpression hex(QStringLiteral("^[0-9a-fA-F]{40}$")), base32(QStringLiteral("^[A-Za-z2-7]{32}$"));
    if (hex.match(text).hasMatch())
        return text.toLower();
    if (!base32.match(text).hasMatch())
        return {};
    QByteArray out;
    quint64 buffer = 0;
    int bits = 0;
    for (const QChar c : text.toUpper()) {
        const int v = c >= u'A' && c <= u'Z' ? c.unicode() - u'A' : c.unicode() - u'2' + 26;
        buffer = (buffer << 5) | quint64(v);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            out.append(char((buffer >> bits) & 0xff));
        }
    }
    return QString::fromLatin1(out.toHex());
}

inline Caps parseCaps(const QByteArray &xml)
{
    Caps caps;
    QXmlStreamReader r(xml);
    while (!r.atEnd()) {
        r.readNext();
        if (!r.isStartElement())
            continue;
        const auto name = r.name();
        if (name == QLatin1String("error")) {
            caps.error = capped(r.attributes().value("description").toString());
            return caps;
        }
        if (name == QLatin1String("search") || name == QLatin1String("tv-search") || name == QLatin1String("movie-search")) {
            QStringList params;
            if (r.attributes().value("available") == QLatin1String("yes"))
                params = r.attributes().value("supportedParams").toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
            (name == QLatin1String("search") ? caps.search : name == QLatin1String("tv-search") ? caps.tv : caps.movie) = params;
        }
    }
    if (r.hasError() && caps.search.isEmpty() && caps.tv.isEmpty() && caps.movie.isEmpty())
        caps.error = QStringLiteral("not a Torznab answer");
    return caps;
}

// Jackett's configured indexers (its "all" endpoint, t=indexers): their ids, which go into URL paths, so only plain ones
// are kept. error: Jackett's own <error description=...> (a wrong key), or why the answer couldn't be read.
struct JackettIndexer
{
    QString id, title;
};
inline QList<JackettIndexer> parseIndexers(const QByteArray &xml, QString *error)
{
    static const QRegularExpression plainId(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,63}$"));
    QList<JackettIndexer> out;
    bool list = false; // an <indexers> answer at all (a login page is XML too)
    QXmlStreamReader r(xml);
    while (!r.atEnd()) {
        r.readNext();
        if (!r.isStartElement())
            continue;
        list = list || r.name() == QLatin1String("indexers");
        if (r.name() == QLatin1String("error")) {
            *error = capped(r.attributes().value("description").toString());
            return {};
        }
        if (r.name() != QLatin1String("indexer") || r.attributes().value("configured") == QLatin1String("false"))
            continue;
        const QString id = r.attributes().value("id").toString();
        QString title;
        while (r.readNextStartElement()) { // its children: <title>, <caps>...
            if (r.name() == QLatin1String("title"))
                title = capped(r.readElementText().simplified());
            else
                r.skipCurrentElement();
        }
        if (plainId.match(id).hasMatch() && id != QLatin1String("all") && out.size() < 500)
            out.append({id, title.isEmpty() ? id : title});
    }
    if ((r.hasError() || !list) && out.isEmpty())
        *error = QStringLiteral("not a Torznab answer");
    return out;
}

inline Results parseResults(const QByteArray &xml)
{
    Results out;
    QXmlStreamReader r(xml);
    Release item;
    bool inItem = false;
    while (!r.atEnd()) {
        r.readNext();
        if (r.isEndElement() && r.name() == QLatin1String("item")) {
            inItem = false;
            if (!item.title.isEmpty() && out.items.size() < MaxItems)
                out.items.append(item);
            continue;
        }
        if (!r.isStartElement())
            continue;
        const auto name = r.name();
        if (name == QLatin1String("error")) {
            out.error = capped(r.attributes().value("description").toString());
            return out;
        }
        if (name == QLatin1String("item")) {
            item = Release();
            inItem = true;
            continue;
        }
        if (!inItem)
            continue;
        if (name == QLatin1String("title"))
            item.title = capped(r.readElementText());
        else if (name == QLatin1String("guid"))
            item.guid = r.readElementText().trimmed().left(DownloadsData::MaxMagnet);
        else if (name == QLatin1String("link"))
            item.link = r.readElementText().trimmed().left(DownloadsData::MaxMagnet);
        else if (name == QLatin1String("comments"))
            item.comments = r.readElementText().trimmed().left(MaxText * 2);
        else if (name == QLatin1String("size"))
            item.size = qMax<qint64>(0, r.readElementText().toLongLong());
        else if (name == QLatin1String("pubDate"))
            item.published = QDateTime::fromString(r.readElementText().trimmed(), Qt::RFC2822Date);
        else if (name == QLatin1String("category"))
            item.categories.append(r.readElementText().toInt());
        else if (name == QLatin1String("enclosure")) {
            item.nzb = r.attributes().value("type") == QLatin1String("application/x-nzb");
            if (item.link.isEmpty())
                item.link = r.attributes().value("url").toString().left(DownloadsData::MaxMagnet);
        } else if (name == QLatin1String("attr")) { // torznab:attr / newznab:attr
            const QString key = r.attributes().value("name").toString(), value = r.attributes().value("value").toString();
            if (key == QLatin1String("seeders"))
                item.seeders = qMax(0, value.toInt());
            else if (key == QLatin1String("peers"))
                item.peers = qMax(0, value.toInt());
            else if (key == QLatin1String("grabs"))
                item.grabs = qMax(0, value.toInt());
            else if (key == QLatin1String("infohash"))
                item.infoHash = infoHash(value);
            else if (key == QLatin1String("magneturl") && DownloadsData::isMagnet(value))
                item.magnet = value;
            else if (key == QLatin1String("size") && item.size == 0)
                item.size = qMax<qint64>(0, value.toLongLong());
        }
    }
    if (r.hasError() && r.error() != QXmlStreamReader::PrematureEndOfDocumentError && out.items.isEmpty())
        out.error = QStringLiteral("not a Torznab answer");
    return out;
}

// The magnet to hand the download client: the indexer's own, the guid if it's one, else one made from the info hash
// (the DHT finds its peers). "" when there's none and the .torrent must be fetched (downloadUrl).
inline QString magnetFor(const Release &r)
{
    if (!r.magnet.isEmpty())
        return r.magnet;
    if (DownloadsData::isMagnet(r.guid))
        return r.guid;
    if (!r.infoHash.isEmpty())
        return QStringLiteral("magnet:?xt=urn:btih:%1&dn=%2").arg(r.infoHash, QString::fromUtf8(QUrl::toPercentEncoding(r.title)));
    return {};
}

// The indexer manager's download link for a release (Prowlarr's <base>/<id>/download?..., Jackett's
// <base>/dl/<indexer>/?...), rebuilt on the address the user set up: the answer's own host may be how it saw itself
// (localhost), and a result must not send us anywhere else.
inline QUrl downloadUrl(const QUrl &base, const QString &link)
{
    const QUrl given(link);
    static const QRegularExpression prowlarr(QStringLiteral("/(\\d+)/download$")), jackett(QStringLiteral("/dl/([a-z0-9][a-z0-9._-]{0,63})/?$"));
    const auto p = prowlarr.match(given.path());
    const auto j = jackett.match(given.path());
    if (!given.isValid() || !(p.hasMatch() || j.hasMatch()) || !(given.scheme() == "http" || given.scheme() == "https"))
        return {};
    QUrl url = base.resolved(QUrl(p.hasMatch() ? p.captured(1) + QStringLiteral("/download") : QStringLiteral("dl/%1/").arg(j.captured(1))));
    url.setQuery(given.query(QUrl::FullyEncoded), QUrl::StrictMode);
    return url;
}

} // namespace TorznabData
