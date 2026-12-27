#!/usr/bin/env python3
"""The tray, driven through the hooks in a scratch home: its menu, the shortcuts, closing to the tray and coming back,
a start at login that stays in the tray, a room kept (and muted, if asked) with the window closed, and Quit.

    python3 tests/tray_local.py <the app>

Needs a build with tray and hooks; the room part runs only in builds with rooms. Never touches ~/.openrave, and never
turns on Start at login (that writes outside the home).
"""
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

APP = sys.argv[1]
work = tempfile.mkdtemp(prefix="openrave-tray-")
fails = 0


SANITIZERS = ("AddressSanitizer", "runtime error:", "ThreadSanitizer", "LeakSanitizer")  # as downloads_local.py


def sanitizer_reports(work):
    """app.log files under work that a sanitizer wrote in (a report doesn't always stop the app)."""
    return [os.path.join(d, n) for d, _, names in os.walk(work) for n in names
            if n == "app.log" and any(s in open(os.path.join(d, n), errors="replace").read() for s in SANITIZERS)]


def check(ok, what):
    global fails
    fails += not ok
    print(("PASS " if ok else "FAIL ") + what, flush=True)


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


def start(home, *args):
    os.makedirs(home, exist_ok=True)
    proc = subprocess.Popen([APP, *args], env=dict(os.environ, OPENRAVE_HOME=home),
                            stdout=open(os.path.join(home, "app.log"), "w"), stderr=subprocess.STDOUT)
    if not wait(lambda: os.path.exists(os.path.join(home, "hooks.json")), 30):
        proc.kill()
        sys.exit("FAIL the app didn't start (logs in %s)" % home)
    time.sleep(1)
    return proc, Hooks(home)


def quit_by_tray(proc, h):
    h("tray=Quit OpenRave")
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        return False
    return True


def visible(h, want):
    return wait(lambda: h.json("state").get("visible") is want, 5)


clip = os.path.join(work, "clip.mp4")  # a short test video, if ffmpeg is here (the room part needs one)
have_clip = shutil.which("ffmpeg") and subprocess.run(
    ["ffmpeg", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "testsrc=duration=60:size=320x240:rate=25",
     "-f", "lavfi", "-i", "sine=duration=60", "-shortest", clip]).returncode == 0

try:
    # The menu, the shortcuts, closing and opening again.
    home = os.path.join(work, "home")
    proc, h = start(home)
    menu = h.json("tray")
    check(isinstance(menu, list) and menu[:1] == ["Hide OpenRave"] and menu[-1:] == ["Quit OpenRave"], "the menu: Hide first, Quit last (%s)" % menu)
    h("close")
    check(bool(visible(h, False)) and proc.poll() is None, "closing hides the window; the app runs on")
    check("trayHintShown=true" in open(os.path.join(home, "config.ini")).read(), "the first close's notice is kept as shown")
    check(h.json("tray")[:1] == ["Open OpenRave"], "the menu then offers Open OpenRave")
    for item, section in (("Downloads", "downloads"), ("VOA", "voa"), ("Requests", "requests")):
        if item in menu:
            h("close")
            visible(h, False)
            h("tray=" + item)
            got = wait(lambda: (lambda s: s if s.get("visible") else None)(h.json("state")), 5) or {}
            check(got.get("section") == section, "%s opens the window on it (%s)" % (item, got.get("section")))
    second = subprocess.run([APP], env=dict(os.environ, OPENRAVE_HOME=home), capture_output=True, timeout=20)
    check(second.returncode == 0, "a second start only shows the running copy")
    h("tray=Settings…")
    check(bool(wait(lambda: h.json("state").get("settingsOpen"), 5)), "Settings… opens Settings")
    h("quit")  # hooks press nothing while Settings are open; the tray's Quit is checked below
    proc.wait(timeout=10)

    # Started at login, told to stay in the tray; in a room, closing keeps us there, muted as asked.
    home = os.path.join(work, "login")
    os.makedirs(home)
    open(os.path.join(home, "config.ini"), "w").write("[General]\ntrayStartHidden=true\ntrayMuteRoom=true\ntrayHintShown=false\n")
    proc, h = start(home, "--login")
    # Waited for rather than read once: the window may be up for a moment as the app starts, then goes to the tray.
    check(bool(visible(h, False)), "a start at login stays in the tray")
    h("tray=Open OpenRave")
    check(bool(visible(h, True)) and h.json("tray")[:1] == ["Hide OpenRave"], "Open OpenRave shows the window")
    if h("room=create").startswith("ok") and have_clip:
        if wait(lambda: h.json("state")["room"]["state"] == "inRoom", 30):
            h("file=" + clip)
            h("play")
            wait(lambda: h.json("state")["player"]["position"] > 1, 15)
            check("Leave the room" in h.json("tray"), "the menu shows the room")
            h("close")
            visible(h, False)
            time.sleep(1)
            s = h.json("state")
            player = s.get("player", {})
            check(s["room"]["state"] == "inRoom" and player.get("loaded") and not player.get("paused"), "closing keeps the room and its video going")
            check(bool(wait(lambda: h.json("state").get("player", {}).get("muted") is True, 10)), "muted while hidden (Settings → Tray)")
            h("tray=Open OpenRave")
            visible(h, True)
            check(h.json("state")["player"].get("muted") is False, "the sound comes back with the window")
            h("tray=Leave the room")
            check(bool(wait(lambda: h.json("state")["room"]["state"] != "inRoom", 10)), "Leave the room leaves")
        else:
            check(False, "a room for the room part")
    check(quit_by_tray(proc, h), "Quit OpenRave ends the app")
except SystemExit:
    raise
finally:
    for line in os.popen("pgrep -f " + work).read().split():
        os.system("kill " + line)

check(not sanitizer_reports(work), "no sanitizer report from the app (see app.log)")
if fails:
    print("FAIL (%d): logs in %s" % (fails, work))
    sys.exit(1)
shutil.rmtree(work, ignore_errors=True)
print("tray: ok")
