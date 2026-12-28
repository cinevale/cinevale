#!/usr/bin/env python3
"""VOA imports only from a download client on this computer, and only from a download (audit SEC-10). A pretend
qBittorrent Web UI reports one finished torrent that VOA grabbed (a row put in library.db, as a grab leaves it):

  1. qBittorrent at this computer's network address, not "this computer" by VOA's rule: refused, nothing filed.
  2. qBittorrent on 127.0.0.1, naming "/" as the download: refused.
  3. qBittorrent on 127.0.0.1, naming a real download folder: imported (so 1 and 2 refuse for the right reason).

    python3 tests/voa_qbt_local.py <the app>

Needs a build with voa and hooks. Skipped (77) when this computer has no network address besides loopback.
"""
import http.server
import json
import os
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

APP = sys.argv[1]
HASH = "ab" * 20
WORK = tempfile.mkdtemp(prefix="cinevale-qbt-")
CONTENT = {"path": ""}  # what the pretend client says the download is
fails = 0


SANITIZERS = ("AddressSanitizer", "runtime error:", "ThreadSanitizer", "LeakSanitizer")  # as downloads_local.py


def sanitizer_reports(work):
    """app.log files under work that a sanitizer wrote in (a report doesn't always stop the app)."""
    return [os.path.join(d, n) for d, _, names in os.walk(work) for n in names
            if n == "app.log" and any(s in open(os.path.join(d, n), errors="replace").read() for s in SANITIZERS)]


def check(ok, what):
    global fails
    fails += not ok
    print(("ok    " if ok else "FAIL  ") + what, flush=True)


def wait(predicate, seconds):
    end = time.time() + seconds
    while time.time() < end:
        try:
            value = predicate()
            if value:
                return value
        except (OSError, KeyError, ValueError):
            pass
        time.sleep(0.3)
    return None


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


class FakeQbt(http.server.BaseHTTPRequestHandler):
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
            return self.reply(json.dumps([{"hash": HASH, "name": "Sintel.2010.1080p.BluRay.x264-GRP", "state": "uploading", "progress": 1,
                                           "size": 100000, "completed": 100000, "content_path": CONTENT["path"], "save_path": "",
                                           "dlspeed": 0, "upspeed": 0, "eta": 8640000, "num_seeds": 0, "num_leechs": 0, "ratio": 0}]),
                              "application/json")
        self.reply("")


def network_address():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("192.0.2.1", 9))  # no packet is sent: this only picks the interface a route would use
        return s.getsockname()[0]
    except OSError:
        return None
    finally:
        s.close()


def run(label, qbt_url, content):
    """One app run in its own home: returns the grab's import as VOA lists it, and the Movies folder."""
    home = os.path.join(WORK, label)
    movies = os.path.join(home, "Movies")
    os.makedirs(movies)
    open(os.path.join(home, "config.ini"), "w").write(
        "[voa]\nmoviesFolder=%s\n\n[downloads]\nclient=qbittorrent\nqbtUrl=%s\nqbtUser=admin\nqbtPassword=x\n" % (movies, qbt_url))
    db = sqlite3.connect(os.path.join(home, "library.db"))
    db.execute("CREATE TABLE IF NOT EXISTS voa_grabs (id INTEGER PRIMARY KEY, ids TEXT NOT NULL, grab TEXT NOT NULL, state TEXT NOT NULL,"
               " message TEXT NOT NULL DEFAULT '', files TEXT NOT NULL DEFAULT '', added INTEGER NOT NULL)")
    grab = {"kind": "movie", "tmdbId": 45745, "title": "Sintel", "year": 2010, "release": "Sintel.2010.1080p.BluRay.x264-GRP",
            "quality": "Bluray-1080p", "protocol": "torrent", "season": -1, "episode": -1, "info": {"title": "Sintel"}}
    db.execute("INSERT INTO voa_grabs (ids, grab, state, added) VALUES (?, ?, 'downloading', 0)", (HASH, json.dumps(grab)))
    db.commit()
    db.close()
    CONTENT["path"] = content
    proc = subprocess.Popen([APP], env=dict(os.environ, CINEVALE_HOME=home), stdout=open(os.path.join(home, "app.log"), "w"),
                            stderr=subprocess.STDOUT)
    try:
        wait(lambda: os.path.exists(os.path.join(home, "hooks.json")), 30)
        time.sleep(1)
        h = Hooks(home)
        done = wait(lambda: next((i for i in h.json("imports") if i["state"] in ("imported", "failed")), None), 40) or {}
        h("quit")
        proc.wait(timeout=20)
    finally:
        if proc.poll() is None:
            proc.kill()
    return done, movies


def main():
    address = network_address()
    if not address or address.startswith("127."):
        print("SKIP: no network address besides loopback")
        sys.exit(77)
    download = os.path.join(WORK, "dl", "Sintel.2010.1080p.BluRay.x264-GRP")
    os.makedirs(download)
    open(os.path.join(download, "Sintel.2010.1080p.BluRay.x264-GRP.mkv"), "wb").write(os.urandom(100000))
    server = http.server.ThreadingHTTPServer(("0.0.0.0", 0), FakeQbt)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    port = server.server_port
    try:
        got, movies = run("remote", "http://%s:%d/" % (address, port), download)
        check(got.get("state") == "failed" and "another computer" in got.get("message", ""),
              "qBittorrent at a network address: refused (%s)" % got.get("message"))
        check(not any(files for _, _, files in os.walk(movies)), "qBittorrent at a network address: nothing filed")

        got, _ = run("root", "http://127.0.0.1:%d/" % port, "/")
        check(got.get("state") == "failed" and "isn't a download" in got.get("message", ""),
              "a download said to be \"/\": refused (%s)" % got.get("message"))

        got, movies = run("local", "http://127.0.0.1:%d/" % port, download)
        check(got.get("state") == "imported" and os.path.exists(os.path.join(movies, "Sintel (2010)", "Sintel (2010) Bluray-1080p.mkv")),
              "qBittorrent on this computer, a real download: imported (%s)" % got.get("message"))
    finally:
        server.shutdown()
    check(not sanitizer_reports(WORK), "no sanitizer report from the app (see app.log)")
    if fails:
        print("FAIL (%d): logs in %s" % (fails, WORK))
        sys.exit(1)
    shutil.rmtree(WORK, ignore_errors=True)
    print("PASS")


if __name__ == "__main__":
    main()
