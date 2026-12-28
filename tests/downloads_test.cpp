// Checks DownloadsData: which magnets and IDs the download client takes, its seeding limits and qBittorrent's states;
// and TorrentStream: which bytes of a file being watched while it downloads can be read, and the waits for the rest.
// Run with ctest.
#include "DownloadsData.h"
#include "TorrentStream.h"

#include <chrono>
#include <cstdio>
#include <thread>

static int failures = 0;

static void expect(bool got, bool want, const char *what)
{
    if (got == want)
        return;
    ++failures;
    std::printf("FAIL %s: got %d, want %d\n", what, got, want);
}

static void expectText(const QString &got, const QString &want, const char *what)
{
    if (got == want)
        return;
    ++failures;
    std::printf("FAIL %s: got \"%s\", want \"%s\"\n", what, qPrintable(got), qPrintable(want));
}

// What a player reading a torrent's file sees (TorrentStreams.cpp reads through these).
static void testStream()
{
    using namespace std::chrono_literals;
    // A 2500-byte file starting 1500 bytes into a torrent of 1000-byte pieces: pieces 1 to 3, the first and last shared.
    TorrentStream s(QStringLiteral("/x/film.mkv"), QStringLiteral("film.mkv"), 1500, 2500, 1000);
    expect(s.firstPiece() == 1 && s.lastPiece() == 3, true, "stream: the file's pieces");
    expect(s.pieceOf(0) == 1 && s.pieceOf(499) == 1 && s.pieceOf(500) == 2 && s.pieceOf(2499) == 3, true, "stream: piece of a position");
    expect(s.available(0, 100) == 0, true, "stream: nothing on disk yet");
    s.setHave(0); // another file's piece
    s.setHave(9);
    expect(s.available(0, 100) == 0, true, "stream: pieces outside the file count for nothing");
    s.setHave(1);
    expect(s.available(0, 10000) == 500, true, "stream: the first piece holds the file's first 500 bytes");
    expect(s.available(100, 50) == 50, true, "stream: no more than asked for");
    expect(s.available(500, 100) == 0, true, "stream: the next piece isn't there");
    s.setHave(3); // past a hole
    expect(s.available(0, 10000) == 500, true, "stream: a run stops at a missing piece");
    expect(s.available(1500, 10000) == 1000, true, "stream: the last piece holds the last 1000 bytes");
    expect(s.available(2500, 10) == 0 && s.available(-1, 10) == 0, true, "stream: outside the file, nothing");
    expect(!s.complete() && s.has(3) && !s.has(2), true, "stream: not complete with a hole");

    std::atomic<bool> cancelled{false};
    expect(s.wait(2500, 10, cancelled) == 0, true, "stream: a wait at the end is the end");
    expect(s.wait(100, 1000, cancelled) == 400, true, "stream: a wait for bytes on disk returns at once");
    expect(s.wanted() == 100, true, "stream: where the reader is, for the client to fetch from");

    // A reader waiting at the hole gets its bytes as soon as the piece lands.
    qint64 got = -2;
    std::thread reader([&] { got = s.wait(600, 4096, cancelled); });
    std::this_thread::sleep_for(50ms);
    expect(got == -2, true, "stream: a wait for a missing piece waits");
    expect(s.wanted() == 600, true, "stream: the waiting reader's place is known");
    s.setHave(2);
    reader.join();
    expect(got == 1900, true, "stream: the piece landed: the rest of the run, up to the end");
    expect(s.complete(), true, "stream: complete");

    // Cancelled (mpv stopping) and closed (the torrent removed): a waiting reader stops with an error.
    TorrentStream t(QStringLiteral("/x/b.mkv"), QStringLiteral("b.mkv"), 0, 5000, 1000);
    got = -2;
    std::thread stopped([&] { got = t.wait(0, 100, cancelled); });
    std::this_thread::sleep_for(50ms);
    cancelled.store(true);
    t.wake();
    stopped.join();
    expect(got == -1, true, "stream: a cancelled wait stops");
    std::atomic<bool> fresh{false};
    got = -2;
    std::thread closing([&] { got = t.wait(0, 100, fresh); });
    std::this_thread::sleep_for(50ms);
    t.close();
    closing.join();
    expect(got == -1 && t.closed(), true, "stream: closing stops a waiting reader");
    expect(t.wait(0, 100, fresh) == -1, true, "stream: and every wait after");
    t.setAll();
    expect(t.wait(0, 100, fresh) == -1, true, "stream: closed stays closed, whatever arrives");

    // setHaveWhere: a whole bitfield at once; whole pieces only (a file inside one piece).
    TorrentStream u(QStringLiteral("/x/c.mkv"), QStringLiteral("c.mkv"), 4100, 300, 1000);
    expect(u.firstPiece() == 4 && u.lastPiece() == 4, true, "stream: a small file inside one piece");
    u.setHaveWhere([](int p) { return p == 4; });
    expect(u.available(0, 1000) == 300 && u.complete(), true, "stream: its one piece is the whole file");
}

int main()
{
    using namespace DownloadsData;
    const QString v1 = QStringLiteral("c9e15763f722f23e98a29decdfae341b98d53056");
    expect(isMagnet("magnet:?xt=urn:btih:" + v1), true, "v1 hex");
    expect(isMagnet("magnet:?xt=urn:btih:" + v1.toUpper() + "&dn=Big+Buck&tr=udp%3A%2F%2Ftracker.example%3A80"), true, "upper case, name, tracker");
    expect(isMagnet("MAGNET:?dn=x&xt=urn:btih:MFRGGZDFMZTWQ2LKNNWG23TPOBYXE43U"), true, "base32, xt not first");
    expect(isMagnet("magnet:?xt=urn:btmh:1220" + v1 + v1.left(24)), true, "v2");
    expect(isMagnet("magnet:?xt=urn:btih:" + v1.left(39)), false, "39 hex");
    expect(isMagnet("magnet:?xt=urn:btih:" + v1 + "0"), false, "41 hex");
    expect(isMagnet("magnet:?dn=only-a-name"), false, "no hash");
    expect(isMagnet("http://example.com/?xt=urn:btih:" + v1), false, "not a magnet");
    expect(isMagnet("magnet:?xt=urn:btih:" + v1 + "&tr=" + QString(MaxMagnet, 'a')), false, "too long");

    expect(isTorrentId(v1), true, "id");
    expect(isTorrentId(v1.toUpper()), false, "id upper case");
    expect(isTorrentId(v1.left(39)), false, "id short");
    expect(isTorrentId("../" + v1.left(37)), false, "id path");

    expect(seedingDone(1.0, 0, 1.0, 7), true, "ratio reached");
    expect(seedingDone(0.99, 0, 1.0, 7), false, "ratio not reached");
    expect(seedingDone(0.1, 7 * 86400, 1.0, 7), true, "days reached");
    expect(seedingDone(50, 100 * 86400, 0, 0), false, "no limits");
    expect(seedingDone(2, 0, 0, 7), false, "ratio not limited");

    expect(ratio(500, 1000, 1000) == 0.5, true, "ratio");
    expect(ratio(500, 0, 1000) == 0.5, true, "ratio of a torrent we had");
    expect(ratio(500, 0, 0) == 0, true, "ratio of nothing");

    expectText(qbtState("stalledDL"), "downloading", "stalledDL");
    expectText(qbtState("stalledUP"), "seeding", "stalledUP");
    expectText(qbtState("stoppedUP"), "done", "stoppedUP");
    expectText(qbtState("pausedDL"), "paused", "pausedDL");
    expectText(qbtState("metaDL"), "metadata", "metaDL");
    expectText(qbtState("checkingResumeData"), "checking", "checking");
    expectText(qbtState("queuedDL"), "queued", "queued");
    expectText(qbtState("missingFiles"), "error", "missingFiles");

    // A torrent's IDs, to find what VOA grabbed in the client's list
    expect(idsOfMagnet("magnet:?xt=urn:btih:" + v1.toUpper() + "&xt=urn:btmh:1220" + QString(64, 'a'))
               == QStringList({v1, QString(40, 'a')}), true, "a hybrid magnet's two IDs");
    // A magnet from an ID and a name (Copy, room offers): one the client takes, and the same ID back
    const QString magnet = magnetFor(v1, "Big Buck Bunny (2008) & more.mkv");
    expect(isMagnet(magnet) && idsOfMagnet(magnet) == QStringList({v1}), true, "a magnet from an ID, read back the same");
    expect(magnet.contains("&dn=Big%20Buck%20Bunny%20%282008%29%20%26%20more.mkv"), true, "its name, encoded so & can't add a field");
    expect(magnetFor(v1.toUpper(), "x").isEmpty() && magnetFor("../etc", "x").isEmpty() && magnetFor(QString(39, 'a'), "x").isEmpty(),
           true, "no magnet from something that isn't an ID");
    expect(!magnetFor(v1, "").contains("dn="), true, "no name: no dn");
    // A tiny .torrent: its v1 ID is the SHA-1 of its info part exactly as bencoded; libtorrent gives this one as
    // 8b9a99a67adada6819e64edb2a9858872e91aa59.
    const QByteArray torrent = "d8:announce10:http://x/a4:infod6:lengthi5e4:name5:a.txt12:piece lengthi16384e6:pieces20:"
                               + QByteArray(20, 'p') + "ee";
    const QStringList ids = idsOfTorrent(torrent);
    expect(ids.size() == 2 && ids[0] == "8b9a99a67adada6819e64edb2a9858872e91aa59", true, "a .torrent's v1 ID, as libtorrent has it");
    expect(idsOfTorrent("d4:infoi1e").isEmpty() && idsOfTorrent("not bencode").isEmpty(), true, "broken .torrent files give none");

    // Options, as config.ini gives them (text) and as Settings sets them
    Options o = fromMap({});
    expect(o.downloadLimit == 0 && o.seeding && o.ratioLimit == 1 && o.seedDays == 7 && o.listenPort == 6881, true, "defaults");
    o = fromMap({{"downloadLimit", "500"}, {"seeding", "false"}, {"dht", "0"}, {"encryption", "require"}, {"listenPort", "0"}});
    expect(o.downloadLimit == 500 && !o.seeding && !o.dht && o.encryption == "require" && o.listenPort == 0, true, "values from text");
    o = fromMap({{"downloadLimit", -5}, {"maxActiveDownloads", 0}, {"listenPort", 80}, {"encryption", "maybe"}, {"seeding", "sure"},
                 {"ratioLimit", "lots"}});
    expect(o.downloadLimit == 0 && o.maxActiveDownloads == 3 && o.listenPort == 6881 && o.encryption == "prefer" && o.seeding
               && o.ratioLimit == 1, true, "bad values fall back to defaults");
    expect(fromMap(toMap(fromMap({{"uploadLimit", 250}, {"sequential", true}}))).uploadLimit == 250, true, "round trip");
    expect(fromMap({{"limitLocal", "true"}}).limitLocal && !fromMap({}).limitLocal, true, "local peers: unlimited unless asked");
    expect(finishedSeeding(fromMap({{"seeding", false}}), 0, 0), true, "seeding off: done at once");
    expect(finishedSeeding(fromMap({}), 0.5, 3600), false, "seeding on, under its limits");

    testStream();

    if (failures == 0)
        std::printf("downloads: all passed\n");
    return failures == 0 ? 0 : 1;
}
