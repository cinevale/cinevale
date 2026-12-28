#!/usr/bin/env python3
"""The download client end to end, on this computer only. Built in: a libtorrent seeder here serves files it made up,
Cinevale downloads them from a magnet that names that seeder (x.pe) and from a .torrent file, with the DHT, trackers
and the router off (CINEVALE_TORRENT_OFFLINE). Checks the file arrives whole, pause and resume, that torrents come back
after a restart, and remove with its files. Then the same through a pretend qBittorrent (its Web API, here): login,
add with our category and limits, the list, pause, remove, and a wrong password. Then a film watched while it downloads
from a slow seeder (TorrentStream.h): the ready check, the download's edge, quitting mid-wait, a seek past the edge and
removing it while it plays (needs ffmpeg to make the film; that part is skipped without).

    python3 tests/downloads_local.py <the app> [work dir]

Needs a build with downloads and hooks, and a Python with libtorrent's bindings (Homebrew's libtorrent-rasterbar has
them; exits 77, skipped, without).
"""
import hashlib
import http.server
import json
import threading
import urllib.parse
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import warnings

warnings.simplefilter("ignore", DeprecationWarning)  # the bindings' older calls, kept because every version has them
try:
    import libtorrent as lt
except ImportError:  # the bindings come with a particular Python: try those
    for py in ("/opt/homebrew/bin/python3", "/usr/local/bin/python3", "/usr/bin/python3"):
        if os.path.exists(py) and os.path.realpath(py) != os.path.realpath(sys.executable) \
                and subprocess.run([py, "-c", "import libtorrent"], capture_output=True).returncode == 0:
            os.execv(py, [py] + sys.argv)
    print("skipped: no Python with libtorrent's bindings")
    sys.exit(77)

failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what, flush=True)
    if not ok:
        failures.append(what)


SANITIZERS = ("AddressSanitizer", "runtime error:", "ThreadSanitizer", "LeakSanitizer")


def sanitizer_reports(work):
    """The app.log files under a test's folder that a sanitizer wrote in: in an ASan or TSan build a report doesn't
    always stop the app, and a test that only checks behaviour would pass over it."""
    found = []
    for d, _, names in os.walk(work):
        for n in names:
            if n == "app.log":
                path = os.path.join(d, n)
                with open(path, errors="replace") as f:
                    if any(s in f.read() for s in SANITIZERS):
                        found.append(path)
    return found


class Hooks:
    def __init__(self, home):
        info = json.load(open(os.path.join(home, "hooks.json")))
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect(info["socket"])
        self.read = self.s.makefile("r", encoding="utf-8").readline
        self.s.sendall((info["token"] + "\n").encode())
        assert self.read().startswith("ok")

    def __call__(self, command):
        self.s.sendall((command + "\n").encode())
        return self.read().rstrip("\n")

    def json(self, command):
        answer = self(command)
        return json.loads(answer[3:]) if answer.startswith("ok ") else {"error": answer}


def wait(predicate, seconds):
    end = time.time() + seconds
    while time.time() < end:
        value = predicate()
        if value:
            return value
        time.sleep(0.3)
    return None


class FakeQbt(http.server.BaseHTTPRequestHandler):
    """qBittorrent's Web API v2, as much as Cinevale uses: one user, torrents in categories, a log of what was asked."""
    password = "secret"
    torrents = [{"hash": "1" * 40, "name": "Someone else's torrent", "category": "", "state": "uploading"}]
    categories = set()
    asked = []

    def log_message(self, *args):
        pass

    def reply(self, code, body=b"", cookie=None):
        self.send_response(code)
        if cookie:
            self.send_header("Set-Cookie", cookie)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def form(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        if self.headers.get("Content-Type", "").startswith("multipart/form-data"):
            boundary = self.headers["Content-Type"].split("boundary=")[1].strip('"').encode()
            fields = {}
            for part in body.split(b"--" + boundary)[1:-1]:
                head, _, value = part.strip(b"\r\n").partition(b"\r\n\r\n")
                fields[head.split(b'name="')[1].split(b'"')[0].decode()] = value.decode(errors="replace")
            return fields
        return {k: v[0] for k, v in urllib.parse.parse_qs(body.decode()).items()}

    def authed(self):
        return "SID=ok" in self.headers.get("Cookie", "")

    def do_GET(self):
        url = urllib.parse.urlparse(self.path)
        if url.path == "/api/v2/app/webapiVersion":
            return self.reply(200, b"2.11.4")
        if not self.authed():
            return self.reply(403, b"Forbidden")
        if url.path == "/api/v2/torrents/info":
            category = urllib.parse.parse_qs(url.query).get("category", [None])[0]
            items = [dict(t, progress=0.5, size=1000, completed=500, dlspeed=100, upspeed=0, eta=5, num_seeds=1,
                          num_leechs=2, ratio=0.0, save_path="/remote/downloads", content_path="")
                     for t in FakeQbt.torrents if category is None or t["category"] == category]
            return self.reply(200, json.dumps(items).encode())
        self.reply(404)

    def do_POST(self):
        path, fields = urllib.parse.urlparse(self.path).path, self.form()
        FakeQbt.asked.append((path, fields))
        if path == "/api/v2/auth/login":
            ok = fields.get("password") == FakeQbt.password
            # As qBittorrent 5: 204 when in, 401 when not
            return self.reply(204, b"", "SID=ok; path=/") if ok else self.reply(401, b"Fails.")
        if not self.authed():
            return self.reply(403, b"Forbidden")
        if path == "/api/v2/torrents/add":
            xt = urllib.parse.parse_qs(urllib.parse.urlparse(fields["urls"]).query)["xt"][0]
            FakeQbt.torrents.append({"hash": xt.split(":")[-1].lower(), "name": "Added Film", "category": fields.get("category"),
                                     "state": "downloading"})
            return self.reply(200, b"Ok.")
        if path in ("/api/v2/torrents/stop", "/api/v2/torrents/start"):
            for t in FakeQbt.torrents:
                if t["hash"] == fields["hashes"]:
                    t["state"] = "stoppedDL" if path.endswith("stop") else "downloading"
            return self.reply(200)
        if path == "/api/v2/torrents/delete":
            FakeQbt.torrents = [t for t in FakeQbt.torrents if t["hash"] != fields["hashes"]]
            return self.reply(200)
        if path == "/api/v2/torrents/createCategory":
            FakeQbt.categories.add(fields["category"])
            return self.reply(200)
        if path == "/api/v2/torrents/setCategory":
            if fields["category"] not in FakeQbt.categories:  # as qBittorrent: the category must exist first
                return self.reply(409, b"Incorrect category name")
            for t in FakeQbt.torrents:
                if t["hash"] in fields["hashes"].split("|"):
                    t["category"] = fields["category"]
            return self.reply(200)
        self.reply(200)  # setShareLimits


def options(start, quit, home, folder, magnet):
    """Options from config.ini, as someone editing it by hand would set them: a speed limit holds, seeding off stops a
    finished torrent at once, and the debug log is written."""
    log = os.path.join(home, "downloads", "client.log")
    if os.path.exists(log):
        os.remove(log)
    open(os.path.join(home, "config.ini"), "w").write(
        "[downloads]\nfolder=%s\ndownloadLimit=256\nlimitLocal=true\nseeding=false\ndebugLog=true\nmaxActiveDownloads=0\n" % folder)  # 0: out of range, so 3
    proc, h = start()
    try:
        t0 = time.time()
        check(h("torrent=add:" + magnet) == "ok torrent added", "options: a torrent added under a 256 KB/s limit")
        fastest = [0]

        def done():
            t = next((t for t in h.json("torrents")["items"] if t["name"] == "Slow File.mkv"), None)
            if t:
                fastest[0] = max(fastest[0], t["down"])
            return t if t and t["progress"] == 1 else None
        slow = wait(done, 90)
        took = time.time() - t0
        check(slow is not None and took >= 9, "options: 3 MB at 256 KB/s takes its time (%.0f s)" % took)
        check(fastest[0] <= 400 * 1024, "options: never much over the limit (fastest %d KB/s)" % (fastest[0] // 1024))
        check(wait(lambda: next((t for t in h.json("torrents")["items"] if t["name"] == "Slow File.mkv" and t["state"] == "done"), None), 10)
              is not None, "options: seeding off, it's Done as soon as it's downloaded")
        text = open(log).read() if os.path.exists(log) else ""
        check("libtorrent" in text and "add " in text, "options: the debug log is written, with libtorrent's lines")
        check("qbtPassword" not in text and "apikey" not in text, "options: and holds no passwords or keys")
        quit(proc, h)
    finally:
        if proc.poll() is None:
            proc.kill()


def qbittorrent(start, quit, home, app_port):
    """The same client through the pretend qBittorrent: what Cinevale sends it and shows of it."""
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), FakeQbt)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = "http://127.0.0.1:%d/" % server.server_port
    config = "[downloads]\nclient=qbittorrent\nqbtUrl=%s\nqbtUser=admin\nqbtPassword=%s\nratioLimit=2\nseedDays=3\ndownloadLimit=100\nsequential=true\n"
    open(os.path.join(home, "config.ini"), "w").write(config % (base, "wrong"))
    proc, h = start()
    try:
        check(h is not None and wait(lambda: "refused the login" in h.json("torrents").get("problem", ""), 10),
              "qBittorrent: a wrong password says so")
        time.sleep(5)  # a few polls: qBittorrent bans an address after a handful of wrong passwords
        check(sum(p == "/api/v2/auth/login" for p, _ in FakeQbt.asked) == 1, "qBittorrent: a refused password isn't tried again")
        quit(proc, h)
        open(os.path.join(home, "config.ini"), "w").write(config % (base, FakeQbt.password))
        proc, h = start()
        magnet = "magnet:?xt=urn:btih:" + "AB" * 20 + "&dn=Added+Film"
        answer = h("torrent=add:" + magnet)  # at once: before the login is through, so it waits for it
        check(answer == "ok torrent added", "qBittorrent: a magnet added while connecting (%s)" % answer)
        added = wait(lambda: next(iter(h.json("torrents")["items"]), None), 10)
        listed = h.json("torrents")
        check(listed["client"] == "qbittorrent" and listed["problem"] == ""
              and [t["id"] for t in listed["items"]] == ["ab" * 20], "qBittorrent: connects, and lists only its own category")
        sent = next((f for p, f in FakeQbt.asked if p == "/api/v2/torrents/add"), {})
        check(sent.get("dlLimit") == str(100 * 1024) and sent.get("upLimit") == "0" and sent.get("sequentialDownload") == "true",
              "qBittorrent: sent with our speed limits and download order")
        check(sent.get("category") == "cinevale" and sent.get("ratioLimit") == "2" and sent.get("seedingTimeLimit") == str(3 * 24 * 60),
              "qBittorrent: sent with our category and seeding limits")
        check(added is not None and added["id"] == "ab" * 20 and added["state"] == "downloading" and added["peers"] == 2,
              "qBittorrent: listed with its state and peers")
        h("torrent=pause:" + "ab" * 20)
        check(wait(lambda: h.json("torrents")["items"][0]["state"] == "paused", 10), "qBittorrent: pause (stop, Web API 2.11)")
        h("torrent=pause:" + "1" * 40)
        check(not any(f.get("hashes") == "1" * 40 for _, f in FakeQbt.asked), "qBittorrent: never touches a torrent not ours")
        check("built-in download client" in h("torrent=stream:%s|1000" % ("ab" * 20)),
              "qBittorrent: watching while it downloads says it needs the built-in client")
        h("torrent=remove:%s:delete" % ("ab" * 20))
        check(wait(lambda: h.json("torrents")["items"] == [], 10)
              and any(p == "/api/v2/torrents/delete" and f.get("deleteFiles") == "true" for p, f in FakeQbt.asked),
              "qBittorrent: remove with its files")
        quit(proc, h)
        # A torrent added before the rename, in the old category: taken into ours at the next login, and shown.
        FakeQbt.categories.clear()
        FakeQbt.torrents.append({"hash": "2" * 40, "name": "Old Film", "category": "openrave", "state": "downloading"})
        proc, h = start()
        check(wait(lambda: [t["id"] for t in h.json("torrents")["items"]] == ["2" * 40], 10),
              "qBittorrent: a torrent in the category before the rename is listed")
        check([t["category"] for t in FakeQbt.torrents] == ["", "cinevale"],
              "qBittorrent: moved into ours, and no one else's torrent touched")
        quit(proc, h)
    finally:
        if proc.poll() is None:
            proc.kill()
        server.shutdown()


def file_hash(path):
    """MediaLinksData::fileHash: SHA-1 of the size, the first 64 KiB and the last 64 KiB."""
    data, chunk = open(path, "rb").read(), 64 * 1024
    h = hashlib.sha1(str(len(data)).encode() + data[:chunk])
    if len(data) > chunk:
        h.update(data[max(chunk, len(data) - chunk):][:chunk])
    return h.hexdigest()


def sharing(app, work, seed, info_hash, source, peer):
    """A linked title shared (Sharing.h): the sender's offer names the torrent and file it came from; a member without
    VOA downloads it and gets it linked by its fingerprint, across a restart; an offer whose file isn't in the download
    isn't linked; with VOA, the offer is grabbed as that very torrent, filed and linked, its title unmonitored."""
    import sqlite3

    def app_in(name, config):
        home = os.path.join(work, "share-" + name)
        os.makedirs(home)
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        open(os.path.join(home, "config.ini"), "w").write(config % {"home": home})
        env = dict(os.environ, CINEVALE_HOME=home, CINEVALE_TORRENT_OFFLINE=str(port))
        log = open(os.path.join(home, "app.log"), "a")

        def start():
            p = subprocess.Popen([app], env=env, stdout=log, stderr=subprocess.STDOUT)
            if not wait(lambda: os.path.exists(os.path.join(home, "hooks.json")), 30):
                p.kill()
                raise SystemExit
            return p, Hooks(home)
        return home, port, start

    def stop(p, h):
        h("quit")
        try:
            p.wait(timeout=15)
        except subprocess.TimeoutExpired:
            p.kill()

    downloads = "[downloads]\nfolder=%(home)s/Media\n"  # not <home>/downloads: that's the client's own state
    procs = []

    def fed(port, cond):
        """cond, with the seeder knocking on the app's port meanwhile: an offer's magnet names no peer (IDs only), the
        DHT is off here, and a knock before the app has the torrent is turned away, so it's tried until cond holds."""
        def step():
            seed.connect_peer(("127.0.0.1", port))
            return cond()
        return step
    try:
        # The sender: the file downloaded from a torrent, then linked to a movie (as the link menu would).
        home, port, start = app_in("sender", downloads)
        p, h = start()
        procs.append(p)
        h("links")  # makes the tables for linking
        check(h("torrent=add:magnet:?xt=urn:btih:%s&dn=Share+Film.mkv&x.pe=%s" % (info_hash, peer)) == "ok torrent added",
              "share: the sender adds the torrent")
        path = os.path.join(home, "Media", "Share Film.mkv")
        if not wait(lambda: next((t for t in h.json("torrents")["items"] if t["progress"] == 1), None), 60):
            check(False, "share: the sender has it (%s)" % h("torrents")[:300])
            raise SystemExit
        stop(p, h)
        db = sqlite3.connect(os.path.join(home, "library.db"))
        db.execute("INSERT INTO titles (media_type, tmdb_id, info, added) VALUES ('movie', 10378, ?, 1)", (json.dumps({"title": "Shared Film"}),))
        db.execute("INSERT INTO files (media_type, tmdb_id, path, size, hash, added) VALUES ('movie', 10378, ?, ?, ?, 1)",
                   (path, os.path.getsize(path), file_hash(path)))
        db.commit()
        db.close()
        p, h = start()
        procs.append(p)
        offer = wait(lambda: (lambda o: o if o.get("info") else None)(h.json("share=offer:movie|10378|-1|-1")), 15) or {}
        check(offer.get("info") == info_hash and offer.get("hash") == file_hash(path) and offer.get("name") == "Share Film.mkv"
              and offer.get("size") == os.path.getsize(path) and offer.get("season") == -1, "share: the offer names the torrent and the file (%s)" % offer)
        check(h.json("share=offer:movie|99|-1|-1") == {}, "share: a title with no torrent behind it has no offer")
        stop(p, h)
        offer["title"] = "Shared Film"

        # A member without VOA: a download, linked once it's there, even across a restart before it arrives.
        home, port, start = app_in("member", downloads)
        p, h = start()
        procs.append(p)
        check(h("share=download:" + json.dumps(offer)) == "ok share downloading", "share: a member takes the offer")
        check(h("share=download:" + json.dumps(dict(offer, info="../../x"))).startswith("error share:"), "share: a broken offer is refused")
        stop(p, h)  # before a byte arrives
        pending = lambda: sqlite3.connect(os.path.join(home, "library.db")).execute("SELECT info FROM shared_downloads").fetchall()
        check(pending() == [(info_hash,)], "share: the offer is remembered across a quit")
        p, h = start()
        procs.append(p)
        linked = wait(fed(port, lambda: next((t for t in h.json("links") if t.get("id") in (10378, "10378")), None)), 60)
        check(linked is not None, "share: the downloaded file is linked to the movie after the restart")
        check(wait(lambda: pending() == [], 10), "share: and forgotten once linked")
        got = sqlite3.connect(os.path.join(home, "library.db")).execute("SELECT path, hash FROM files WHERE tmdb_id = 10378").fetchall()
        check(len(got) == 1 and got[0][1] == file_hash(path), "share: it's the very file shared (%s)" % got)
        stop(p, h)

        # An offer whose file isn't in the download (its fingerprint matches nothing): not linked, not waited for.
        home, port, start = app_in("mismatch", downloads)
        p, h = start()
        procs.append(p)
        check(h("share=download:" + json.dumps(dict(offer, hash="2" * 40, id=11))) == "ok share downloading", "share: an offer with another file's fingerprint")
        db_path = os.path.join(home, "library.db")
        check(bool(wait(fed(port, lambda: sqlite3.connect(db_path).execute("SELECT COUNT(*) FROM shared_downloads").fetchone()[0] == 0), 60)),
              "share: once downloaded, its offer is dropped")
        linked_files = sqlite3.connect(db_path).execute("SELECT COUNT(*) FROM sqlite_master WHERE name = 'files'").fetchone()[0] and \
            sqlite3.connect(db_path).execute("SELECT COUNT(*) FROM files").fetchone()[0]
        check(linked_files == 0, "share: and nothing was linked")
        stop(p, h)

        # With VOA: refused until its Movies folder is set; then that very torrent, filed under Movies and linked.
        home, port, start = app_in("voa", downloads)
        p, h = start()
        procs.append(p)
        check("Movies folder" in h("share=grab:" + json.dumps(offer)), "share: VOA without a Movies folder says what to do")
        stop(p, h)
        open(os.path.join(home, "config.ini"), "a").write("\n[voa]\nmoviesFolder=%s/Movies\n" % home)
        os.makedirs(os.path.join(home, "Movies"))
        p, h = start()
        procs.append(p)
        check(h("share=grab:" + json.dumps(dict(offer, year=2024))) == "ok share grabbed", "share: VOA grabs the offer")
        done = wait(fed(port, lambda: next((i for i in h.json("imports") if i["release"] == "Share Film.mkv" and i["state"] == "imported"), None)), 60)
        check(done is not None, "share: VOA imports it (%s)" % h("imports")[:300])
        filed = os.path.join(home, "Movies", "Shared Film (2024)", "Shared Film (2024).mkv")
        check(os.path.isfile(filed) and file_hash(filed) == file_hash(path), "share: filed under Movies with its title and year")
        vdb = sqlite3.connect(os.path.join(home, "library.db"))
        check(vdb.execute("SELECT monitored FROM voa_monitor WHERE kind = 'movie' AND id = '10378'").fetchall() == [(0,)],
              "share: its title comes in unmonitored (VOA won't swap the shared file)")
        check(vdb.execute("SELECT COUNT(*) FROM files WHERE tmdb_id = 10378").fetchone()[0] == 1, "share: and it's linked")
        stop(p, h)
    except SystemExit:
        pass
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()


def streaming(app, work, seed, info_hash, video, peer):
    """Watching while it downloads: the player waits until 30 s are read ahead (the ready check), plays while the rest
    comes, buffers at the download's edge instead of running past it (the room holds on that), stops cleanly when the
    torrent is removed under a waiting read, fetches a seek past the edge first, lets go when the app quits mid-wait, and
    after a restart plays what's already here."""
    home = os.path.join(work, "stream")
    os.makedirs(home)
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    # 120 KB/s, local peers too (the seeder is on this computer): slower than playing at 4x, faster than at 1x.
    open(os.path.join(home, "config.ini"), "w").write("[downloads]\nfolder=%s/Media\ndownloadLimit=120\nlimitLocal=true\n" % home)
    env = dict(os.environ, CINEVALE_HOME=home, CINEVALE_TORRENT_OFFLINE=str(port))
    log = open(os.path.join(home, "app.log"), "a")
    size = os.path.getsize(video)
    stream = "torrent=stream:%s|%d" % (info_hash, size)
    magnet = "torrent=add:magnet:?xt=urn:btih:%s&dn=Stream+Film.mkv&x.pe=%s" % (info_hash, peer)
    procs = []

    def start():
        p = subprocess.Popen([app], env=env, stdout=log, stderr=subprocess.STDOUT)
        procs.append(p)
        if not wait(lambda: os.path.exists(os.path.join(home, "hooks.json")), 30):
            raise SystemExit
        return p, Hooks(home)

    def player(h):
        return h.json("state").get("player", {})

    def progress(h):
        return next((t["progress"] for t in h.json("torrents")["items"] if t["id"] == info_hash), None)

    def fed(cond):
        def step():  # the seeder knocks too: after a restart the app has only the resume data, which names no peer
            seed.connect_peer(("127.0.0.1", port))
            return cond()
        return step

    def opened(h, what):
        answer = wait(fed(lambda: (lambda a: None if a.endswith("(later)") else a)(h(stream))), 30)
        check(answer == "ok torrent streaming Stream Film.mkv", "stream: %s (%s)" % (what, answer))
        if not answer:
            raise SystemExit

    def at_edge(h):
        return wait(lambda: (lambda pl: pl if pl.get("buffering") and pl.get("position", 0) > 5 else None)(player(h)), 90)
    try:
        p, h = start()
        check(h(stream).endswith("(later)"), "stream: a torrent not added yet is asked for again later")
        check(h("torrent=stream:../../x|5").startswith("error torrent:"), "stream: a broken ID is refused")
        check(h(magnet) == "ok torrent added", "stream: the torrent is added")
        opened(h, "the film opens while it downloads")
        check("isn't in this torrent" in h("torrent=stream:%s|%d" % (info_hash, size + 1)), "stream: a file of another size isn't there")

        # The ready check: it plays only once 30 s are read ahead, and well before the download is done.
        h("play")
        check(bool(wait(lambda: player(h).get("buffering"), 15)), "stream: it buffers before it plays (the ready check)")
        check(player(h).get("position", 1) < 1, "stream: and stays at the start meanwhile")
        started = wait(lambda: (lambda pl: pl if pl.get("loaded") and not pl.get("buffering") and pl.get("position", 0) > 1 else None)(player(h)), 90)
        done = progress(h)
        check(started is not None and done is not None and done < 0.9,
              "stream: then it plays while it downloads (%s%% done)" % (None if done is None else round(done * 100)))
        check(started is not None and started.get("duration", 0) > 170, "stream: its length is known from the start")

        # The download's edge: four times faster than it downloads, playback reaches it, and buffers there.
        h("rate=4")
        check(at_edge(h) is not None and progress(h) < 1, "stream: at the download's edge it buffers instead of running on")
        seed.pause()  # nothing more comes: it stays held there
        at = player(h).get("position", 0)
        check(wait(lambda: player(h).get("position", 0) > at + 1, 4) is None and player(h).get("buffering"),
              "stream: and stays held while nothing arrives")

        # Removed (with its file) under a read that waits for a piece: the player stops, the app carries on.
        h("torrent=remove:%s:delete" % info_hash)
        check(bool(wait(lambda: "removed" in player(h).get("error", "") and not player(h).get("loaded"), 30)),
              "stream: removing it under a waiting read stops the player, saying why (%s)" % player(h))
        check(h(stream).endswith("(later)"), "stream: and the removed torrent can't be opened")

        check(bool(wait(lambda: not os.path.exists(os.path.join(home, "Media", "Stream Film.mkv")), 15)), "stream: its file is deleted")

        # From scratch again: a seek far past the download's edge is fetched first, and plays from there.
        seed.resume()
        check(h(magnet) == "ok torrent added", "stream: added again")
        opened(h, "and opened again")
        h("rate=1")
        h("play")
        check(bool(wait(lambda: player(h).get("duration", 0) > 170, 30)), "stream: its length known")
        target = player(h)["duration"] / 2
        h("seek=%d" % target)
        landed = wait(fed(lambda: (lambda pl: pl if pl.get("position", 0) >= target and not pl.get("buffering") else None)(player(h))), 90)
        done = progress(h)
        check(landed is not None and done is not None and done < 0.95,
              "stream: a seek past the download's edge plays once its pieces come, before the rest (%s%% done; %s)"
              % (None if done is None else round(done * 100), player(h)))

        # Quitting while the player waits for a piece: mpv's read lets go, nothing hangs.
        seed.pause()
        h("rate=4")
        check(at_edge(h) is not None, "stream: at the edge again")
        h("quit")
        try:
            p.wait(timeout=20)
            check(True, "stream: quitting mid-wait doesn't hang")
        except subprocess.TimeoutExpired:
            check(False, "stream: quitting mid-wait doesn't hang")
            p.kill()
        wait(lambda: not os.path.exists(os.path.join(home, "hooks.json")), 5)

        # After a restart what was downloaded is still there, and it carries on from where it was.
        p, h = start()
        check((wait(lambda: progress(h), 30) or 0) > 0.2, "stream: what was downloaded is kept across the restart (%s)" % progress(h))
        seed.resume()
        opened(h, "it opens again after a restart")
        check(bool(wait(lambda: player(h).get("loaded") and player(h).get("duration", 0) > 170, 30)), "stream: loaded after the restart")
        h("seek=%d" % (target + 5))
        h("play")
        check(wait(fed(lambda: player(h).get("position", 0) > target + 6 and not player(h).get("buffering")), 60) is not None,
              "stream: and plays on from there (%s)" % player(h))
        h("quit")
        p.wait(timeout=20)
    except SystemExit:
        pass
    finally:
        seed.resume()
        for p in procs:
            if p.poll() is None:
                p.kill()


def slow_goodbye(app, work):
    """libtorrent's own shutdown (trackers, the DHT, the router) once took 30 s and more, and quitting waited for all
    of it. Made to take 30 s here (CINEVALE_TORRENT_SLOW_QUIT), the app must still be gone within its 5 s bound."""
    home = os.path.join(work, "slow-quit")
    os.makedirs(home)
    open(os.path.join(home, "config.ini"), "w").write("[downloads]\nfolder=%s/Media\n" % home)
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    log = os.path.join(home, "app.log")
    env = dict(os.environ, CINEVALE_HOME=home, CINEVALE_TORRENT_OFFLINE=str(port), CINEVALE_TORRENT_SLOW_QUIT="30")
    p = subprocess.Popen([app], env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT)
    try:
        if not wait(lambda: os.path.exists(os.path.join(home, "hooks.json")), 30):
            check(False, "slow goodbye: the app started")
            return
        h = Hooks(home)
        h("torrents")  # the client is up
        t0 = time.time()
        h("quit")
        try:
            p.wait(timeout=25)
        except subprocess.TimeoutExpired:
            pass
        took = time.time() - t0
        check(p.poll() == 0 and took < 12, "quitting doesn't wait out a slow libtorrent shutdown (%.1f s, code %s)" % (took, p.poll()))
        check("still saying goodbye" in open(log).read(), "and says it stopped waiting")
    finally:
        if p.poll() is None:
            p.kill()


def make_torrent(path):
    fs = lt.file_storage()
    lt.add_files(fs, path)
    t = lt.create_torrent(fs)  # the deprecated form: the one every version of the bindings has
    lt.set_piece_hashes(t, os.path.dirname(path))
    return lt.bencode(t.generate())


def digest(path):
    return hashlib.sha256(open(path, "rb").read()).hexdigest() if os.path.exists(path) else None


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    app = sys.argv[1]
    work = sys.argv[2] if len(sys.argv) > 2 else tempfile.mkdtemp(prefix="cinevale-downloads-")
    src, home, folder = (os.path.join(work, d) for d in ("seed", "home", "downloads"))
    for d in (src, home):
        os.makedirs(d, exist_ok=True)

    # Two made-up files and their torrents, seeded from here only.
    files, torrents = {}, {}
    for name, size in (("Test Film.mkv", 6 * 1024 * 1024), ("Second File.mkv", 2 * 1024 * 1024), ("Slow File.mkv", 3 * 1024 * 1024),
                       ("Share Film.mkv", 1024 * 1024)):
        path = os.path.join(src, name)
        open(path, "wb").write(os.urandom(size))
        files[name] = path
        torrents[name] = make_torrent(path)
    # A real film (three minutes, ~84 KB/s), to play while it downloads at 120 KB/s (streaming).
    stream_film = os.path.join(src, "Stream Film.mkv")
    if shutil.which("ffmpeg") and subprocess.run(
            ["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc2=size=640x360:rate=25", "-f", "lavfi", "-i", "sine",
             "-t", "180", "-c:v", "libx264", "-preset", "ultrafast", "-b:v", "600k", "-maxrate", "600k", "-bufsize", "1200k",
             "-g", "50", "-c:a", "aac", "-b:a", "64k", stream_film], capture_output=True).returncode == 0:
        files["Stream Film.mkv"] = stream_film
        torrents["Stream Film.mkv"] = make_torrent(stream_film)
    open(os.path.join(work, "second.torrent"), "wb").write(torrents["Second File.mkv"])
    # Every app here is 127.0.0.1: without allow_multiple_connections_per_ip the seeder takes them all for one peer,
    # and after the first (the sharing part's sender) it would serve no other.
    seeder = lt.session({"listen_interfaces": "127.0.0.1:0", "enable_dht": False, "enable_lsd": False,
                         "enable_upnp": False, "enable_natpmp": False, "allow_multiple_connections_per_ip": True})
    infos, handles = {}, {}
    for name, data in torrents.items():
        atp = lt.add_torrent_params()
        atp.ti = infos[name] = lt.torrent_info(lt.bdecode(data))
        atp.save_path = src
        atp.flags |= lt.torrent_flags.seed_mode
        handles[name] = seeder.add_torrent(atp)
    peer = "127.0.0.1:%d" % seeder.listen_port()
    stream_info = None
    if "Stream Film.mkv" in handles:
        stream_info = str(infos["Stream Film.mkv"].info_hashes().v1)
    magnet = lt.make_magnet_uri(infos["Test Film.mkv"]) + "&x.pe=" + peer

    open(os.path.join(home, "config.ini"), "w").write("[downloads]\nfolder=%s\n" % folder)
    with socket.socket() as s:  # a free port for the app, so the seeder can reach it for the .torrent (no x.pe there)
        s.bind(("127.0.0.1", 0))
        app_port = s.getsockname()[1]
    env = dict(os.environ, CINEVALE_HOME=home, CINEVALE_TORRENT_OFFLINE=str(app_port))
    log = open(os.path.join(work, "app.log"), "a")

    def start():
        p = subprocess.Popen([app], env=env, stdout=log, stderr=subprocess.STDOUT)
        if not wait(lambda: os.path.exists(os.path.join(home, "hooks.json")), 30):
            p.kill()
            return p, None
        return p, Hooks(home)

    def quit(p, h):
        h("quit")
        try:
            p.wait(timeout=15)
        except subprocess.TimeoutExpired:
            p.kill()
        wait(lambda: not os.path.exists(os.path.join(home, "hooks.json")), 5)

    proc, h = start()
    try:
        check(h is not None, "the app started (hooks answered)")
        if h is None:
            raise SystemExit
        check(h("torrent=add:magnet:?dn=nothing").startswith("error torrent: That isn't a magnet link"), "a magnet without a hash is refused")
        check(h("torrent=add:" + os.path.join(work, "missing.torrent")).startswith("error torrent:"), "a missing .torrent is refused")

        check(h("torrent=add:" + magnet) == "ok torrent added", "a magnet is added")
        check(h("torrent=add:" + magnet).startswith("error torrent: That torrent is already"), "the same magnet twice is refused")
        film = wait(lambda: next((t for t in h.json("torrents").get("items", []) if t["name"] == "Test Film.mkv"
                                  and t["state"] == "seeding"), None), 60)
        check(film is not None, "the magnet downloads, then seeds")
        if film is None:
            print(h("torrents"))
            raise SystemExit
        got = os.path.join(folder, "Test Film.mkv")
        check(digest(got) == digest(files["Test Film.mkv"]), "the file arrived whole in the download folder")
        check(film["path"] == got and film["size"] == 6 * 1024 * 1024 and film["progress"] == 1, "its path, size and progress")
        film_id = film["id"]

        h("torrent=pause:" + film_id)
        check(wait(lambda: any(t["id"] == film_id and t["state"] == "paused" for t in h.json("torrents")["items"]), 10), "pause")
        h("torrent=resume:" + film_id)
        check(wait(lambda: any(t["id"] == film_id and t["state"] == "seeding" for t in h.json("torrents")["items"]), 10), "resume")

        check(h("torrent=add:" + os.path.join(work, "second.torrent")) == "ok torrent added", "a .torrent file is added")
        handles["Second File.mkv"].connect_peer(("127.0.0.1", app_port))
        second = wait(lambda: next((t for t in h.json("torrents")["items"] if t["name"] == "Second File.mkv" and t["state"] == "seeding"), None), 60)
        check(second is not None and digest(os.path.join(folder, "Second File.mkv")) == digest(files["Second File.mkv"]),
              "the .torrent downloads whole")
        check([t["name"] for t in h.json("torrents")["items"]][:2] == ["Second File.mkv", "Test Film.mkv"], "newest first")

        # A restart keeps both, without asking anyone: the files are checked from disk.
        quit(proc, h)
        check(len([f for f in os.listdir(os.path.join(home, "downloads")) if f.endswith(".resume")]) == 2, "both saved on quit")
        proc, h = start()
        check(h is not None, "the app started again")
        if h is None:
            raise SystemExit
        back = wait(lambda: len([t for t in h.json("torrents")["items"] if t["progress"] == 1 and t["state"] == "seeding"]) == 2, 30)
        check(back, "both torrents are back after a restart, complete")
        check([t["name"] for t in h.json("torrents")["items"]] == ["Second File.mkv", "Test Film.mkv"], "still newest first")

        h("torrent=remove:%s:delete" % film_id)
        check(wait(lambda: all(t["id"] != film_id for t in h.json("torrents")["items"]), 10), "remove takes it off the list")
        check(wait(lambda: not os.path.exists(got), 10), "remove with delete deletes its file")
        check(wait(lambda: not os.path.exists(os.path.join(home, "downloads", film_id + ".resume")), 10), "and forgets it")
        check(os.path.exists(os.path.join(folder, "Second File.mkv")), "the other torrent's file stays")
        quit(proc, h)
        options(start, quit, home, folder, lt.make_magnet_uri(infos["Slow File.mkv"]) + "&x.pe=" + peer)
        qbittorrent(start, quit, home, app_port)
        # Its v1 hash (info_hash() would give the best one: for these hybrid torrents, the v2 hash cut short).
        sharing(app, work, handles["Share Film.mkv"], str(infos["Share Film.mkv"].info_hashes().v1), files["Share Film.mkv"], peer)
        if stream_info:
            streaming(app, work, handles["Stream Film.mkv"], stream_info, files["Stream Film.mkv"], peer)
        else:
            print("skipped watching while it downloads: no ffmpeg to make the film")
        slow_goodbye(app, work)
    except SystemExit:
        pass
    finally:
        if proc.poll() is None:
            proc.kill()
    log.flush()
    check(not sanitizer_reports(work), "no sanitizer report from the app (see app.log)")
    print("PASS" if not failures else "FAIL (%d): logs in %s" % (len(failures), work))
    if not failures and len(sys.argv) < 3:
        shutil.rmtree(work, ignore_errors=True)
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
