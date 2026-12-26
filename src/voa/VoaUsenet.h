#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QUrl>

// The user's Usenet client for VOA (build feature "voa", idea.md §7e stage 5): SABnzbd or NZBGet, which download what
// an .nzb names from the user's provider; VOA hands them the .nzb and imports what they finish. Reading their answers,
// apart from the network so it's tested in tests/voa_test.cpp. A job's ID is "sab:<nzo id>" or "nzbget:<id>".
namespace VoaUsenet {

constexpr int MaxNzb = 20 * 1024 * 1024; // an .nzb from Prowlarr: a season's is a few MB

// Is the client on this computer (self: its host name)? VOA imports what it saves, and has no remote path mappings.
inline bool isLocal(const QUrl &url, const QString &self)
{
    const QString host = url.host().toLower(), me = self.toLower();
    const bool loopback = host == QLatin1String("localhost") || host.startsWith(QLatin1String("127.")) || host == QLatin1String("::1");
    return loopback || (!me.isEmpty() && (host == me || host == me + QStringLiteral(".local")));
}

struct Job
{
    QString id;
    QString state; // "queued" (still downloading or unpacking), "completed", "failed"
    QString path; // where its files are, once completed
    QString why; // why it failed
};

// SABnzbd's mode=addfile answer: {"status": true, "nzo_ids": ["SABnzbd_nzo_..."]}. The job's ID, or "" if refused.
inline QString sabAdded(const QByteArray &json)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    const QString nzo = o.value("nzo_ids").toArray().first().toString();
    return o.value("status").toBool() && !nzo.isEmpty() ? QStringLiteral("sab:") + nzo.left(100) : QString();
}

// SABnzbd's mode=history answer: slots with nzo_id, status (Completed, Failed, or still Extracting...), storage, fail_message.
inline QList<Job> sabHistory(const QByteArray &json)
{
    QList<Job> out;
    for (const QJsonValue &v : QJsonDocument::fromJson(json).object().value("history").toObject().value("slots").toArray()) {
        const QJsonObject s = v.toObject();
        const QString status = s.value("status").toString();
        out.append({QStringLiteral("sab:") + s.value("nzo_id").toString().left(100),
                    status == QLatin1String("Completed") ? QStringLiteral("completed") : status == QLatin1String("Failed") ? QStringLiteral("failed") : QStringLiteral("queued"),
                    s.value("storage").toString(),
                    s.value("fail_message").toString().section(QStringLiteral(" - http"), 0, 0).left(300)}); // its help link dropped
    }
    return out;
}

// NZBGet's JSON-RPC "append" answer: {"result": <NZBID>} (0 or less: refused).
inline QString nzbgetAdded(const QByteArray &json)
{
    const int id = QJsonDocument::fromJson(json).object().value("result").toInt();
    return id > 0 ? QStringLiteral("nzbget:%1").arg(id) : QString();
}

// NZBGet's status, in words: "FAILURE/HEALTH" and the like.
inline QString nzbgetWhy(const QString &status)
{
    const QString kind = status.section(QLatin1Char('/'), 1);
    if (status.startsWith(QLatin1String("DELETED")))
        return QStringLiteral("deleted in NZBGet");
    if (kind == QLatin1String("HEALTH"))
        return QStringLiteral("too much of it is missing from your news server");
    if (kind == QLatin1String("PAR"))
        return QStringLiteral("it couldn't be repaired");
    if (kind == QLatin1String("UNPACK"))
        return QStringLiteral("it couldn't be unpacked");
    return status.left(100);
}

// NZBGet's "history" answer: items with NZBID, Status ("SUCCESS/...", "FAILURE/...", "WARNING/..."), DestDir.
inline QList<Job> nzbgetHistory(const QByteArray &json)
{
    QList<Job> out;
    for (const QJsonValue &v : QJsonDocument::fromJson(json).object().value("result").toArray()) {
        const QJsonObject s = v.toObject();
        const QString status = s.value("Status").toString();
        out.append({QStringLiteral("nzbget:%1").arg(s.value("NZBID").toInt()),
                    status.startsWith(QLatin1String("SUCCESS")) ? QStringLiteral("completed")
                    : status.startsWith(QLatin1String("FAILURE")) || status.startsWith(QLatin1String("DELETED")) ? QStringLiteral("failed")
                    : QStringLiteral("queued"),
                    s.value("DestDir").toString(), nzbgetWhy(status)});
    }
    return out;
}

} // namespace VoaUsenet
