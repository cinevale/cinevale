#include "TorrentEngine.h"

#include "AppHome.h"
#include "DownloadLog.h"
#include "DownloadsData.h"
#include "TorrentStreams.h"
#include "Tsan.h"

#include <QDateTime>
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
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/version.hpp>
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
    for (Watched &w : m_streams) // a player waiting for a piece gets an error now, not a wait for a client that's gone
        w.stream->close();
    m_streams.clear();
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
    for (auto it = m_streams.begin(); it != m_streams.end(); ++it) // paused now: never handed back to the queue (unwatch)
        if (it.key().startsWith(id + QLatin1Char('/')))
            it->forced = false;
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
    for (auto it = m_streams.begin(); it != m_streams.end();) { // its players stop waiting: the file won't come now
        if (it.key().startsWith(id + QLatin1Char('/'))) {
            if (deleteFiles || !it->stream->complete()) // a whole file that stays can play on to its end
                it->stream->close();
            it = m_streams.erase(it);
        } else {
            ++it;
        }
    }
    m_savePaths.remove(id);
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
    QSet<QString> watched;
    for (auto it = m_streams.cbegin(); it != m_streams.cend(); ++it)
        watched.insert(it.key().section(QLatin1Char('/'), 0, 0));
    for (auto it = m_handles.cbegin(); it != m_handles.cend(); ++it) {
        const lt::torrent_handle &h = it.value();
        if (!h.is_valid())
            continue;
        if (options.sequential || watched.contains(it.key())) // one being watched stays in order
            h.set_flags(lt::torrent_flags::sequential_download);
        else
            h.unset_flags(lt::torrent_flags::sequential_download);
    }
    DownloadLog::write(QStringLiteral("options applied"));
}

void TorrentEngine::poll()
{
    handleAlerts();
    feedStreams();
    m_session->post_torrent_updates(); // a state_update_alert with what changed (pieces too), next poll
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
                m_savePaths.insert(id, QString::fromStdString(st.save_path));
                for (auto it = m_streams.begin(); it != m_streams.end(); ++it) { // what its watched files have on disk now
                    if (!it.key().startsWith(id + QLatin1Char('/')))
                        continue;
                    if (finished) { // every wanted piece, and a watched file is wanted
                        it->stream->setAll();
                    } else if (!st.pieces.empty()) {
                        const int count = st.pieces.size();
                        it->stream->setHaveWhere([&st, count](int p) { return p < count && st.pieces[lt::piece_index_t(p)]; });
                    }
                }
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

namespace {
constexpr qint64 StreamIdleMs = 60 * 1000; // a stream no player has open for this long is let go (feedStreams)
constexpr qint64 AheadSeconds = 5; // pieces put first from where the players read: what downloads in this long
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
} // namespace

QVariantMap TorrentEngine::stream(const QString &id, qint64 size)
{
    const lt::torrent_handle h = m_handles.value(id);
    if (!h.is_valid() || !m_savePaths.contains(id))
        return {{"error", tr("That torrent isn't downloading here yet.")}, {"later", true}};
    // A short call to libtorrent's thread, made only when a player asks for a file.
    const std::shared_ptr<const lt::torrent_info> ti = h.torrent_file();
    if (!ti)
        return {{"error", tr("The torrent's list of files hasn't arrived yet.")}, {"later", true}};
#if LIBTORRENT_VERSION_NUM >= 20100
    const lt::file_storage &fs = ti->layout(); // 2.1 renamed it; 2.0 (Debian's) has only files()
#else
    const lt::file_storage &fs = ti->files();
#endif
    lt::file_index_t file{-1};
    for (const lt::file_index_t i : fs.file_range()) {
        if (fs.pad_file_at(i) || fs.file_size(i) != size)
            continue;
        if (file != lt::file_index_t{-1}) // two files of that size: which one the host plays can't be told apart
            return {{"error", tr("This torrent has more than one file of that size.")}};
        file = i;
    }
    if (file == lt::file_index_t{-1} || size <= 0)
        return {{"error", tr("That file isn't in this torrent.")}};

    const QString key = id + QLatin1Char('/') + QString::number(static_cast<int>(file));
    const QString name = QString::fromStdString(std::string(fs.file_name(file)));
    if (const auto it = m_streams.constFind(key); it != m_streams.cend() && !it->stream->closed())
        return {{"url", it->url}, {"name", name}, {"size", size}};

    const QString path = QString::fromStdString(fs.file_path(file, m_savePaths.value(id).toStdString()));
    Watched w;
    w.stream = std::make_shared<TorrentStream>(path, name, fs.file_offset(file), size, ti->piece_length());
    w.url = TorrentStreams::urlFor(w.stream);
    if (m_status.value(id).value("progress").toDouble() >= 1.0)
        w.stream->setAll(); // already here: nothing to wait for
    h.set_flags(lt::torrent_flags::sequential_download);
    h.post_status(); // what's on disk already (handleAlerts), for a torrent whose state isn't changing
    // Its last piece early: many containers keep their index at the end, and players read it when they open.
    h.piece_priority(lt::piece_index_t(w.stream->lastPiece()), lt::top_priority);
    DownloadLog::write(QStringLiteral("watch %1 file %2 (%3 bytes)").arg(id).arg(static_cast<int>(file)).arg(size));
    m_streams.insert(key, w);
    feedStreams(); // its first pieces asked for now, not at the next poll
    return {{"url", w.url}, {"name", name}, {"size", size}};
}

void TorrentEngine::feedStreams()
{
    const qint64 now = nowMs();
    for (auto it = m_streams.begin(); it != m_streams.end();) {
        Watched &w = it.value();
        const QString id = it.key().section(QLatin1Char('/'), 0, 0);
        const lt::torrent_handle h = m_handles.value(id);
        w.idleSince = w.stream->readers.load() > 0 ? 0 : w.idleSince ? w.idleSince : now;
        if (!h.is_valid() || (w.idleSince && now - w.idleSince > StreamIdleMs)) {
            unwatch(id, w);
            it = m_streams.erase(it);
            continue;
        }
        const QString state = m_status.value(id).value("state").toString();
        if (state == QLatin1String("queued") && !w.forced) { // waiting its turn: watching can't wait
            w.forced = true;
            h.unset_flags(lt::torrent_flags::auto_managed);
            h.resume();
        }
        if (!w.stream->complete()) {
            // The pieces from where the players read come first: top priority, which the piece picker serves before
            // the rest, as many as come in the next few seconds at the speed it downloads. (Not deadlines: with a slow
            // peer libtorrent can leave a piece with a deadline unrequested for good. Nor sequential download alone:
            // it can leave the very first piece for later.)
            const TorrentStream &s = *w.stream;
            const int from = s.pieceOf(s.wanted());
            const qint64 rate = qMax<qint64>(m_status.value(id).value("down").toLongLong(), 64 * 1024);
            const int ahead = int(std::clamp<qint64>(rate * AheadSeconds / s.pieceLength(), 4, 256));
            for (auto p = w.asked.begin(); p != w.asked.end();) {
                // Behind the readers (done with), or far from them after a seek: back to normal, so they don't
                // compete with what the readers wait for now.
                const bool stale = *p < from || *p > from + 2 * ahead;
                if (stale && *p != s.lastPiece() && !s.has(*p))
                    h.piece_priority(lt::piece_index_t(*p), lt::default_priority);
                p = stale ? w.asked.erase(p) : std::next(p);
            }
            for (int p = from, k = 0; p <= s.lastPiece() && k < ahead; ++p, ++k) {
                if (!s.has(p) && !w.asked.contains(p)) {
                    h.piece_priority(lt::piece_index_t(p), lt::top_priority);
                    w.asked.insert(p);
                }
            }
        }
        ++it;
    }
}

void TorrentEngine::unwatch(const QString &id, Watched &w)
{
    w.stream->close();
    DownloadLog::write(QStringLiteral("stop watching %1").arg(id));
    const lt::torrent_handle h = m_handles.value(id);
    if (!h.is_valid())
        return;
    for (const int p : std::as_const(w.asked)) // what we put first, back to normal
        if (!w.stream->has(p))
            h.piece_priority(lt::piece_index_t(p), lt::default_priority);
    bool other = false; // another of its files still watched keeps it in order
    for (auto it = m_streams.cbegin(); it != m_streams.cend(); ++it)
        other = other || (it->stream != w.stream && it.key().startsWith(id + QLatin1Char('/')));
    if (!m_options.sequential && !other)
        h.unset_flags(lt::torrent_flags::sequential_download);
    if (w.forced && !m_stopped.contains(id))
        h.set_flags(lt::torrent_flags::auto_managed); // back in the queue, as it was
}
