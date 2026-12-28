// Requests (build feature "requests", with "voa"): the round button on title pages adds a title to VOA with the
// requests profile, a series with which of its episodes, searched at once and monitored, and each request's status
// (available, downloading, looking for it, waiting for its release) for the button and the Requests page. Part of
// Indexers, split out to keep each file to one job.
#include "Indexers.h"
#include "Lifetime.h"

#include "AppHome.h"
#include "LibraryDb.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QSet>
#include <QSettings>
#include <QSqlQuery>

namespace {
QString key(const QString &kind, const QString &id) { return kind + QLatin1Char('/') + id; }
bool validKind(const QString &kind) { return kind == QLatin1String("movie") || kind == QLatin1String("tv"); }
} // namespace

void Indexers::request(const QString &kind, const QString &id, const QVariantMap &info, const QString &episodes)
{
    if (!validKind(kind) || id.toInt() <= 0)
        return;
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("INSERT OR IGNORE INTO voa_requests (kind, id, at) VALUES (?, ?, ?)"));
    q.addBindValue(kind);
    q.addBindValue(id);
    q.addBindValue(QDateTime::currentMSecsSinceEpoch());
    if (!q.exec()) {
        qWarning("voa: couldn't save a request");
        return;
    }
    if (const QString profile = requestProfile(kind); !profile.isEmpty())
        setProfile(kind, id, profile);
    const bool listed = has(kind, id);
    QPointer<Indexers> self(this);
    const auto go = [self, kind, id, info, listed] {
        if (!Lifetime::alive(self))
            return;
        if (listed)
            self->searchMissing(kind, id); // already on VOA's list: look again with what it now wants
        else
            self->add(kind, id, info); // added, monitored, searched at once
        self->refreshRequests();
    };
    if (kind == QLatin1String("tv"))
        loadEpisodes(id.toInt(), [self, id, episodes, go] {
            if (Lifetime::alive(self) && self->saveEpisodeRule(id, episodes))
                go();
        });
    else
        loadMovie(id.toInt(), go);
    refreshRequests();
}

void Indexers::cancelRequest(const QString &kind, const QString &id)
{
    QSqlQuery q(LibraryDb::db());
    q.prepare(QStringLiteral("DELETE FROM voa_requests WHERE kind = ? AND id = ?"));
    q.addBindValue(kind);
    q.addBindValue(id);
    if (!q.exec()) {
        qWarning("voa: couldn't cancel a request");
        return;
    }
    remove(kind, id); // off VOA's list: no longer searched or grabbed; what was downloaded or imported stays
    refreshRequests();
}

QVariantMap Indexers::requestStatus(const QString &kind, const QString &id) const
{
    return m_requestStatus.value(key(kind, id));
}

QString Indexers::requestProfile(const QString &kind) const
{
    const QString name = QSettings(AppHome::configFile(), QSettings::IniFormat)
                             .value(kind == QLatin1String("tv") ? QStringLiteral("voa/requestProfileTv") : QStringLiteral("voa/requestProfileMovie"))
                             .toString();
    const VoaProfiles::Profile *p = m_profiles.profile(name); // gone or never set: the first
    return p ? p->name : QString();
}

QString Indexers::setRequestProfile(const QString &kind, const QString &profile)
{
    const VoaProfiles::Profile *p = m_profiles.profile(profile);
    if (!validKind(kind) || !p || p->name != profile)
        return tr("There's no profile called %1.").arg(profile);
    QSettings s(AppHome::configFile(), QSettings::IniFormat);
    s.setValue(kind == QLatin1String("tv") ? QStringLiteral("voa/requestProfileTv") : QStringLiteral("voa/requestProfileMovie"), profile);
    s.sync();
    if (s.status() != QSettings::NoError)
        return tr("The setting couldn't be saved: check that %1 can be written.").arg(AppHome::configFile());
    return {};
}

void Indexers::refreshRequests()
{
    if (!m_requestsLater.isActive())
        m_requestsLater.start(m_requests.isEmpty() ? 0 : 2000);
}

void Indexers::buildRequests()
{
    QList<std::tuple<QString, QString, qint64>> asked;
    QSqlQuery q(LibraryDb::db());
    if (q.exec(QStringLiteral("SELECT kind, id, at FROM voa_requests ORDER BY at DESC")))
        while (q.next())
            asked.append({q.value(0).toString(), q.value(1).toString(), q.value(2).toLongLong()});
    QVariantList list;
    QHash<QString, QVariantMap> status;
    if (!asked.isEmpty()) {
        QSet<QString> missing; // titles still missing something (not just wanting an upgrade): one pass over every title
        for (const VoaAuto::Item &item : wantedItems())
            if (item.haveQuality.isEmpty())
                missing.insert(key(item.movie ? QStringLiteral("movie") : QStringLiteral("tv"), QString::number(item.tmdbId)));
        QHash<QString, QList<double>> downloading; // title -> its grabs' progress
        if (q.exec(QStringLiteral("SELECT ids, grab FROM voa_grabs WHERE state IN ('downloading', 'importing')")))
            while (q.next()) {
                const QVariantMap g = QJsonDocument::fromJson(q.value(1).toByteArray()).object().toVariantMap();
                const QStringList ids = q.value(0).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
                double sum = 0;
                for (const QString &t : ids)
                    sum += m_progress.value(t, 0);
                downloading[key(g.value("kind").toString(), g.value("tmdbId").toString())].append(ids.isEmpty() ? 0 : sum / ids.size());
            }
        const QHash<QString, std::pair<QString, int>> imported = importedQualities();
        QHash<QString, QVariantMap> info;
        for (const QVariant &v : std::as_const(m_titles))
            info.insert(key(v.toMap().value("kind").toString(), v.toMap().value("id").toString()), v.toMap());
        for (const auto &[kind, id, at] : std::as_const(asked)) {
            const QString k = key(kind, id);
            QVariantMap s;
            // Everything it wants is there: available, even while an upgrade downloads (it's watchable already).
            const bool there = !missing.contains(k) && !haveAll(kind, id.toInt(), imported).isEmpty();
            if (const auto d = downloading.constFind(k); d != downloading.cend() && !there) {
                double sum = 0;
                for (const double p : *d)
                    sum += p;
                s = {{"state", QStringLiteral("downloading")}, {"progress", sum / d->size()}};
            } else {
                // Missing something it wants: looking for it. Else there (an upgrade may still come): available. Else
                // nothing out yet that it wants (a film not released, a series only for future episodes): waiting.
                const QString state = missing.contains(k) ? QStringLiteral("requested") : there ? QStringLiteral("available") : QStringLiteral("waiting");
                s = {{"state", state}, {"progress", 0}};
            }
            status.insert(k, s);
            QVariantMap entry = info.value(k);
            entry.insert(QStringLiteral("kind"), kind);
            entry.insert(QStringLiteral("id"), id);
            entry.insert(QStringLiteral("requested"), at);
            entry.insert(s);
            list.append(entry);
        }
    }
    const bool changed = list != m_requests;
    m_requestStatus = status; // set before the signal: bindings read it as it fires (AGENTS.md section 7)
    m_requests = list;
    if (changed)
        emit requestsChanged();
}
