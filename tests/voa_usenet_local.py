#!/usr/bin/env python3
"""VOA's Usenet half, on this computer only: a pretend Prowlarr offers NZB releases, and a pretend SABnzbd and NZBGet
take them, "download" them (write a folder) and report them done or failed in their history. Checks that the client is
reached and a wrong key is reported, that the .nzb goes to the client, that a finished job is imported into the
library, and that a failed one is reported and blocked.

    python3 tests/voa_usenet_local.py <the app> [work dir]

Needs a build with voa and hooks. No Usenet provider or libtorrent needed.
"""
import base64
import http.server
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
import downloads_local as d  # noqa: E402  (its hooks helpers)

KEY = "0123456789abcdef0123456789abcdef"  # Prowlarr's and SABnzbd's, pretend
NZB = '<?xml version="1.0"?><nzb xmlns="http://www.newzbin.com/DTD/2003/nzb"><file subject="x"/></nzb>'
FEED = {"movie": "Sintel.2010.1080p.BluRay.x264-GRP", "tvsearch": "Big.Show.S01E02.720p.WEB-DL-GRP"}
JOBS = {}  # job id -> {"name", "status", "storage", "fail"}
GOT = []  # NZBs the clients were given
WORK = ""
FAIL = set()  # releases the clients fail


class Base(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, code, body, kind="application/json"):
        body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def job(self, prefix, name, nzb):
        GOT.append((name, nzb))
        jid = "%s%d" % (prefix, len(JOBS) + 1)
        if name in FAIL:
            JOBS[jid] = {"name": name, "status": "Failed", "storage": "", "fail": "Out of retention"}
        else:
            folder = os.path.join(WORK, "complete", name)
            os.makedirs(folder, exist_ok=True)
            open(os.path.join(folder, name + ".mkv"), "wb").write(os.urandom(2 * 1024 * 1024))
            JOBS[jid] = {"name": name, "status": "Completed", "storage": folder, "fail": ""}
        return jid


class Prowlarr(Base):
    def do_GET(self):
        url = urllib.parse.urlparse(self.path)
        q = {k: v[0] for k, v in urllib.parse.parse_qs(url.query).items()}
        if url.path == "/api/v1/indexer":
            return self.reply(200, json.dumps([{"id": 1, "name": "Pretend NZB", "protocol": "usenet", "enable": True}]))
        if url.path == "/1/download":
            return self.reply(200, NZB, "application/x-nzb")
        if q.get("t") == "caps":
            return self.reply(200, '<caps><searching><search available="yes" supportedParams="q"/>'
                                   '<tv-search available="yes" supportedParams="q,season,ep"/>'
                                   '<movie-search available="yes" supportedParams="q"/></searching></caps>', "application/xml")
        title = FEED.get(q.get("t"), "")
        link = "http://127.0.0.1:%d/1/download?link=abc&amp;file=%s" % (self.server.server_port, title)
        item = ('<item><title>%s</title><guid>nzb-%s</guid><link>%s</link><size>734003200</size><category>2000</category>'
                '<enclosure url="%s" length="734003200" type="application/x-nzb"/></item>' % (title, title, link, link)) if title else ""
        self.reply(200, '<?xml version="1.0"?><rss version="1.0" xmlns:newznab="http://www.newznab.com/DTD/2010/feeds/attributes/">'
                        "<channel>%s</channel></rss>" % item, "application/xml")


class Sab(Base):
    def answer(self, body=b""):
        url = urllib.parse.urlparse(self.path)
        q = {k: v[0] for k, v in urllib.parse.parse_qs(url.query).items()}
        if url.path != "/api" or q.get("apikey") != KEY:  # as SABnzbd 5 answered: 403, plain text
            return self.reply(403, "API Key Incorrect\n", "text/plain")
        if q.get("mode") == "queue":
            return self.reply(200, json.dumps({"queue": {"slots": []}}))
        if q.get("mode") == "addfile":
            nzb = body[body.find(b"<?xml"):body.rfind(b"</nzb>") + 6].decode()
            return self.reply(200, json.dumps({"status": True, "nzo_ids": [self.job("SABnzbd_nzo_", q.get("nzbname", ""), nzb)]}))
        if q.get("mode") == "history":
            wanted = q.get("nzo_ids", "").split(",")
            return self.reply(200, json.dumps({"history": {"slots": [
                {"nzo_id": k, "status": j["status"], "storage": j["storage"], "fail_message": j["fail"]} for k, j in JOBS.items() if k in wanted]}}))
        self.reply(200, json.dumps({"status": False, "error": "not implemented"}))

    def do_GET(self):
        self.answer()

    def do_POST(self):
        self.answer(self.rfile.read(int(self.headers.get("Content-Length", 0))))


class NzbGet(Base):
    def do_POST(self):
        if self.headers.get("Authorization") != "Basic " + base64.b64encode(b"nzbget:tegbzn6789").decode():
            return self.reply(401, "")
        call = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
        p = call["params"]
        if call["method"] == "version":
            return self.reply(200, json.dumps({"result": "24.3"}))
        if call["method"] == "append":
            return self.reply(200, json.dumps({"result": int(self.job("", p[0][:-4], base64.b64decode(p[1]).decode()))}))
        if call["method"] == "history":
            status = {"Completed": "SUCCESS/UNPACK", "Failed": "FAILURE/PAR"}
            return self.reply(200, json.dumps({"result": [{"NZBID": int(k), "Status": status[j["status"]], "DestDir": j["storage"]}
                                                          for k, j in JOBS.items() if k.isdigit()]}))
        self.reply(200, json.dumps({"error": "unknown"}))


def serve(handler):
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s


def main():
    global WORK
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    app = sys.argv[1]
    WORK = work = sys.argv[2] if len(sys.argv) > 2 else tempfile.mkdtemp(prefix="cinevale-usenet-")
    home, movies, series = (os.path.join(work, x) for x in ("home", "lib/Movies", "lib/Series"))
    os.makedirs(home, exist_ok=True)
    prowlarr, sab, nzbget = serve(Prowlarr), serve(Sab), serve(NzbGet)
    procs = []

    def start(usenet):  # the client is the user's setting: written to config.ini, as Settings → VOA would, then the app started
        if procs:
            h("quit")
            procs[-1].wait(20)
        open(os.path.join(home, "config.ini"), "w").write(
            "[voa]\nprowlarrUrl=http://127.0.0.1:%d/\nprowlarrKey=%s\nmoviesFolder=%s\nseriesFolder=%s\n%s"
            % (prowlarr.server_port, KEY, movies, series, "".join("usenet%s=%s\n" % kv for kv in usenet.items())))
        if os.path.exists(os.path.join(home, "hooks.json")):
            os.remove(os.path.join(home, "hooks.json"))
        procs.append(subprocess.Popen([app], env=dict(os.environ, CINEVALE_HOME=home), stdout=open(os.path.join(work, "app.log"), "a"),
                                      stderr=subprocess.STDOUT))
        d.wait(lambda: os.path.exists(os.path.join(home, "hooks.json")), 30)
        return d.Hooks(home)

    def grab(h, search, what):
        h("voa=" + search)
        d.wait(lambda: h.json("releases")["pending"] == 0, 30)
        r = [x for x in h.json("releases")["results"] if x["matches"]]
        d.check(len(r) == 1 and r[0]["protocol"] == "usenet", "%s: the NZB release matches" % what)
        if not r:
            return None
        d.check(h("voa=grab:" + r[0]["key"]) == "ok voa grabbing", "%s: grabbed" % what)
        d.check(d.wait(lambda: any(i["release"] == r[0]["title"] and i.get("protocol") == "usenet" for i in h.json("imports")), 15) is not None,
                "%s: its grab is kept as a Usenet one (the tray counts those)" % what)
        if h("tray").startswith("ok "):  # builds with the tray: its Usenet line while the job downloads
            line = d.wait(lambda: next((e for e in h.json("tray") if e.startswith("(Usenet:")), None), 10)
            d.check(line is not None and "downloading" in line, "%s: the tray shows it (%s)" % (what, line))
        return d.wait(lambda: next((i for i in h.json("imports") if i["release"] == r[0]["title"] and i["state"] in ("imported", "failed")), None), 60)

    h = None
    base = "http://127.0.0.1:%d/"
    sab_set = {"Client": "sabnzbd", "Url": base % sab.server_port, "Secret": KEY}
    try:
        h = start(dict(sab_set, Secret="f" * 32))
        problem = d.wait(lambda: h.json("indexers")["usenetProblem"] or None, 10)
        d.check(problem is not None and "turned" in problem and "f" * 32 not in problem, "SABnzbd: a wrong API key is reported, the key not shown (%s)" % problem)
        h = start(sab_set)
        d.check(d.wait(lambda: (lambda l: len(l) == 1 and l[0]["search"] != "…")(h.json("indexers")["list"]), 20) is not None, "the pretend Prowlarr's NZB indexer")
        d.check(d.wait(lambda: h.json("indexers")["usenet"] == "sabnzbd" and h.json("indexers")["usenetProblem"] == "", 10) is not None,
                "SABnzbd: reached with the right key")

        done = grab(h, "movie:45745|tt1727587|Sintel|2010", "SABnzbd movie")
        d.check(GOT and GOT[-1][1] == NZB, "SABnzbd: was given the .nzb from Prowlarr")
        d.check(done is not None and done["state"] == "imported", "SABnzbd: finished job imported (%s)" % (done and done["message"]))
        d.check(os.path.exists(os.path.join(movies, "Sintel (2010)", "Sintel (2010) Bluray-1080p.mkv")), "SABnzbd: in the Movies folder, renamed")

        h = start({"Client": "nzbget", "Url": base % nzbget.server_port, "User": "nzbget", "Secret": "tegbzn6789"})
        d.wait(lambda: (lambda l: len(l) == 1 and l[0]["search"] != "…")(h.json("indexers")["list"]), 20)
        d.check(d.wait(lambda: h.json("indexers")["usenet"] == "nzbget" and h.json("indexers")["usenetProblem"] == "", 10) is not None, "NZBGet: reached with its login")
        done = grab(h, "episode:1399|0|Big Show|1|2", "NZBGet episode")
        d.check(done is not None and done["state"] == "imported", "NZBGet: finished job imported (%s)" % (done and done["message"]))
        d.check(os.path.exists(os.path.join(series, "Big Show", "Season 01", "Big Show - S01E02 WEBDL-720p.mkv")), "NZBGet: in the Series folder, renamed")

        h = start(sab_set)
        d.wait(lambda: (lambda l: len(l) == 1 and l[0]["search"] != "…")(h.json("indexers")["list"]), 20)
        FEED["movie"] = "Sintel.2010.720p.WEB-DL-OTHER"
        FAIL.add(FEED["movie"])
        done = grab(h, "movie:45745|tt1727587|Sintel|2010", "failed job")
        d.check(done is not None and done["state"] == "failed" and "Out of retention" in done["message"], "a failed job says why (%s)" % (done and done["message"]))
        h("quit")
        procs[-1].wait(20)
    except SystemExit:
        pass
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()
        for s in (prowlarr, sab, nzbget):
            s.shutdown()
    d.check(not d.sanitizer_reports(work), "no sanitizer report from the app (see app.log)")
    print("PASS" if not d.failures else "FAIL (%d): logs in %s" % (len(d.failures), work))
    if not d.failures and len(sys.argv) < 3:
        shutil.rmtree(work, ignore_errors=True)
    sys.exit(1 if d.failures else 0)


if __name__ == "__main__":
    main()
