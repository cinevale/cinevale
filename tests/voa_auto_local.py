#!/usr/bin/env python3
"""VOA's automation end to end, on this computer only (a pretend Prowlarr, a libtorrent seeder here, the built-in client
offline): a monitored movie is grabbed as soon as it's added; an RSS check grabs a better release, whose import replaces
the old file; a second check grabs nothing once the profile's cutoff is met; a download nobody seeds is dropped, blocked,
and the next best grabbed; and an unmonitored title is left alone.

    python3 tests/voa_auto_local.py <the app> [work dir]

Needs a build with voa and hooks, and a Python with libtorrent's bindings (exits 77, skipped, without).
"""
import http.server
import datetime
import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import voa_local as v  # noqa: E402

d, lt = v.d, v.lt
ITEMS = {"movie": [], "rss": []}  # what the pretend indexer answers: (title, magnet, size, seeders)
SEASONS = []  # the seasons searched by season (t=tvsearch), in order


class Prowlarr(v.FakeProwlarr):
    def do_GET(self):
        url = urllib.parse.urlparse(self.path)
        q = {k: x[0] for k, x in urllib.parse.parse_qs(url.query).items()}
        if url.path != "/1/api" or q.get("t") == "caps":
            return super().do_GET()
        if q.get("apikey") != v.KEY:
            return self.reply(401, '<error code="100" description="Invalid API Key"/>')
        if q.get("t") == "tvsearch":
            SEASONS.append(q.get("season"))
        items = ITEMS["rss"] if q.get("t") == "search" and not q.get("q") else \
            [i for i in ITEMS["movie"] if q.get("q", "").split(" ")[0].lower() in i[0].lower()]
        body = "".join("<item><title>%s</title><guid>%s</guid><size>%d</size><category>2000</category>"
                       '<torznab:attr name="seeders" value="%d"/><torznab:attr name="peers" value="0"/></item>'
                       % (t, m.replace("&", "&amp;"), s, seeds) for t, m, s, seeds in items)
        self.reply(200, '<?xml version="1.0"?><rss version="1.0" xmlns:torznab="http://torznab.com/schemas/2015/feed">'
                        "<channel><title>Prowlarr</title>%s</channel></rss>" % body)


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    app = sys.argv[1]
    work = sys.argv[2] if len(sys.argv) > 2 else tempfile.mkdtemp(prefix="cinevale-voa-auto-")
    seed, home, dl, movies = (os.path.join(work, x) for x in ("seed", "home", "dl", "lib/Movies"))
    os.makedirs(home, exist_ok=True)
    seeder = lt.session({"listen_interfaces": "127.0.0.1:0", "enable_dht": False, "enable_lsd": False,
                         "enable_upnp": False, "enable_natpmp": False,
                         "active_seeds": 100, "active_limit": 100})  # libtorrent seeds 5 at once by default: these are more
    magnets = {}
    for name in ("Sintel.2010.720p.WEB-DL.x264-GRP", "Sintel.2010.1080p.BluRay.x264-GRP", "Old.Dead.2001.720p.WEB-DL.x264-ALIVE",
                 "Late.Film.2003.720p.WEB-DL.x264-GRP", "Future.Film.2026.1080p.WEB-DL.x264-GRP",
                 "Asked.Film.2006.720p.WEB-DL.x264-GRP"):
        top = os.path.join(seed, name)
        v.write(os.path.join(top, name + ".mkv"), 2 * 1024 * 1024)
        info = v.folder_torrent(top)
        atp = lt.add_torrent_params()
        atp.ti, atp.save_path = info, seed
        atp.flags |= lt.torrent_flags.seed_mode
        seeder.add_torrent(atp)
        magnets[name] = (lt.make_magnet_uri(info) + "&x.pe=127.0.0.1:%d" % seeder.listen_port(), info.total_size())
    dead = ("Old.Dead.2001.1080p.BluRay.x264-DEAD", "magnet:?xt=urn:btih:" + os.urandom(20).hex(), 3 * 1024 * 1024, 50)

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Prowlarr)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        app_port = s.getsockname()[1]
    open(os.path.join(home, "config.ini"), "w").write(
        "[voa]\nprowlarrUrl=http://127.0.0.1:%d/\nprowlarrKey=%s\nmoviesFolder=%s\n\n[downloads]\nfolder=%s\n"
        % (server.server_port, v.KEY, movies, dl))
    # TMDB's release dates for a film in cinemas now and out at home in two months, as TMDB's cache would hold them
    # (no key needed: a fresh cached answer is served as it is).
    today = datetime.date.today()
    dates = {"id": 4004, "results": [{"iso_3166_1": "US", "release_dates": [
        {"type": 3, "release_date": (today - datetime.timedelta(days=10)).isoformat() + "T00:00:00.000Z"},
        {"type": 4, "release_date": (today + datetime.timedelta(days=60)).isoformat() + "T00:00:00.000Z"}]}]}
    api = os.path.join(home, "metadata", "api")
    os.makedirs(api, exist_ok=True)
    for url in ("https://api.themoviedb.org/3/movie/4004/release_dates", "https://api.themoviedb.org/3/movie/4004/release_dates?"):
        open(os.path.join(api, hashlib.sha1(url.encode()).hexdigest() + ".json"), "w").write(json.dumps(dates))
    # A series as TMDB's cache would hold it: seasons 1 and 2 aired, season 3 next month.
    def cache(path, data, query=""):
        url = "https://api.themoviedb.org/3/" + path
        for u in ((url + "?" + query,) if query else (url, url + "?")):
            open(os.path.join(api, hashlib.sha1(u.encode()).hexdigest() + ".json"), "w").write(json.dumps(data))
    soon = (today + datetime.timedelta(days=30)).isoformat()
    cache("tv/5005", {"id": 5005, "name": "Long Show", "first_air_date": "2020-01-01", "genres": [], "origin_country": ["US"],
                      "seasons": [{"season_number": n} for n in (1, 2, 3)], "alternative_titles": {"results": []},
                      "episode_groups": {"results": []}}, "append_to_response=alternative_titles%2Cepisode_groups")
    for n, aired in ((1, "2020-01-01"), (2, "2025-01-01"), (3, soon)):
        cache("tv/5005/season/%d" % n, {"episodes": [{"episode_number": e, "air_date": aired, "name": "Episode %d" % e} for e in (1, 2)]})
    env = dict(os.environ, CINEVALE_HOME=home, CINEVALE_TORRENT_OFFLINE=str(app_port), CINEVALE_VOA_STALL_SECONDS="20",
               CINEVALE_VOA_BACKLOG_MS="3600000")  # backlog steps only when asked below; no day's wait between searches
    if os.path.exists(os.path.join(home, "hooks.json")):
        os.remove(os.path.join(home, "hooks.json"))
    proc = subprocess.Popen([app], env=env, stdout=open(os.path.join(work, "app.log"), "a"), stderr=subprocess.STDOUT)

    def item(name, seeds=5):
        return (name, magnets[name][0], magnets[name][1], seeds)

    def imported(h, release):
        return d.wait(lambda: next((i for i in h.json("imports") if i["release"] == release and i["state"] in ("imported", "failed")), None), 90)

    try:
        d.wait(lambda: os.path.exists(os.path.join(home, "hooks.json")), 30)
        h = d.Hooks(home)
        d.check(d.wait(lambda: (lambda l: len(l) == 1 and l[0]["search"] != "…")(h.json("indexers")["list"]), 20) is not None, "the pretend Prowlarr's indexer")

        ITEMS["movie"] = [item("Sintel.2010.720p.WEB-DL.x264-GRP")]
        h("voa=add:movie|45745|Sintel|2010")
        first = imported(h, "Sintel.2010.720p.WEB-DL.x264-GRP")
        d.check(first is not None and first["state"] == "imported", "added and monitored: grabbed and imported by itself")
        old = os.path.join(movies, "Sintel (2010)", "Sintel (2010) WEBDL-720p.mkv")
        d.check(os.path.exists(old), "the 720p file is in")

        ITEMS["rss"] = [item("Sintel.2010.1080p.BluRay.x264-GRP")]
        h("voa=rss")
        up = imported(h, "Sintel.2010.1080p.BluRay.x264-GRP")
        d.check(up is not None and up["state"] == "imported", "RSS: a better release grabbed and imported (an upgrade)")
        d.check(os.path.exists(os.path.join(movies, "Sintel (2010)", "Sintel (2010) Bluray-1080p.mkv")) and not os.path.exists(old),
                "the upgrade replaced the 720p file VOA put there")
        d.check(len([l for l in h.json("links") if l["id"] == 45745]) == 1, "one title linked, to the new file")

        h("voa=rss")
        d.check(d.wait(lambda: any(w in h.json("indexers")["automation"] for w in ("RSS: nothing wanted", "grabbed 0")), 20) is not None,
                "RSS again: nothing grabbed once the cutoff is met (%s)" % h.json("indexers")["automation"])

        ITEMS["movie"] = [dead, item("Old.Dead.2001.720p.WEB-DL.x264-ALIVE", 3)]
        h("voa=add:movie|1001|Old Dead|2001")
        # While its grab downloads, its card says so, not Missing (VoaPage.statusOf reads overview's downloading)
        d.check(d.wait(lambda: h.json("voa=overview").get("movie/1001", {}).get("downloading") is True, 20) is not None,
                "a movie being downloaded shows as downloading (%s)" % h.json("voa=overview").get("movie/1001"))
        dropped = d.wait(lambda: next((i for i in h.json("imports") if i["release"] == dead[0] and i["state"] == "failed"), None), 90)
        d.check(dropped is not None and "Nobody to download from" in dropped["message"],
                "a download nobody seeds is dropped (%s)" % (dropped and dropped["message"]))
        alive = imported(h, "Old.Dead.2001.720p.WEB-DL.x264-ALIVE")
        d.check(alive is not None and alive["state"] == "imported", "and the next best is grabbed and imported")
        d.check(not any(t["id"] == dead[1][20:60] for t in h.json("torrents")["items"]), "the dead one is gone from Downloads")

        h("voa=add:movie|2002|Quiet Film|2002")
        h("voa=monitor:movie|2002|off")
        ITEMS["rss"] = [("Quiet.Film.2002.1080p.BluRay.x264-GRP", item("Sintel.2010.720p.WEB-DL.x264-GRP")[1], 1000, 5)]
        h("voa=rss")
        d.wait(lambda: "RSS" in h.json("indexers")["automation"], 20)
        d.check(not any(i["release"].startswith("Quiet.Film") for i in h.json("imports")), "an unmonitored title is left alone")

        # The backlog: a release out before anyone looked, which no new-releases feed shows any more.
        h("voa=add:movie|3003|Late Film|2003")
        d.wait(lambda: "Late Film" in h.json("indexers")["automation"] or "nothing" in h.json("indexers")["automation"], 20)
        ITEMS["movie"].append(item("Late.Film.2003.720p.WEB-DL.x264-GRP"))
        ITEMS["rss"] = []
        h("voa=rss")
        d.wait(lambda: "RSS" in h.json("indexers")["automation"], 20)
        d.check(not any(i["release"].startswith("Late.Film") for i in h.json("imports")),
                "an old release isn't in the new-releases feed, so RSS alone doesn't find it")
        steps = 0
        while steps < 5 and not any(i["release"].startswith("Late.Film") for i in h.json("imports")):
            h("voa=backlog")  # each step searches the title searched longest ago, so it comes round to Late Film
            steps += 1
            d.wait(lambda: any(i["release"].startswith("Late.Film") for i in h.json("imports")), 4)
        late = imported(h, "Late.Film.2003.720p.WEB-DL.x264-GRP")
        d.check(late is not None and late["state"] == "imported", "the backlog search finds it and imports it (%d steps; %s)" % (steps, late))
        d.check(not any(i["release"].startswith("Quiet.Film") for i in h.json("imports")), "and leaves the unmonitored title alone")

        # Minimum availability: a film in cinemas, out at home in two months. A release exists, yet it waits.
        ITEMS["movie"].append(item("Future.Film.2026.1080p.WEB-DL.x264-GRP"))
        h("voa=add:movie|4004|Future Film|2026")
        d.wait(lambda: h("voa=availability:4004") == "ok released waiting", 20)
        d.check(h("voa=availability:4004") == "ok released waiting", "a film only in cinemas waits for its home release (%s)" % h("voa=availability:4004"))
        d.wait(lambda: "nothing missing" in h.json("indexers")["automation"], 20)  # its search on add, done
        d.check(not any(i["release"].startswith("Future.Film") for i in h.json("imports")), "and isn't grabbed, though a release is out")
        h("voa=availability:4004|cinemas")
        d.check(h("voa=availability:4004") == "ok cinemas released", "set to In cinemas, it may be grabbed now")
        h("voa=missing:movie|4004")
        future = imported(h, "Future.Film.2026.1080p.WEB-DL.x264-GRP")
        d.check(future is not None and future["state"] == "imported", "and Search now grabs and imports it")

        # Which episodes of a series: all of it, its latest season on, or only what airs from now.
        h("voa=add:tv|5005|Long Show|2020")
        d.check(d.wait(lambda: {"1", "2"} <= set(SEASONS), 20) is not None, "all seasons: seasons 1 and 2 searched (%s)" % SEASONS)
        d.check("3" not in SEASONS, "and not season 3, which hasn't aired")
        del SEASONS[:]
        h("voa=episodes:5005|latest")
        d.wait(lambda: SEASONS, 20)
        d.check(h("voa=episodes:5005") == "ok latest" and SEASONS == ["2"], "latest season on: only season 2 searched (%s)" % SEASONS)
        del SEASONS[:]
        h("voa=episodes:5005|future")
        d.wait(lambda: "nothing missing" in h.json("indexers")["automation"], 20)
        d.check(h("voa=episodes:5005") == "ok future" and not SEASONS, "future episodes: nothing aired is searched (%s)" % SEASONS)

        # Requests (the round button on title pages): asked for, found, downloaded, imported; its status follows.
        def request(kind, tid):
            return next((r for r in h.json("voa=requests") if r["kind"] == kind and r["id"] == tid), None)

        def in_state(kind, tid, state):
            r = request(kind, tid)
            return r if r and r["state"] == state else None
        ITEMS["movie"].append(item("Asked.Film.2006.720p.WEB-DL.x264-GRP"))
        h("voa=request:movie|6006|Asked Film|2006")
        r = d.wait(lambda: (lambda x: x if x and x.get("title") else None)(request("movie", "6006")), 20)
        d.check(r is not None and r["title"] == "Asked Film", "a request is listed with its title (%s)" % request("movie", "6006"))
        asked = imported(h, "Asked.Film.2006.720p.WEB-DL.x264-GRP")
        d.check(asked is not None and asked["state"] == "imported", "the requested film is grabbed and imported by itself")
        d.check(d.wait(lambda: in_state("movie", "6006", "available"), 20) is not None,
                "and its request says Available (%s)" % request("movie", "6006"))
        # An upgrade still downloading leaves it Available (it's watchable already); and a grab whose torrent has gone
        # from the client (removed there, or lost) is marked failed once the stall time is up, not "downloading" for ever.
        import sqlite3
        db = sqlite3.connect(os.path.join(home, "library.db"))
        db.execute("INSERT INTO voa_grabs (ids, grab, state, added) VALUES (?, ?, 'downloading', 1)",
                   ("f" * 40, json.dumps({"kind": "movie", "tmdbId": 6006, "title": "Asked Film", "year": 2006,
                                          "release": "Asked.Film.2006.2160p.REMUX-GONE", "protocol": "torrent"})))
        db.commit()
        db.close()
        # The list is worked out again within a few seconds of any change: watched for longer than that, it must never
        # turn "downloading" (a single look could still see the list from before the grab).
        states = set()
        end = time.time() + 8
        while time.time() < end:
            states.add((request("movie", "6006") or {}).get("state"))
            time.sleep(0.5)
        d.check(states == {"available"}, "with an upgrade downloading, still Available (seen: %s)" % sorted(map(str, states)))
        gone = d.wait(lambda: next((i for i in h.json("imports") if i["release"] == "Asked.Film.2006.2160p.REMUX-GONE"
                                    and i["state"] == "failed"), None), 60)
        d.check(gone is not None and "isn't in the download client" in gone["message"],
                "a grab whose torrent is gone is marked failed (%s)" % (gone and gone["message"]))
        d.check(any(t["kind"] == "movie" and t["id"] == "6006" for t in h.json("indexers")["titles"]), "a request is on VOA's list, monitored")
        h("voa=request:tv|5005|Long Show|2020|future")
        d.check(d.wait(lambda: in_state("tv", "5005", "waiting"), 20) is not None and h("voa=episodes:5005") == "ok future",
                "a series requested for future episodes waits for them (%s, %s)" % (request("tv", "5005"), h("voa=episodes:5005")))
        h("voa=unrequest:movie|6006")
        d.check(d.wait(lambda: request("movie", "6006") is None, 20) is not None, "a cancelled request is off the list")
        d.check(not any(t["kind"] == "movie" and t["id"] == "6006" for t in h.json("indexers")["titles"]), "and off VOA's list")
        d.check(os.path.exists(os.path.join(movies, "Asked Film (2006)")), "while what was imported stays")

        # Season and episode switches (the series page), over its rule (future episodes, from just above).
        def season(n):
            return next((x for x in h.json("voa=seasons:5005") if x["season"] == n), {})
        d.check(d.wait(lambda: season(3).get("monitored") == "on", 20) is not None and season(1).get("monitored") == "off",
                "future episodes: season 3 (next month) on, season 1 off (%s / %s)" % (season(3).get("monitored"), season(1).get("monitored")))
        d.check(season(2).get("episodes", [{}])[0].get("status") == "missing" and season(3).get("episodes", [{}])[0].get("status") == "unaired",
                "episodes say missing or unaired (%s)" % [e.get("status") for e in season(2).get("episodes", []) + season(3).get("episodes", [])])
        h("voa=season:5005|1|on")
        d.check(season(1).get("monitored") == "on", "season 1 switched on, over the rule (%s)" % season(1).get("monitored"))
        del SEASONS[:]
        h("voa=missing:tv|5005")
        d.wait(lambda: SEASONS, 20)
        d.check(SEASONS == ["1"], "a search now looks for season 1 only (%s)" % SEASONS)
        h("voa=episodeon:5005|1|2|off")
        eps = {e["episode"]: e["monitored"] for e in season(1).get("episodes", [])}
        d.check(season(1).get("monitored") == "partly" and eps.get(2) is False and eps.get(1) is True,
                "episode 2 switched off: season 1 partly monitored (%s, %s)" % (season(1).get("monitored"), eps))
        h("voa=episodes:5005|all")
        d.check(d.wait(lambda: season(1).get("monitored") == "on" and season(2).get("monitored") == "on", 20) is not None,
                "choosing All seasons clears the switches (%s / %s)" % (season(1).get("monitored"), season(2).get("monitored")))

        # What VOA's page shows: files, history (with the blocklist), Wanted, Calendar, Search all missing.
        files = h.json("voa=files:movie|45745")
        d.check(len(files) == 1 and files[0]["quality"] == "Bluray-1080p" and files[0]["size"] > 0,
                "a title's files: the 1080p one, with its size (%s)" % [(f.get("name"), f.get("quality"), f.get("size")) for f in files])
        hist = h.json("voa=history:movie|45745")
        d.check([x["release"] for x in hist[:2]] == ["Sintel.2010.1080p.BluRay.x264-GRP", "Sintel.2010.720p.WEB-DL.x264-GRP"],
                "its history, newest first (%s)" % [x["release"] for x in hist])
        failed = next((x for x in h.json("voa=history:movie|1001") if x["release"] == dead[0]), {})
        d.check(failed.get("state") == "failed" and failed.get("blocked") is True, "a failed release shows as blocked (%s)" % failed)
        h("voa=unblock:" + dead[0])
        failed = next((x for x in h.json("voa=history:movie|1001") if x["release"] == dead[0]), {})
        d.check(failed.get("blocked") is False, "and unblocking it clears that (%s)" % failed)
        wanted = h.json("voa=wanted")
        d.check(any(w["id"] == "5005" and w["why"] == "missing" for w in wanted) and not any(w["id"] == "45745" for w in wanted),
                "Wanted: the series' missing episodes, not a film whose cutoff is met (%s)" % [(w["title"], w["season"], w["episode"], w["why"]) for w in wanted])
        cal = d.wait(lambda: [c for c in h.json("voa=calendar") if c["id"] == "5005"], 20) or []
        d.check(any(c["season"] == 3 and c["episode"] == 1 for c in cal), "Calendar: next month's episode (%s)" % cal)
        d.check(h("voa=searchall").startswith("ok voa searching all"), "Search all missing starts")
        ov = h.json("voa=overview")
        sintel, quiet, show = ov.get("movie/45745", {}), ov.get("movie/2002", {}), ov.get("tv/5005", {})
        d.check(sintel.get("quality") == "Bluray-1080p" and sintel.get("monitored") is True and sintel.get("have") == 1,
                "cards: a downloaded film, with its quality (%s)" % sintel)
        d.check(quiet.get("monitored") is False, "cards: an unmonitored film says so (%s)" % quiet)
        d.check(show.get("have") == 0 and show.get("aired") == 4, "cards: a series' episodes, none of its 4 aired ones there (%s)" % show)
        h("quit")
        proc.wait(20)
    except SystemExit:
        pass
    finally:
        if proc.poll() is None:
            proc.kill()
        server.shutdown()
    d.check(not d.sanitizer_reports(work), "no sanitizer report from the app (see app.log)")
    print("PASS" if not d.failures else "FAIL (%d): logs in %s" % (len(d.failures), work))
    if not d.failures and len(sys.argv) < 3:
        shutil.rmtree(work, ignore_errors=True)
    sys.exit(1 if d.failures else 0)


if __name__ == "__main__":
    main()
