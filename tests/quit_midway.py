#!/usr/bin/env python3
"""Quitting in the middle: each long operation is started, seen to be really under way (hooks, the pretend services'
own logs), and the app is quit then and there. It must exit, in time, with its normal code, and without a sanitizer
report: the audit's crashes were all late callbacks touching objects already gone, which an ASan/UBSan build turns
into a loud abort. Each scenario runs in its own app and scratch home:

  local_video   closing while a generated clip plays
  cast_probe    a stream's probe for a DLNA TV held mid-read by the stream's host (tests/fake_dlna_tv.py)
  cast_stream   a converted stream playing on the pretend Cast TV (tests/fake_cast_tv.py)
  voa_import    a VOA import copying (the download can't be hardlinked), then the next start finishes it
  tmdb          a cached TMDB answer being read (the cache file is a pipe this test holds open: a slow disk)
  artwork       a channel logo being read from the artwork cache (the same, for ArtworkProvider)
  iptv          a big channel list being parsed and joined
  torrent_add   a torrent downloading from a seeder here, slowly
  torrent_remove  a torrent removed with its files, quit at once

    python3 tests/quit_midway.py <the app> [scenario ...]
    python3 tests/quit_midway.py <the app> --rooms     # over the public DHT, not in ctest (tests/room_quit.sh)

Offline (the rooms mode aside). Needs a build with hooks; each scenario is skipped when its feature or tool is
missing (ffmpeg for clips; libtorrent's Python bindings for the torrents). Exits 77 if every scenario was skipped.
"""
import errno
import http.server
import json
import os
import re
import shutil
import socket
import sqlite3
import stat
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import warnings

warnings.simplefilter("ignore", DeprecationWarning)
try:
    import libtorrent as lt
except ImportError:  # the bindings come with a particular Python: try those once
    lt = None
    if not os.environ.get("QUIT_MIDWAY_REEXEC"):
        for py in ("/opt/homebrew/bin/python3", "/usr/local/bin/python3", "/usr/bin/python3"):
            if os.path.exists(py) and os.path.realpath(py) != os.path.realpath(sys.executable) \
                    and subprocess.run([py, "-c", "import libtorrent"], capture_output=True).returncode == 0:
                os.environ["QUIT_MIDWAY_REEXEC"] = "1"
                os.execv(py, [py] + sys.argv)

HERE = os.path.dirname(os.path.abspath(__file__))
SANITIZERS = ("AddressSanitizer", "runtime error:", "ThreadSanitizer", "LeakSanitizer")
EXIT_BOUND = 45  # seconds from quit to exit; ASan builds are slow, and casting waits up to 3 s for its threads
failures, passes, skips = [], [], []


class Skip(Exception):
    pass


class Hooks:
    """The hooks socket. The app going away mid-command is an answer too (""), not an error: it's quitting."""

    def __init__(self, home):
        info = json.load(open(os.path.join(home, "hooks.json")))
        self.s = socket.socket(socket.AF_UNIX)
        self.s.settimeout(30)
        self.s.connect(info["socket"])
        self.read = self.s.makefile("r", encoding="utf-8").readline
        self.s.sendall((info["token"] + "\n").encode())
        if not self.read().startswith("ok"):
            raise RuntimeError("hooks refused the token")

    def __call__(self, command):
        try:
            self.s.sendall((command + "\n").encode())
            return self.read().rstrip("\n")
        except OSError:
            return ""

    def json(self, command):
        answer = self(command)
        try:
            return json.loads(answer[3:]) if answer.startswith("ok ") else {}
        except ValueError:
            return {}


def wait(predicate, seconds, step=0.2):
    end = time.time() + seconds
    while time.time() < end:
        try:
            value = predicate()
            if value:
                return value
        except (OSError, KeyError, ValueError, TypeError):
            pass
        time.sleep(step)
    return None


class App:
    def __init__(self, app, home, env=None):
        self.home = home
        self.log = os.path.join(home, "app.log")
        self.proc = subprocess.Popen([app], env=dict(os.environ, CINEVALE_HOME=home, **(env or {})),
                                     stdout=open(self.log, "w"), stderr=subprocess.STDOUT)
        if not wait(lambda: os.path.exists(os.path.join(home, "hooks.json")) or self.proc.poll() is not None, 60) \
                or self.proc.poll() is not None:
            raise RuntimeError("the app didn't start (no hooks.json): see " + self.log)
        self.h = Hooks(home)
        if not wait(lambda: self.h("state").startswith("ok"), 30):
            raise RuntimeError("the app's hooks don't answer: see " + self.log)

    def quit(self, confirm_cast=False, confirmed=None):
        """Quit as Ctrl+Q does; with a TV playing the app asks first, and Quit is pressed (then confirmed() runs, while
        the app stops casting and goes). Seconds until it exited."""
        t0 = time.time()
        self.answers = ["quit: " + self.h("quit")]  # what the hooks said, for a hang's report (verdict)
        end = t0 + EXIT_BOUND
        while time.time() < end and self.proc.poll() is None:
            # Until the click closes the dialog: one during its opening lands on the dimmed background (slow builds,
            # TSan), and a press can be taken away before its release (seen once in thirteen), so the button saying
            # "pressed" isn't enough. Each is tried again.
            answer = self.h("click=quitAndStop") if confirm_cast else ""
            if answer and answer not in self.answers[-1:]:
                self.answers.append(answer)
            if "dialog open after 0" in answer:
                confirm_cast = False
                if confirmed:
                    confirmed()
            time.sleep(0.3)
        return time.time() - t0

    def kill(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()


def verdict(name, app, took):
    """It exited in time, with code 0, and no sanitizer said anything."""
    code = app.proc.poll()
    text = open(app.log, errors="replace").read()
    reports = [s for s in SANITIZERS if s in text]
    problems = []
    if code is None:
        problems.append("still running %d s after quit" % EXIT_BOUND)
        problems.append("the hooks said: " + " | ".join(getattr(app, "answers", [])[-4:]))
        # Where every thread is waiting, saved before it's killed: a hang that happens once in thirty runs comes with
        # its cause (macOS has `sample`; elsewhere there's no stack, only the log).
        stacks = os.path.join(os.path.dirname(app.log), "hang-stacks.txt")
        try:
            subprocess.run(["sample", str(app.proc.pid), "3", "-file", stacks], capture_output=True, timeout=30)
        except (OSError, subprocess.SubprocessError):
            pass
        if os.path.exists(stacks):
            problems.append("thread stacks in " + stacks)
    elif code != 0:
        problems.append("exit code %d%s" % (code, " (signal %d)" % -code if code < 0 else ""))
    if reports:
        problems.append("sanitizer report: " + ", ".join(reports))
    app.kill()
    return problems


def clip(path, seconds=60):
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=640x360:rate=25", "-f", "lavfi",
                    "-i", "sine=frequency=440", "-t", str(seconds), "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p",
                    "-g", "25", "-c:a", "aac", "-movflags", "+faststart", path], check=True)
    return path


def need(*tools):
    missing = [t for t in tools if not shutil.which(t)]
    if missing:
        raise Skip("needs " + ", ".join(missing))


def iptv_files(home, channels, streams, countries=({"code": "ZZ", "name": "Testland", "flag": ""},)):
    """A fresh copy of iptv-org's lists, as the app keeps it: no download is asked for."""
    d = os.path.join(home, "iptv")
    os.makedirs(d, exist_ok=True)
    data = {"channels": channels, "streams": streams, "countries": list(countries),
            "categories": [{"id": "general", "name": "General"}], "logos": [], "blocklist": []}
    for name, value in data.items():
        with open(os.path.join(d, name + ".json"), "w") as f:
            json.dump(value, f)


class Pipe:
    """A cache file that is a named pipe: the app's worker blocks reading it, as on a slow disk, until this test lets
    it go. opened() is true once a reader has it open (the read is in flight)."""

    def __init__(self, path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        os.mkfifo(path, 0o600)
        self.path, self.fd = path, None

    def opened(self):
        if self.fd is None:
            try:
                self.fd = os.open(self.path, os.O_WRONLY | os.O_NONBLOCK)
            except OSError as e:
                if e.errno != errno.ENXIO:  # ENXIO: nobody reading yet
                    raise
        return self.fd is not None

    def release(self, data=b""):
        """Let the reader finish (whatever was written so far, then the end)."""
        if self.fd is None and not self.opened():
            return
        try:
            os.set_blocking(self.fd, True)
            os.write(self.fd, data)
        except OSError:
            pass  # the reader went away: it quit
        os.close(self.fd)
        self.fd = None


# ---- Scenarios. Each starts its app, brings the operation to the point where it's under way, and returns
#      (app, quit kwargs, after) where after() runs once the app exited, for checks of its own (problems list).

def local_video(ctx):
    need("ffmpeg")
    film = clip(os.path.join(ctx.work, "film.mp4"))
    app = ctx.start()
    app.h("file=" + film)
    if not wait(lambda: app.h.json("state")["player"]["loaded"], 30):
        raise RuntimeError("the clip didn't open")
    app.h("play")
    p0 = app.h.json("state")["player"]["position"]
    if not wait(lambda: app.h.json("state")["player"]["position"] > p0 + 1, 20):
        raise RuntimeError("the clip doesn't play")
    return app, {}, None


class Streams:
    """Files over HTTP on 127.0.0.1. Requests from FFmpeg itself (user agent Lavf: the cast probe) are held, and
    answered only after answer(); mpv's (libmpv) are served at once."""

    def __init__(self, root):
        self.held = threading.Event()
        self.go = threading.Event()
        self.agents = []
        outer = self

        class Handler(http.server.SimpleHTTPRequestHandler):
            def __init__(self, *a, **k):
                super().__init__(*a, directory=root, **k)

            def do_GET(self):
                agent = self.headers.get("User-Agent", "")
                outer.agents.append(agent)
                if agent.startswith("Lavf"):
                    outer.held.set()
                    outer.go.wait(120)  # then answered: late, after the app moved on
                super().do_GET()

            def log_message(self, *a):
                pass

        class Server(http.server.ThreadingHTTPServer):
            daemon_threads = True

            def handle_error(self, request, address):
                pass  # a player that stops reading mid-file isn't an error here

        self.server = Server(("127.0.0.1", 0), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.base = "http://127.0.0.1:%d" % self.server.server_address[1]

    def answer(self):
        self.go.set()

    def release(self):
        self.go.set()
        self.server.shutdown()


def fake_tv(ctx, script, pattern, *args):
    log = open(os.path.join(ctx.work, script + ".log"), "w+")
    proc = subprocess.Popen([sys.executable, os.path.join(HERE, script)] + list(args), stdout=log, stderr=subprocess.STDOUT)
    ctx.cleanup.append(lambda: (proc.terminate(), proc.wait(timeout=5)))

    def found():
        log.flush()
        log.seek(0)
        m = re.search(pattern, log.read())
        return m and m.group(1)
    where = wait(found, 20)
    if not where:
        raise RuntimeError("the pretend TV didn't start: see " + log.name)
    return where, log


def pick_tv(app, kind, name):
    tvs = wait(lambda: [d for d in app.h.json("cast") if d.get("name") == name and d.get("kind", "cast") == kind], 20)
    if not tvs or not app.h("cast=to:" + tvs[0]["id"]).startswith("ok"):
        raise RuntimeError("the pretend TV isn't listed")
    if not wait(lambda: app.h.json("cast=state").get("state") == "ready", 20):
        raise RuntimeError("the pretend TV doesn't get ready")


def cast_probe(ctx):
    need("ffmpeg")
    clip(os.path.join(ctx.work, "film.mp4"), 30)
    description, _ = fake_tv(ctx, "fake_dlna_tv.py", r"description at (http://\S+)", "--name", "Quit Test DLNA", "--no-ssdp")
    streams = Streams(ctx.work)
    ctx.cleanup.append(streams.release)
    app = ctx.start(CINEVALE_CAST_DEVICE=description)
    pick_tv(app, "dlna", "Quit Test DLNA")
    # A link opens here first; then it goes to the TV, which (DLNA) only takes streams through Cinevale: probed first.
    app.h("open=" + streams.base + "/film.mp4")
    if not wait(streams.held.is_set, 30):
        raise RuntimeError("the cast probe never asked for the stream (agents seen: %s)" % sorted(set(streams.agents)))
    # Quit is pressed (casting stops), and only then does the stream's host answer the probe: its late result must be
    # dropped, not sent to a TV that's gone (audit MEM-2).
    return app, {"confirm_cast": True, "confirmed": streams.answer}, None


def cast_stream(ctx):
    need("ffmpeg", "openssl")
    film = os.path.join(ctx.work, "ac3.mkv")  # AC-3 sound: converted as it streams
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=640x360:rate=25", "-f", "lavfi",
                    "-i", "sine=frequency=440", "-t", "60", "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p",
                    "-c:a", "ac3", film], check=True)
    port, log = fake_tv(ctx, "fake_cast_tv.py", r"Cast on port (\d+)", "--name", "Quit Test TV", "--no-mdns")
    app = ctx.start(CINEVALE_CAST_DEVICE="127.0.0.1:%s:Quit Test TV" % port)
    pick_tv(app, "cast", "Quit Test TV")
    app.h("cast=file:" + film)
    st = wait(lambda: app.h.json("cast=state").get("state") == "playing" and app.h.json("cast=state"), 30)
    if not st or "sound" not in st.get("note", ""):
        raise RuntimeError("the converted stream isn't playing on the TV (%s)" % st)
    if not wait(lambda: app.h.json("cast=state").get("position", 0) > 1.5, 15):
        raise RuntimeError("the TV's position doesn't move")
    return app, {"confirm_cast": True}, None


class FakeQbt(http.server.BaseHTTPRequestHandler):
    """qBittorrent's Web UI, as much as VOA's import asks: one finished torrent."""
    content = ""
    hash = "ab" * 20

    def log_message(self, *args):
        pass

    def reply(self, body, kind="text/plain", cookie=False):
        b = body.encode()
        self.send_response(200)
        self.send_header("Content-Type", kind)
        if cookie:
            self.send_header("Set-Cookie", "SID=test; HttpOnly; path=/")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.reply("Ok.", cookie=urllib.parse.urlparse(self.path).path == "/api/v2/auth/login")

    def do_GET(self):
        path = urllib.parse.urlparse(self.path).path
        if path == "/api/v2/app/webapiVersion":
            return self.reply("2.11.0")
        if path == "/api/v2/torrents/info":
            return self.reply(json.dumps([{"hash": FakeQbt.hash, "name": "Sintel.2010.1080p.BluRay.x264-GRP", "state": "uploading",
                                           "progress": 1, "size": 100000, "completed": 100000, "content_path": FakeQbt.content,
                                           "save_path": "", "dlspeed": 0, "upspeed": 0, "eta": 8640000, "num_seeds": 0,
                                           "num_leechs": 0, "ratio": 0}]), "application/json")
        self.reply("")


def voa_import(ctx):
    if not hasattr(os, "chflags"):
        raise Skip("needs chflags (macOS, BSD) to keep the download from being hardlinked")
    download = os.path.join(ctx.work, "dl", "Sintel.2010.1080p.BluRay.x264-GRP")
    os.makedirs(download)
    video = os.path.join(download, "Sintel.2010.1080p.BluRay.x264-GRP.mkv")
    with open(video, "wb") as f:
        f.truncate(8 * 1024 ** 3)  # sparse: takes no space here, but copying it takes a while
    # Immutable: link(2) refuses it (EPERM), so the import falls back to its stoppable copy, as across disks.
    os.chflags(video, stat.UF_IMMUTABLE)
    ctx.cleanup.append(lambda: os.chflags(video, 0))
    FakeQbt.content = download
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), FakeQbt)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    ctx.cleanup.append(server.shutdown)
    movies = os.path.join(ctx.home, "Movies")
    os.makedirs(movies)
    open(os.path.join(ctx.home, "config.ini"), "w").write(
        "[voa]\nmoviesFolder=%s\n\n[downloads]\nclient=qbittorrent\nqbtUrl=http://127.0.0.1:%d/\nqbtUser=admin\nqbtPassword=x\n"
        % (movies, server.server_port))
    db = sqlite3.connect(os.path.join(ctx.home, "library.db"))
    db.execute("CREATE TABLE IF NOT EXISTS voa_grabs (id INTEGER PRIMARY KEY, ids TEXT NOT NULL, grab TEXT NOT NULL, state TEXT NOT NULL,"
               " message TEXT NOT NULL DEFAULT '', files TEXT NOT NULL DEFAULT '', added INTEGER NOT NULL)")
    grab = {"kind": "movie", "tmdbId": 45745, "title": "Sintel", "year": 2010, "release": "Sintel.2010.1080p.BluRay.x264-GRP",
            "quality": "Bluray-1080p", "protocol": "torrent", "season": -1, "episode": -1, "info": {"title": "Sintel"}}
    db.execute("INSERT INTO voa_grabs (ids, grab, state, added) VALUES (?, ?, 'downloading', 0)", (FakeQbt.hash, json.dumps(grab)))
    db.commit()
    db.close()
    target = os.path.join(movies, "Sintel (2010)", "Sintel (2010) Bluray-1080p.mkv")
    app = ctx.start()

    def copying():
        part = target + ".part"
        return os.path.exists(part) and os.path.getsize(part) > 0 and not os.path.exists(target)
    if not wait(copying, 60, 0.05):
        raise RuntimeError("the import never started copying (imports: %s)" % app.h("imports"))

    def after():
        problems = []
        if os.path.exists(target) or os.path.exists(target + ".part"):
            problems.append("the stopped copy left %s behind" % ("the file" if os.path.exists(target) else "its .part"))
        # The next start imports it again (a link this time: the download may be linked now), and finishes.
        os.chflags(video, 0)
        again = ctx.start()
        done = wait(lambda: next((i for i in again.h.json("imports") if i.get("state") in ("imported", "failed")), None), 90) or {}
        if done.get("state") != "imported" or not os.path.exists(target):
            problems.append("the next start didn't finish the import (%s)" % done)
        took = again.quit()
        problems += ["next start: " + p for p in verdict("voa_import (next start)", again, took)]
        return problems
    return app, {}, after


def tmdb(ctx):
    # A file linked to a movie: as it opens, the pause screen asks TMDB for the movie's details, read from the cache
    # when it's fresh (no key needed, nothing asked of TMDB). The cache file is named as TmdbClient names it: the SHA-1
    # of the request's URL without the key.
    need("ffmpeg")
    import hashlib
    film = clip(os.path.join(ctx.work, "linked.mp4"), 30)
    db = sqlite3.connect(os.path.join(ctx.home, "library.db"))
    db.execute("CREATE TABLE titles (media_type TEXT NOT NULL, tmdb_id INTEGER NOT NULL, info TEXT NOT NULL, added INTEGER NOT NULL,"
               " last_season INTEGER, last_episode INTEGER, PRIMARY KEY (media_type, tmdb_id))")
    db.execute("CREATE TABLE files (id INTEGER PRIMARY KEY, media_type TEXT NOT NULL, tmdb_id INTEGER NOT NULL, season INTEGER,"
               " episode INTEGER, path TEXT NOT NULL UNIQUE, size INTEGER NOT NULL, hash TEXT NOT NULL, added INTEGER NOT NULL)")
    db.execute("INSERT INTO titles VALUES ('movie', 949, ?, 1, NULL, NULL)", (json.dumps({"kind": "movie", "id": "949", "title": "Test"}),))
    n = os.path.getsize(film)  # MediaLinksData::fileHash: SHA-1 of the size, the first and the last 64 KB
    h = hashlib.sha1(str(n).encode())
    with open(film, "rb") as f:
        h.update(f.read(65536))
        f.seek(max(65536, n - 65536))
        h.update(f.read(65536))
    db.execute("INSERT INTO files (media_type, tmdb_id, path, size, hash, added) VALUES ('movie', 949, ?, ?, ?, 1)",
               (os.path.realpath(film), n, h.hexdigest()))
    db.commit()
    db.close()
    url = "https://api.themoviedb.org/3/movie/949?append_to_response=credits%2Cimages%2Crelease_dates%2Cvideos&include_image_language=en%2Cnull"
    pipe = Pipe(os.path.join(ctx.home, "metadata", "api", hashlib.sha1(url.encode()).hexdigest() + ".json"))
    ctx.cleanup.append(pipe.release)
    app = ctx.start()
    app.h("file=" + film)
    if not wait(pipe.opened, 30):
        raise RuntimeError("the movie's details were never read from the cache")
    return app, {"while_quitting": lambda: pipe.release(b'{"id": 949, "title": "Te')}, None


def artwork(ctx):
    iptv_files(ctx.home, [{"id": "Logo.zz", "name": "Logo Channel", "country": "ZZ", "categories": ["general"]}],
               [{"channel": "Logo.zz", "url": "http://127.0.0.1:9/none.m3u8", "quality": "720p"}])
    open(os.path.join(ctx.home, "config.ini"), "w").write("[iptv]\ncountry=ZZ\n")
    pipe = Pipe(os.path.join(ctx.home, "metadata", "iptv", "Logo.zz"))  # the logo, as ArtworkProvider saved it
    ctx.cleanup.append(pipe.release)
    app = ctx.start()
    app.h("section=iptv")
    if not wait(pipe.opened, 30):
        raise RuntimeError("the channel's logo was never read from the cache")
    return app, {"while_quitting": lambda: pipe.release(b"\x89PNG\r\n\x1a\n")}, None


def iptv(ctx):
    # About 30 MB of channels and streams: the parse and join take a while, on their worker.
    n = 60000
    channels = [{"id": "Ch%05d.zz" % i, "name": "Channel %d" % i, "country": "ZZ", "categories": ["general"],
                 "alt_names": ["Other name %d" % i], "network": "Network %d" % (i % 50), "website": "https://example.com/%d" % i}
                for i in range(n)]
    streams = [{"channel": "Ch%05d.zz" % i, "url": "http://127.0.0.1:9/stream/%d/%d.m3u8" % (i, k), "quality": "720p",
                "title": "Stream %d" % k, "referrer": None, "user_agent": None} for i in range(n) for k in range(2)]
    iptv_files(ctx.home, channels, streams)
    open(os.path.join(ctx.home, "config.ini"), "w").write("[iptv]\ncountry=ZZ\n")
    app = ctx.start()
    t0 = time.time()
    app.h("section=iptv")
    if "still loading" not in app.h("channels=Channel 1"):
        raise RuntimeError("the list was already loaded: nothing in flight to quit during")
    return app, {"note": "quit %.2f s into the parse" % (time.time() - t0)}, None


def make_torrent(path):
    fs = lt.file_storage()
    lt.add_files(fs, path)
    t = lt.create_torrent(fs)
    lt.set_piece_hashes(t, os.path.dirname(path))
    return lt.bencode(t.generate())


def seeder(ctx, name, size):
    if lt is None:
        raise Skip("needs libtorrent's Python bindings")
    src = os.path.join(ctx.work, "seed")
    os.makedirs(src, exist_ok=True)
    path = os.path.join(src, name)
    with open(path, "wb") as f:
        f.write(os.urandom(size))
    info = lt.torrent_info(lt.bdecode(make_torrent(path)))
    session = lt.session({"listen_interfaces": "127.0.0.1:0", "enable_dht": False, "enable_lsd": False,
                          "enable_upnp": False, "enable_natpmp": False})
    atp = lt.add_torrent_params()
    atp.ti, atp.save_path = info, src
    atp.flags |= lt.torrent_flags.seed_mode
    session.add_torrent(atp)
    ctx.cleanup.append(lambda: session.pause())
    port = wait(lambda: session.listen_port(), 10)
    return "magnet:?xt=urn:btih:%s&dn=%s&x.pe=127.0.0.1:%d" % (str(info.info_hash()), urllib.parse.quote(name), port), str(info.info_hash())


def torrent_downloading(ctx):
    magnet, ih = seeder(ctx, "Quit Film.mkv", 16 * 1024 * 1024)
    folder = os.path.join(ctx.work, "downloads")
    # 64 KB/s, on this computer too: 16 MB stays downloading for minutes.
    open(os.path.join(ctx.home, "config.ini"), "w").write("[downloads]\nfolder=%s\ndownloadLimit=64\nlimitLocal=true\n" % folder)
    app = ctx.start(CINEVALE_TORRENT_OFFLINE="1")
    if app.h("torrent=add:" + magnet) != "ok torrent added":
        raise RuntimeError("the torrent wasn't added")

    def going():
        t = next((t for t in app.h.json("torrents").get("items", []) if t["id"] == ih), None)
        return t if t and 0 < t["progress"] < 1 else None
    if not wait(going, 60):
        raise RuntimeError("the torrent never started downloading (%s)" % app.h("torrents"))
    return app, ih


def torrent_add(ctx):
    app, _ = torrent_downloading(ctx)
    return app, {}, None


def torrent_remove(ctx):
    app, ih = torrent_downloading(ctx)
    # Removed with its files, and quit in the same breath: the removal is still under way in libtorrent.
    return app, {"before": lambda: app.h("torrent=remove:%s:delete" % ih)}, None


SCENARIOS = {"local_video": local_video, "cast_probe": cast_probe, "cast_stream": cast_stream, "voa_import": voa_import,
             "tmdb": tmdb, "artwork": artwork, "iptv": iptv, "torrent_add": torrent_add, "torrent_remove": torrent_remove}
FEATURE = {"cast_probe": "cast", "cast_stream": "cast", "voa_import": "voa", "tmdb": "movies", "artwork": "iptv", "iptv": "iptv",
           "torrent_add": "torrent", "torrent_remove": "torrent"}


class Context:
    def __init__(self, app, work):
        self.app, self.work, self.cleanup = app, work, []
        self.home = os.path.join(work, "home")
        os.makedirs(self.home)

    def start(self, **env):
        a = App(self.app, self.home, env)
        self.cleanup.append(a.kill)
        return a


def in_build(app_path, work):
    """Which of the scenarios' features this build has: one look at the hooks."""
    home = tempfile.mkdtemp(dir=work, prefix="probe-")
    a = App(app_path, home)
    have = {f: "not in this build" not in a.h(command) for f, command in
            (("cast", "cast"), ("voa", "imports"), ("iptv", "showall"), ("torrent", "torrents"))}
    # the TMDB read comes from a file linked to a movie: movies and available both
    have["movies"] = all("not in this build" not in a.h(c) for c in ("links", "title=movie/1"))
    a.h("quit")
    try:
        a.proc.wait(EXIT_BOUND)
    except subprocess.TimeoutExpired:
        pass
    a.kill()
    return have


def run(name, fn, app_path, work):
    ctx = Context(app_path, tempfile.mkdtemp(dir=work, prefix=name + "-"))
    t0 = time.time()
    try:
        app, how, after = fn(ctx)
        if how.get("before"):
            how["before"]()
        quitter = threading.Thread(target=lambda: how.get("while_quitting") and (time.sleep(0.5), how["while_quitting"]()))
        quitter.start()
        took = app.quit(how.get("confirm_cast", False), how.get("confirmed"))
        quitter.join()
        problems = verdict(name, app, took)
        if after and not problems:
            problems += after()
        if problems:
            failures.append(name)
            print("FAIL  %s: %s (logs in %s)" % (name, "; ".join(problems), ctx.work), flush=True)
        else:
            passes.append(name)
            print("PASS  %s: exited %.1f s after quit%s (%.0f s in all)" % (name, took, ", " + how["note"] if how.get("note") else "",
                                                                         time.time() - t0), flush=True)
    except Skip as why:
        skips.append(name)
        print("SKIP  %s: %s" % (name, why), flush=True)
    except Exception as e:  # couldn't get it under way: a failure, never a silent pass
        failures.append(name)
        print("FAIL  %s: %s (logs in %s)" % (name, e, ctx.work), flush=True)
    finally:
        for step in reversed(ctx.cleanup):
            try:
                step()
            except Exception:
                pass
    if name not in failures:
        shutil.rmtree(ctx.work, ignore_errors=True)


# ---- Rooms, over the public DHT (tests/room_quit.sh): leaving and quitting mid-join and mid-sync.

def rooms(app_path, work):
    need("ffmpeg")
    film = clip(os.path.join(work, "film.mp4"), 240)

    def pair(label, guests=1):
        """A host with the film, in a room that lets everyone in (CINEVALE_CREATE), and guests that join it by its
        code (CINEVALE_JOIN) with their own copy of it, as tests/watch_party.sh starts them."""
        base = tempfile.mkdtemp(dir=work, prefix=label + "-")
        code = os.path.join(base, "code")
        homes = [os.path.join(base, n) for n in ["host"] + ["guest%d" % i for i in range(guests)]]
        for d in homes:
            os.makedirs(d)
        host = App(app_path, homes[0], {"CINEVALE_CREATE": code, "CINEVALE_MEDIA": "host", "CINEVALE_OPEN": film})
        if not wait(lambda: os.path.exists(code), 120):
            raise RuntimeError("no room code (is the DHT reachable?)")
        return base, host, [App(app_path, d, {"CINEVALE_JOIN": code, "CINEVALE_OPEN": film}) for d in homes[1:]]

    def finish(name, apps, base, note=""):
        problems = []
        for who, a in apps:
            problems += ["%s: %s" % (who, p) for p in verdict(name, a, 0)]
        if problems:
            failures.append(name)
            print("FAIL  %s: %s (logs in %s)" % (name, "; ".join(problems), base), flush=True)
        else:
            passes.append(name)
            print("PASS  %s%s" % (name, note), flush=True)
            shutil.rmtree(base, ignore_errors=True)

    room = lambda a: a.h.json("state").get("room", {})
    # 1. The guest quits while joining; then the host, its room still open.
    base, apps = None, []
    try:
        base, host, (guest,) = pair("join")
        apps = [host, guest]
        if not wait(lambda: room(guest).get("state") == "joining", 30, 0.05):
            raise RuntimeError("the guest never showed joining (%s)" % room(guest))
        took = guest.quit()
        host.quit()
        finish("room_quit_mid_join", [("guest", guest), ("host", host)], base, ": guest exited %.1f s after quit" % took)
    except Exception as e:
        failures.append("room_quit_mid_join")
        print("FAIL  room_quit_mid_join: %s (logs in %s)" % (e, base), flush=True)
    finally:
        for a in apps:
            a.kill()

    # 2. In the room and following the host's film: a guest leaves and quits at once, a seek still syncing; then the
    #    host quits while that goodbye may still be on its way, and the other guest quits as the host goes.
    base, apps = None, []
    try:
        base, host, (guest, other) = pair("sync", 2)
        apps = [host, guest, other]
        if not wait(lambda: room(guest).get("state") == "inRoom" and room(other).get("state") == "inRoom"
                    and room(host).get("peers", 0) >= 2, 120):
            raise RuntimeError("the guests never got in (%s / %s)" % (room(guest), room(other)))
        host.h("play")
        if not wait(lambda: guest.h.json("state")["player"]["loaded"] and not guest.h.json("state")["player"]["paused"], 60):
            raise RuntimeError("the guest never followed the host's film")
        host.h("seek=60")  # a sync in flight as they go
        guest.h("room=leave")
        guest.quit()
        host.h("seek=120")
        host.h("quit")
        time.sleep(0.2)
        other.quit()
        wait(lambda: host.proc.poll() is not None, EXIT_BOUND)
        finish("room_quit_mid_sync", [("guest", guest), ("host", host), ("second guest", other)], base)
    except Exception as e:
        failures.append("room_quit_mid_sync")
        print("FAIL  room_quit_mid_sync: %s (logs in %s)" % (e, base), flush=True)
    finally:
        for a in apps:
            a.kill()


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    app_path = sys.argv[1]
    work = tempfile.mkdtemp(prefix="cinevale-quit-")
    if sys.argv[2:] == ["--rooms"]:
        rooms(app_path, work)
    else:
        names = sys.argv[2:] or list(SCENARIOS)
        have = in_build(app_path, work)
        for name in names:
            if FEATURE.get(name) and not have.get(FEATURE[name]):
                skips.append(name)
                print("SKIP  %s: %s not in this build" % (name, FEATURE[name]), flush=True)
                continue
            run(name, SCENARIOS[name], app_path, work)
    print("%s: %d passed, %d failed, %d skipped" % ("FAIL" if failures else "PASS", len(passes), len(failures), len(skips)))
    if not failures:
        shutil.rmtree(work, ignore_errors=True)
    sys.exit(1 if failures else 77 if not passes else 0)


if __name__ == "__main__":
    main()
