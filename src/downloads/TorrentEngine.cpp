#include "TorrentEngine.h"

#include "AppHome.h"
#include "DownloadLog.h"
#include "DownloadsData.h"
#include "Tsan.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QSaveFile>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <thread>

#include <libtorrent/alert_types.hpp>
#include <libtorrent/ip_filter.hpp>
#include <libtorrent/load_torrent.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/write_resume_data.hpp>

namespace lt = libtorrent;

namespace {

// A resume write or delete queued on the single-threaded m_writes. The task is built (its captures moved in) before the
// hand-off is marked, so TSan sees the pool's queue order the writes it can't see through Qt (Tsan.h).
char writesQueue; // only its address: the hand-off token
template <typename F>
void queueWrite(QThreadPool &pool, F &&task)
{
    QRunnable *run = QRunnable::create([task = std::forward<F>(task)] {
        Tsan::received(&writesQueue);
        task();
    });
    Tsan::handOff(&writesQueue);
    pool.start(run);
}
std::atomic<int> closingSessions{0}; // libtorrent shutdowns handed to a thread and not over yet (~TorrentEngine)

QString hex(const lt::sha1_hash &hash)
{
    return QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(hash.data()), int(hash.size())).toHex());
}

// A new torrent's ID: its v1 info hash if it has one, else its v2 hash cut to 20 bytes, as qBittorrent's "hash" is. It
// keeps that ID for good (m_idOf): what libtorrent knows changes once a magnet's torrent has its metadata (a hybrid one
// gains its v2 hash, or its real v1), and an ID worked out again then would be one we don't know: the torrent would
// look stuck, and its resume data be saved under another name.
QString idOf(const lt::info_hash_t &hashes)
{
    return hashes.has_v1() ? hex(hashes.v1) : hex(hashes.get_best());
}

// The hashes as handed to libtorrent, which its add_torrent_alert gives back the same: to find the ID we gave it.
QString keyOf(const lt::info_hash_t &hashes)
{
    return hex(hashes.v1) + QLatin1Char(':') + hex(hashes.get_best());
}

QByteArray readSmall(const QString &path, qint64 max)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > max)
        return {};
    return file.readAll();
}

// The session's settings for these options (Options' comments say what each is).
lt::settings_pack packFor(const DownloadsData::Options &o)
{
    lt::settings_pack p;
    lt::alert_category_t alerts = lt::alert_category::error | lt::alert_category::status | lt::alert_category::storage;
    if (o.debugLog) // more to log: trackers, connections, the router, the DHT
        alerts |= lt::alert_category::tracker | lt::alert_category::connect | lt::alert_category::port_mapping
                | lt::alert_category::dht | lt::alert_category::ip_block | lt::alert_category::performance_warning;
    p.set_int(lt::settings_pack::alert_mask, alerts);
    p.set_str(lt::settings_pack::user_agent, "Cinevale");
    p.set_int(lt::settings_pack::stop_tracker_timeout, 1); // quitting never waits long on a tracker
    p.set_int(lt::settings_pack::download_rate_limit, o.downloadLimit * 1024); // 0: none
    p.set_int(lt::settings_pack::upload_rate_limit, o.uploadLimit * 1024);
    p.set_int(lt::settings_pack::active_downloads, o.maxActiveDownloads);
    p.set_int(lt::settings_pack::active_seeds, o.maxActiveSeeds);
    p.set_int(lt::settings_pack::active_limit, qMax(1, o.maxActiveDownloads + o.maxActiveSeeds));
    p.set_int(lt::settings_pack::connections_limit, o.maxConnections);
    const std::string port = std::to_string(o.listenPort);
    p.set_str(lt::settings_pack::listen_interfaces, "0.0.0.0:" + port + ",[::]:" + port);
    p.set_bool(lt::settings_pack::enable_upnp, o.portForwarding);
    p.set_bool(lt::settings_pack::enable_natpmp, o.portForwarding);
    p.set_bool(lt::settings_pack::enable_dht, o.dht);
    p.set_bool(lt::settings_pack::enable_lsd, o.localPeers);
    const int encryption = o.encryption == QLatin1String("require") ? lt::settings_pack::pe_forced
                         : o.encryption == QLatin1String("off") ? lt::settings_pack::pe_disabled : lt::settings_pack::pe_enabled;
    p.set_int(lt::settings_pack::out_enc_policy, encryption);
    p.set_int(lt::settings_pack::in_enc_policy, encryption);
#ifdef CINEVALE_HOOKS
    // Tests: peers only from a magnet's x.pe or ones that connect to us, on this computer; nothing asks the DHT, trackers
    // or the router. Its value is the port to listen on (tests/downloads_local.py), or anything under 1024 for any.
    if (qEnvironmentVariableIsSet("CINEVALE_TORRENT_OFFLINE")) {
        const int test = qEnvironmentVariableIntValue("CINEVALE_TORRENT_OFFLINE");
        p.set_bool(lt::settings_pack::enable_dht, false);
        p.set_bool(lt::settings_pack::enable_lsd, false);
        p.set_bool(lt::settings_pack::enable_upnp, false);
        p.set_bool(lt::settings_pack::enable_natpmp, false);
        p.set_str(lt::settings_pack::listen_interfaces, "127.0.0.1:" + std::to_string(test >= 1024 ? test : 0));
    }
#endif
    return p;
}

bool writeFile(const QString &path, const std::vector<char> &data)
{
    QSaveFile file(path); // never half a file after a crash
    return file.open(QIODevice::WriteOnly) && file.write(data.data(), qint64(data.size())) == qint64(data.size()) && file.commit();
}
} // namespace

QString TorrentEngine::stateDir() { return AppHome::path() + QStringLiteral("/downloads"); }

TorrentEngine::TorrentEngine(const QString &folder, const DownloadsData::Options &options, QObject *parent)
    : DownloadBackend(parent), m_folder(folder), m_options(options)
{
    m_writes.setMaxThreadCount(1); // in order: a later write of a torrent, or its removal, lands last
    QDir().mkpath(stateDir());
    lt::session_params params;
    const QByteArray state = readSmall(stateDir() + QStringLiteral("/session.dat"), 4 * 1024 * 1024);
    if (!state.isEmpty()) {
        try {
            params = lt::read_session_params({state.constData(), state.size()});
        } catch (const std::exception &) { // a damaged file: start afresh (the DHT relearns its nodes)
        }
    }
    params.settings = packFor(m_options); // ours, over what session.dat kept
    m_session = std::make_unique<lt::session>(std::move(params));
    DownloadLog::write(QStringLiteral("built-in client started, folder %1").arg(m_folder));
    applyLocalLimits();

    // Torrents from last time, as they were, newest first.
    std::vector<std::pair<QString, lt::add_torrent_params>> resumed; // with the ID each was added under
    const QStringList saved = QDir(stateDir()).entryList({QStringLiteral("*.resume")}, QDir::Files);
    for (const QString &name : saved) {
        const QByteArray data = readSmall(stateDir() + QLatin1Char('/') + name, DownloadsData::MaxTorrentFile * 2);
        lt::error_code ec;
        lt::add_torrent_params atp = lt::read_resume_data({data.constData(), data.size()}, ec);
        if (ec || data.isEmpty()) {
            qWarning("downloads: can't read %s, skipped", qPrintable(name));
            continue;
        }
        const QString id = name.chopped(7); // its file is named for the ID it was added under ("<id>.resume")
        resumed.push_back({DownloadsData::isTorrentId(id) ? id : idOf(atp.info_hashes), std::move(atp)});
    }
    std::sort(resumed.begin(), resumed.end(), [](const auto &a, const auto &b) { return a.second.added_time > b.second.added_time; });
    for (auto &[id, atp] : resumed) {
        m_order.append(id);
        m_adding.insert(keyOf(atp.info_hashes), id);
        ++m_pendingAdds;
        m_session->async_add_torrent(std::move(atp));
    }

    connect(&m_poll, &QTimer::timeout, this, &TorrentEngine::poll);
    m_poll.start(1000);
}

TorrentEngine::~TorrentEngine()
{
    blockSignals(true); // our owner may be half gone
    m_poll.stop();
    // A torrent added just now (a quit within the second) has no handle yet: wait for libtorrent's word on it, which
    // saves it as for any add, or it would be gone at the next start.
    for (QDeadlineTimer deadline(5000); m_pendingAdds > 0 && !deadline.hasExpired();) {
        m_session->wait_for_alert(lt::milliseconds(200));
        handleAlerts();
    }
    saveResume(true);
    for (QDeadlineTimer deadline(5000); m_pendingSaves > 0 && !deadline.hasExpired();) {
        m_session->wait_for_alert(lt::milliseconds(200));
        handleAlerts();
    }
    m_writes.waitForDone(); // the resume files, all on disk before we go
    writeFile(stateDir() + QStringLiteral("/session.dat"), lt::write_session_params_buf(m_session->session_state()));

    // Everything is saved. What's left is libtorrent's own goodbye (trackers, the DHT, the router's port mapping),
    // which can take 30 s and more when a quit catches it mid-start: it goes to a thread of its own, waited for 5 s at
    // most, so quitting never hangs on it. The thread holds only libtorrent's proxy (its destructor does the waiting).
    // The session goes first: of it and its proxy, whichever is destroyed last waits for libtorrent's threads, and that
    // must be the proxy, on the thread below.
    lt::session_proxy proxy = m_session->abort();
    m_session.reset(); // doesn't block now: the proxy has what's left
    auto finished = std::make_shared<std::promise<void>>();
    std::future<void> done = finished->get_future();
    ++closingSessions;
    std::thread([proxy = std::move(proxy), finished]() mutable {
        { lt::session_proxy last = std::move(proxy); } // returns once libtorrent's threads have ended
#ifdef CINEVALE_HOOKS
        // Tests: a goodbye that takes this long (after libtorrent's threads are joined, so none is left unjoined).
        if (const int stall = qEnvironmentVariableIntValue("CINEVALE_TORRENT_SLOW_QUIT"); stall > 0)
            std::this_thread::sleep_for(std::chrono::seconds(stall));
#endif
        --closingSessions;
        finished->set_value();
    }).detach(); // lifetime-ok: owns only libtorrent's proxy and its own promise; waited for just below, 5 s at most
    if (done.wait_for(std::chrono::seconds(5)) == std::future_status::timeout)
        qWarning("downloads: libtorrent is still saying goodbye to the network; quitting without waiting longer");
}

int TorrentEngine::stillClosing() { return closingSessions.load(); }

QString TorrentEngine::addMagnet(const QString &magnet)
{
    if (!DownloadsData::isMagnet(magnet))
        return tr("That isn't a magnet link: it should start with magnet:? and name a torrent.");
    lt::error_code ec;
    lt::add_torrent_params params = lt::parse_magnet_uri(magnet.toStdString(), ec);
    if (ec)
        return tr("That magnet link can't be read.");
    return add(params);
}

QString TorrentEngine::addTorrentFile(const QByteArray &data)
{
    if (data.isEmpty() || data.size() > DownloadsData::MaxTorrentFile)
        return tr("That isn't a torrent file Cinevale can read.");
    lt::error_code ec;
    lt::add_torrent_params params = lt::load_torrent_buffer({data.constData(), data.size()}, ec, lt::load_torrent_limits{});
    if (ec)
        return tr("That isn't a torrent file Cinevale can read.");
    return add(params);
}

QString TorrentEngine::add(lt::add_torrent_params &params)
{
    const QString id = idOf(params.info_hashes);
    if (m_status.contains(id))
        return tr("That torrent is already in your downloads.");
    if (!QDir().mkpath(m_folder))
        return tr("Can't use the download folder %1. Pick another in Settings.").arg(m_folder);
    params.save_path = QDir::toNativeSeparators(m_folder).toStdString();
    if (m_options.sequential)
        params.flags |= lt::torrent_flags::sequential_download;
    DownloadLog::write(QStringLiteral("add %1 to %2").arg(id, m_folder));
    // Shown at once, until libtorrent's first word on it.
    const QString name = params.ti ? QString::fromStdString(params.ti->name()) : QString::fromStdString(params.name);
    m_status.insert(id, QVariantMap{{"id", id}, {"name", name.isEmpty() ? id : name}, {"state", "metadata"},
                                    {"progress", 0}, {"size", 0}, {"done", 0}, {"down", 0}, {"up", 0}, {"eta", -1},
                                    {"seeds", 0}, {"peers", 0}, {"ratio", 0}, {"path", ""}, {"error", ""}});
    m_order.prepend(id); // newest first
    ++m_pendingAdds;
    m_adding.insert(keyOf(params.info_hashes), id);
    m_session->async_add_torrent(std::move(params));
    rebuild();
    return {};
}

void TorrentEngine::pause(const QString &id)
{
    if (auto h = m_handles.value(id); h.is_valid()) {
        h.unset_flags(lt::torrent_flags::auto_managed); // or the queue would start it again
        h.pause();
    }
}

void TorrentEngine::resume(const QString &id)
{
    if (auto h = m_handles.value(id); h.is_valid()) {
        m_stopped.remove(id);
        h.set_flags(lt::torrent_flags::auto_managed);
        h.resume();
    }
}

void TorrentEngine::remove(const QString &id, bool deleteFiles)
{
    if (!DownloadsData::isTorrentId(id) || !m_status.contains(id))
        return;
    DownloadLog::write(QStringLiteral("remove %1%2").arg(id, deleteFiles ? QStringLiteral(" and its files") : QString()));
    if (auto h = m_handles.take(id); h.is_valid()) {
        m_idOf.remove(h.id());
        m_session->remove_torrent(h, deleteFiles ? lt::session::delete_files : lt::remove_flags_t{});
    }
    // After any write of it still queued (m_writes keeps their order), or the removed torrent would be back next start.
    queueWrite(m_writes, [path = stateDir() + QLatin1Char('/') + id + QStringLiteral(".resume")] { QFile::remove(path); });
    m_status.remove(id);
    m_order.removeAll(id);
    m_stopped.remove(id);
    rebuild();
}

// libtorrent puts local addresses in a peer class without limits. With limitLocal every address goes in the global
// class, which carries them (as qBittorrent's "Apply rate limit to peers on LAN"); new connections only.
void TorrentEngine::applyLocalLimits()
{
    static const lt::ip_filter local = m_session->get_peer_class_filter(); // libtorrent's own, as it started
    lt::ip_filter all;
    const std::uint32_t global = 1u << static_cast<std::uint32_t>(lt::session::global_peer_class_id);
    all.add_rule(lt::make_address("0.0.0.0"), lt::make_address("255.255.255.255"), global);
    all.add_rule(lt::make_address("::"), lt::make_address("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff"), global);
    m_session->set_peer_class_filter(m_options.limitLocal ? all : local);
}

void TorrentEngine::apply(const DownloadsData::Options &options)
{
    m_options = options;
    m_session->apply_settings(packFor(options));
    applyLocalLimits();
    for (const auto &h : std::as_const(m_handles)) {
        if (!h.is_valid())
            continue;
        if (options.sequential)
            h.set_flags(lt::torrent_flags::sequential_download);
        else
            h.unset_flags(lt::torrent_flags::sequential_download);
    }
    DownloadLog::write(QStringLiteral("options applied"));
}

void TorrentEngine::poll()
{
    handleAlerts();
    m_session->post_torrent_updates(); // a state_update_alert with what changed, next poll
    if (++m_ticks % 60 == 0)
        saveResume(false);
}

void TorrentEngine::saveResume(bool all)
{
    for (const auto &h : std::as_const(m_handles)) {
        if (h.is_valid() && (all || h.need_save_resume_data())) {
            h.save_resume_data(lt::torrent_handle::save_info_dict);
            ++m_pendingSaves;
        }
    }
}

void TorrentEngine::handleAlerts()
{
    std::vector<lt::alert *> alerts;
    m_session->pop_alerts(&alerts);
    bool changed = false;
    for (lt::alert *a : alerts) {
        if (DownloadLog::enabled() && !lt::alert_cast<lt::state_update_alert>(a)) // that one comes every second
            DownloadLog::write(QStringLiteral("libtorrent %1: %2").arg(QString::fromLatin1(a->what()), QString::fromStdString(a->message())));
        if (auto *added = lt::alert_cast<lt::add_torrent_alert>(a)) {
            m_pendingAdds = std::max(0, m_pendingAdds - 1);
            const QString given = m_adding.take(keyOf(added->params.info_hashes));
            const QString id = given.isEmpty() ? idOf(added->params.info_hashes) : given;
            if (added->error) {
                m_status.remove(id);
                m_order.removeAll(id);
                changed = true;
                emit failed(tr("Couldn't add %1: %2").arg(QString::fromStdString(added->params.name),
                                                         QString::fromStdString(added->error.message())));
                continue;
            }
            m_handles.insert(id, added->handle);
            m_idOf.insert(added->handle.id(), id);
            if (!QFile::exists(stateDir() + QLatin1Char('/') + id + QStringLiteral(".resume"))) {
                added->handle.save_resume_data(lt::torrent_handle::save_info_dict); // so a restart keeps it
                ++m_pendingSaves;
            }
        } else if (auto *update = lt::alert_cast<lt::state_update_alert>(a)) {
            for (const lt::torrent_status &st : update->status) {
                const QString id = m_idOf.value(st.handle.id());
                if (!m_handles.contains(id))
                    continue; // removed meanwhile
                const bool paused = bool(st.flags & lt::torrent_flags::paused);
                const bool finished = st.state == lt::torrent_status::seeding || st.state == lt::torrent_status::finished;
                const double ratio = DownloadsData::ratio(st.all_time_upload, st.all_time_download, st.total_wanted);
                if (finished && !paused && DownloadsData::finishedSeeding(m_options, ratio, st.seeding_duration.count())) {
                    DownloadLog::write(QStringLiteral("%1 done seeding (ratio %2)").arg(id).arg(ratio, 0, 'f', 2));
                    m_stopped.insert(id);
                    pause(id);
                }
                QString state;
                if (st.errc)
                    state = QStringLiteral("error");
                else if (st.state == lt::torrent_status::checking_files || st.state == lt::torrent_status::checking_resume_data)
                    state = QStringLiteral("checking");
                else if (paused)
                    state = m_stopped.contains(id) ? QStringLiteral("done")
                          : (st.flags & lt::torrent_flags::auto_managed) ? QStringLiteral("queued") : QStringLiteral("paused");
                else if (st.state == lt::torrent_status::downloading_metadata)
                    state = QStringLiteral("metadata");
                else
                    state = finished ? QStringLiteral("seeding") : QStringLiteral("downloading");
                const qint64 left = st.total_wanted - st.total_wanted_done;
                const QString name = QString::fromStdString(st.name);
                m_status.insert(id, QVariantMap{
                    {"id", id}, {"name", name.isEmpty() ? id : name}, {"state", state}, {"progress", double(st.progress)},
                    {"size", qint64(st.total_wanted)}, {"done", qint64(st.total_wanted_done)},
                    {"down", st.download_payload_rate}, {"up", st.upload_payload_rate},
                    {"eta", st.download_payload_rate > 0 && !finished ? left / st.download_payload_rate : -1},
                    {"seeds", st.num_seeds}, {"peers", qMax(0, st.num_peers - st.num_seeds)}, {"ratio", ratio},
                    {"path", name.isEmpty() ? QString() : QDir(QString::fromStdString(st.save_path)).filePath(name)},
                    {"error", st.errc ? QString::fromStdString(st.errc.message()) : QString()}});
                changed = true;
            }
        } else if (auto *saved = lt::alert_cast<lt::save_resume_data_alert>(a)) {
            --m_pendingSaves;
            const QString id = m_idOf.value(saved->handle.id());
            if (m_handles.contains(id)) { // not for one removed meanwhile
                // Written (and synced) on m_writes, not here: a big torrent's is megabytes, every minute (audit THR-12).
                queueWrite(m_writes, [path = stateDir() + QLatin1Char('/') + id + QStringLiteral(".resume"),
                                      data = lt::write_resume_data_buf(saved->params)] { writeFile(path, data); });
            }
        } else if (lt::alert_cast<lt::save_resume_data_failed_alert>(a)) {
            --m_pendingSaves;
        } else if (auto *done = lt::alert_cast<lt::torrent_finished_alert>(a)) {
            done->handle.save_resume_data(lt::torrent_handle::save_info_dict); // finished: keep that
            ++m_pendingSaves;
        } else if (auto *meta = lt::alert_cast<lt::metadata_received_alert>(a)) {
            meta->handle.save_resume_data(lt::torrent_handle::save_info_dict); // the magnet's files, now known
            ++m_pendingSaves;
        }
    }
    if (changed)
        rebuild();
}

void TorrentEngine::rebuild()
{
    m_items.clear();
    for (const QString &id : std::as_const(m_order))
        if (m_status.contains(id))
            m_items.append(m_status.value(id));
    emit DownloadBackend::changed();
}
