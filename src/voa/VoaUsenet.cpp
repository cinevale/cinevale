#include "Indexers.h"
#include "ReplyCap.h"
#include "AppHome.h"
#include "LibraryDb.h"
#include "VoaUsenet.h"

#include <QDateTime>

#include <QHostInfo>
#include <QHttpMultiPart>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSettings>
#include <QSqlQuery>
#include <QUrlQuery>

// VOA's Usenet half (idea.md §7e stage 5): NZB releases go to the user's SABnzbd or NZBGet, and what they finish is
// imported like a torrent. OpenRave has no Usenet client of its own.

QString Indexers::setupUsenet(const QString &client, const QString &url, const QString &user, const QString &secret)
{
    QSettings s(AppHome::configFile(), QSettings::IniFormat);
    if (client.isEmpty()) {
        m_usenet = {};
        for (const char *k : {"voa/usenetClient", "voa/usenetUrl", "voa/usenetUser", "voa/usenetSecret"})
            s.remove(k);
        emit setupChanged();
        emit usenetChanged();
        return {};
    }
    if (!(client == QLatin1String("sabnzbd") || client == QLatin1String("nzbget")))
        return tr("Pick SABnzbd or NZBGet.");
    QUrl base = QUrl::fromUserInput(url.trimmed());
    if (!(base.scheme() == "http" || base.scheme() == "https") || base.host().isEmpty())
        return client == QLatin1String("sabnzbd") ? tr("Enter SABnzbd's address, like http://localhost:8080.")
                                                  : tr("Enter NZBGet's address, like http://localhost:6789.");
    // VOA imports what the client saves, so it must save on this computer (no remote path mappings).
    if (!VoaUsenet::isLocal(base, QHostInfo::localHostName()))
        return tr("VOA needs the Usenet client on this computer, so it can import what it saves: use an address like http://localhost:%1.")
            .arg(client == QLatin1String("sabnzbd") ? 8080 : 6789);
    const QString k = secret.trimmed(), u = user.trimmed();
    static const QRegularExpression sabKey(QStringLiteral("^[A-Za-z0-9]{16,64}$"));
    static const QRegularExpression plain(QStringLiteral("^[^\\x00-\\x1f\\x7f]{0,200}$")); // no line breaks: it goes in a header
    const bool keep = k.isEmpty() && m_usenet.client == client && !m_usenet.secret.isEmpty();
    if (client == QLatin1String("sabnzbd") && !keep && !sabKey.match(k).hasMatch())
        return tr("Paste SABnzbd's API key, from its Config → General.");
    if (!plain.match(u).hasMatch() || !plain.match(k).hasMatch() || u.contains(QLatin1Char(':')))
        return tr("That user name or password has characters NZBGet doesn't take.");
    if (!base.path().endsWith(QLatin1Char('/')))
        base.setPath(base.path() + QLatin1Char('/'));
    m_usenet.client = client;
    m_usenet.url = base;
    m_usenet.user = client == QLatin1String("nzbget") ? u : QString();
    if (!keep)
        m_usenet.secret = k;
    s.setValue("voa/usenetClient", client);
    s.setValue("voa/usenetUrl", base.toString());
    s.setValue("voa/usenetUser", m_usenet.user);
    s.setValue("voa/usenetSecret", m_usenet.secret); // config.ini is owner-only (AppHome), like the Prowlarr key
    s.sync();
    emit setupChanged();
    testUsenet(); // tried at once, so Settings can say whether it's reachable
    return s.status() == QSettings::NoError ? QString() : savedNot();
}

void Indexers::testUsenet()
{
    if (m_usenet.client.isEmpty())
        return;
    QNetworkReply *reply = m_usenet.client == QLatin1String("sabnzbd") ? usenetCall({{"mode", "queue"}, {"limit", "1"}}, {}, {})
                                                                         : usenetCall({}, QStringLiteral("version"), {});
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QJsonObject o = QJsonDocument::fromJson(reply->readAll()).object();
        const bool ok = reply->error() == QNetworkReply::NoError && (o.contains("queue") || o.contains("result"));
        m_usenet.problem = ok ? QString()
                         : reply->error() == QNetworkReply::NoError || reply->error() == QNetworkReply::AuthenticationRequiredError
                               || reply->error() == QNetworkReply::ContentAccessDenied // "API Key Incorrect", as text or a 403
                             ? tr("%1 turned the login or API key down.").arg(m_usenet.client == "sabnzbd" ? "SABnzbd" : "NZBGet")
                             : tr("Can't reach %1: %2").arg(m_usenet.client == "sabnzbd" ? "SABnzbd" : "NZBGet", errorOf(reply));
        emit usenetChanged();
    });
}

constexpr qint64 MaxUsenetAnswer = 16 * 1024 * 1024; // what checkUsenet reads at most

QNetworkReply *Indexers::usenetCall(const QList<std::pair<QString, QString>> &sab, const QString &method, const QJsonArray &params,
                                    const QByteArray &nzb, const QString &name)
{
    if (m_usenet.client == QLatin1String("sabnzbd")) {
        QUrl url = m_usenet.url.resolved(QUrl(QStringLiteral("api")));
        QUrlQuery q;
        for (const auto &[k, v] : sab)
            q.addQueryItem(k, QString::fromUtf8(QUrl::toPercentEncoding(v)));
        q.addQueryItem(QStringLiteral("output"), QStringLiteral("json"));
        q.addQueryItem(QStringLiteral("apikey"), m_usenet.secret); // the URL carries the key: never logged or shown
        url.setQuery(q);
        QNetworkRequest request(url);
        request.setTransferTimeout(30000);
        if (nzb.isEmpty())
            return capped(m_net.get(request), MaxUsenetAnswer);
        auto *form = new QHttpMultiPart(QHttpMultiPart::FormDataType);
        QHttpPart part;
        QString file = name;
        file.remove(QRegularExpression(QStringLiteral("[\"\\\\\\r\\n]")));
        part.setHeader(QNetworkRequest::ContentDispositionHeader, QStringLiteral("form-data; name=\"name\"; filename=\"%1.nzb\"").arg(file.left(200)));
        part.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-nzb"));
        part.setBody(nzb);
        form->append(part);
        QNetworkReply *reply = capped(m_net.post(request, form), MaxUsenetAnswer);
        form->setParent(reply);
        return reply;
    }
    QNetworkRequest request(m_usenet.url.resolved(QUrl(QStringLiteral("jsonrpc"))));
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Basic " + (m_usenet.user + QLatin1Char(':') + m_usenet.secret).toUtf8().toBase64());
    return capped(m_net.post(request, QJsonDocument(QJsonObject{{"method", method}, {"params", params}}).toJson(QJsonDocument::Compact)),
                  MaxUsenetAnswer);
}

void Indexers::sendNzb(const QString &title, const QByteArray &nzb, const QVariantMap &grab)
{
    const bool sab = m_usenet.client == QLatin1String("sabnzbd");
    // NZBGet's append: name, content, category, priority, add to top, paused, dupe key, dupe score, dupe mode, post-processing.
    QNetworkReply *reply = sab ? usenetCall({{"mode", "addfile"}, {"nzbname", title}}, {}, {}, nzb, title)
                               : usenetCall({}, QStringLiteral("append"),
                                            {title + QStringLiteral(".nzb"), QString::fromLatin1(nzb.toBase64()), QString(), 0, false, false,
                                             QString(), 0, QStringLiteral("SCORE"), QJsonArray()});
    connect(reply, &QNetworkReply::finished, this, [this, reply, title, grab, sab] {
        reply->deleteLater();
        const QByteArray body = reply->read(1024 * 1024);
        const QString job = sab ? VoaUsenet::sabAdded(body) : VoaUsenet::nzbgetAdded(body);
        if (job.isEmpty())
            return emit grabbed(title, tr("%1 didn't take the NZB: %2").arg(sab ? "SABnzbd" : "NZBGet",
                                                                          reply->error() != QNetworkReply::NoError ? errorOf(reply) : tr("it said no")));
        QSqlQuery q(LibraryDb::db()); // remembered, to import it once it's downloaded
        q.prepare(QStringLiteral("INSERT INTO voa_grabs (ids, grab, state, added) VALUES (?, ?, 'downloading', ?)"));
        q.addBindValue(job);
        q.addBindValue(QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(grab)).toJson(QJsonDocument::Compact)));
        q.addBindValue(QDateTime::currentMSecsSinceEpoch());
        if (!q.exec())
            qWarning("voa: couldn't remember the grab");
        importsTouched();
        watchDownloads();
        emit grabbed(title, {});
    });
}

// Its history, read on the downloads tick: finished jobs are imported, failed ones blocked and the next best searched for.
void Indexers::checkUsenet()
{
    if (m_usenet.client.isEmpty() || m_usenet.checking)
        return;
    // At most every 15 s (the downloads tick): checkDownloads also runs on every torrent update, about once a second,
    // and NZBGet's history comes whole each time (audit PERF-3).
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_usenet.lastCheck < 15 * 1000)
        return;
    m_usenet.lastCheck = now;
    const QString prefix = m_usenet.client == QLatin1String("sabnzbd") ? QStringLiteral("sab:") : QStringLiteral("nzbget:");
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("SELECT id, ids, grab FROM voa_grabs WHERE state = 'downloading' AND ids LIKE ?"));
    q.addBindValue(prefix + QLatin1Char('%'));
    QHash<QString, std::pair<qint64, QVariantMap>> waiting;
    if (q.exec())
        while (q.next())
            waiting.insert(q.value(1).toString(), {q.value(0).toLongLong(), QJsonDocument::fromJson(q.value(2).toByteArray()).object().toVariantMap()});
    if (waiting.isEmpty())
        return;
    const bool sab = prefix == QLatin1String("sab:");
    QStringList nzo;
    for (const QString &id : waiting.keys())
        nzo.append(id.mid(prefix.size()));
    m_usenet.checking = true;
    QNetworkReply *reply = sab ? usenetCall({{"mode", "history"}, {"limit", "200"}, {"nzo_ids", nzo.join(QLatin1Char(','))}}, {}, {})
                               : usenetCall({}, QStringLiteral("history"), {false});
    connect(reply, &QNetworkReply::finished, this, [this, reply, waiting, sab] {
        reply->deleteLater();
        m_usenet.checking = false;
        if (reply->error() != QNetworkReply::NoError)
            return; // tried again on the next tick
        const QByteArray body = reply->read(16 * 1024 * 1024);
        for (const VoaUsenet::Job &job : sab ? VoaUsenet::sabHistory(body) : VoaUsenet::nzbgetHistory(body)) {
            const auto it = waiting.constFind(job.id);
            if (it == waiting.cend() || job.state == QLatin1String("queued"))
                continue;
            const auto &[grabId, grab] = *it;
            // Still downloading now? The list was read before asking; meanwhile it may have been removed, have failed,
            // or been imported by another path (audit THR-15).
            QSqlQuery still(LibraryDb::db());
            still.prepare(QStringLiteral("SELECT 1 FROM voa_grabs WHERE id = ? AND state = 'downloading'"));
            still.addBindValue(grabId);
            if (!still.exec() || !still.next())
                continue;
            if (job.state == QLatin1String("completed")) {
                import(grabId, grab, job.path);
                continue;
            }
            block(grab.value("release").toString(), job.why.isEmpty() ? QStringLiteral("usenet failed") : job.why);
            setGrabState(grabId, QStringLiteral("failed"), tr("%1 couldn't download it: %2. Dropped for the next best.")
                                                               .arg(sab ? "SABnzbd" : "NZBGet", job.why));
            if (monitored(grab.value("kind").toString(), grab.value("tmdbId").toString()))
                searchMissing(grab.value("kind").toString(), grab.value("tmdbId").toString());
        }
    });
}
