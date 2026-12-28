#!/bin/sh
# Two real app instances watch together over the public DHT, driven by the dev hooks (src/app/DevHooks.h); afterwards the
# guest's position is compared with the host's, phase by phase. Needs a dev build
# with rooms, and web videos for video/request (cmake -B build-dev -DCINEVALE_HOOKS=ON -DCINEVALE_ROOMS=ON
# -DCINEVALE_WEB_VIDEO=ON) and ffmpeg. Windows will open. KEEP=1 keeps the logs.
#   tests/watch_party.sh [host|free] [build-dev]
#   host (default, ~2 min): the host plays, pauses, seeks and changes speed; the guest (no control) pauses on its own
#                          for a while, then catches up
#   free (~1 min):          free play: the guest plays and seeks on its own, syncs to the host once, then plays on
#                          while the host pauses
#   video (~1 min):         the host opens a web video link; the guest opens nothing and must follow it: play, pause,
#                          seek, play; then the host drops to 360p, which must not disturb the room
#   (video and request stream the test film as HLS from a local server through tests/fake_resolve.mjs, so they never
#   ask the video site, which turns away bursts of requests; LIVE=1 VIDEO=<link or id> asks it for real)
#   request (~1 min):       media 'all': the guest asks for the video (VIDEO) and the host, who opened nothing, plays it
#                          for both
#   channel (~40 s):        IPTV (needs -DCINEVALE_LIBRARY=ON -DCINEVALE_IPTV=ON), media 'all': the guest picks a
#                          channel and later its other stream; the host opens each and the guest follows, also pause.
#                          The channel is made up, its two streams served locally: iptv-org is never asked
#   linked (~1 min):        a film linked to a movie (needs -DCINEVALE_LIBRARY=ON -DCINEVALE_AVAILABLE=ON): the host
#                          opens it; the guest opens nothing, but has its own copy linked to the same movie, and must
#                          open that and follow: play, pause, seek, play
#   torrent (~3 min):       watching while it downloads (also needs -DCINEVALE_DOWNLOADS=ON and a Python with
#                          libtorrent's bindings): the host seeds a film linked to a movie and shares it with the room;
#                          the guest downloads that torrent (160 KB/s, from the host only, on this computer) and opens
#                          nothing, but must open it while it downloads, hold the room while it buffers, and follow:
#                          play, pause, a seek past its download's edge, play
set -eu
HOST_TORRENT=CINEVALE_UNUSED=
GUEST_TORRENT=CINEVALE_UNUSED=
MODE=${1:-host}
BUILD=${2:-build-dev}
APP=$BUILD/cinevale.app/Contents/MacOS/cinevale
[ -x "$APP" ] || APP=$BUILD/cinevale
DIR=$(mktemp -d)
GP=
SP=
trap 'kill $GP $SP 2>/dev/null || true; [ -n "${KEEP:-}" ] && echo "logs in $DIR" || rm -rf "$DIR"' EXIT

# Steps are seconds after each side's first peer; the guest's clock starts ~3 s before the host's "play".
case $MODE in
host) MEDIA=host; HOST="3:play,20:pause,25:seek=120,30:play,45:rate=1.5,65:rate=1,80:quit"; GUEST="51:pause,55:play" ;;
free) MEDIA=free; HOST="3:play,35:pause,55:quit"; GUEST="8:play,12:seek=100,20:sync" ;;
video) MEDIA=host; HOST="3:play,25:pause,30:seek=100,35:play,45:quality=360,60:quit"; GUEST="" ;;
request) MEDIA=all; HOST="8:play,25:pause,30:seek=100,35:play,50:quit"; GUEST="1:video=${VIDEO:-d9MyW72ELq0}" ;;
channel) MEDIA=all; HOST="8:play,20:pause,25:play,40:quit"; GUEST="1:channel=Test.zz#1,14:channel=Test.zz#0" ;;
linked) MEDIA=host; HOST="3:play,25:pause,30:seek=100,35:play,50:quit"; GUEST="" ;;
torrent) MEDIA=host; HOST="3:play,90:pause,95:seek=220,100:play,135:quit"; GUEST="" ;;
*) echo "usage: $0 [host|free|video|request|channel|linked|torrent] [build-dir]"; exit 2 ;;
esac

if [ "$MODE" = torrent ]; then # small enough to download at 160 KB/s faster than it plays; its index at the end
    ffmpeg -loglevel error -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440 -t 240 \
        -c:v libx264 -preset ultrafast -b:v 600k -maxrate 600k -bufsize 1200k -g 50 -pix_fmt yuv420p -c:a aac -b:a 64k "$DIR/film.mp4"
else
    ffmpeg -loglevel error -f lavfi -i testsrc2=size=1280x720:rate=30 -f lavfi -i sine=frequency=440 -t 240 \
        -c:v libx264 -preset ultrafast -pix_fmt yuv420p -c:a aac "$DIR/film.mp4"
fi
FAKE=CINEVALE_UNUSED=
if [ "$MODE" = video ] || [ "$MODE" = request ] || [ "$MODE" = channel ]; then
    if [ -z "${LIVE:-}" ] || [ "$MODE" = channel ]; then # the film as a web video: two HLS qualities on a local server
        mkdir "$DIR/hls"
        for h in 720 360; do
            ffmpeg -loglevel error -i "$DIR/film.mp4" -vf scale=-2:$h -c:v libx264 -preset ultrafast -g 60 -c:a aac \
                -f hls -hls_time 4 -hls_playlist_type vod "$DIR/hls/$h.m3u8"
            ffmpeg -loglevel error -i "$DIR/film.mp4" -an -vf scale=-2:$h -c:v libx264 -preset ultrafast -g 60 \
                -f hls -hls_time 4 -hls_playlist_type vod -hls_segment_filename "$DIR/hls/v$h-%d.ts" "$DIR/hls/v$h.m3u8"
        done # web videos get picture and sound apart (v720, v360, sound), as the video site sends them; channels whole
        ffmpeg -loglevel error -i "$DIR/film.mp4" -vn -c:a aac -f hls -hls_time 4 -hls_playlist_type vod \
            -hls_segment_filename "$DIR/hls/sound-%d.ts" "$DIR/hls/sound.m3u8"
        PORT=$((20000 + $$ % 10000))
        python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$DIR/hls" >/dev/null 2>&1 &
        SP=$!
        export FAKE_STREAMS="http://127.0.0.1:$PORT"
        FAKE="CINEVALE_RESOLVER=$(cd "$(dirname "$0")" && pwd)/fake_resolve.mjs"
    fi
    if [ "$MODE" = channel ]; then # one made-up channel, its streams 720p and 360p, as a fresh copy of iptv-org's list
        for side in h g; do
            mkdir -p "$DIR/$side/iptv"
            echo '[{"id":"Test.zz","name":"Test Channel","country":"ZZ","categories":["general"]}]' > "$DIR/$side/iptv/channels.json"
            echo "[{\"channel\":\"Test.zz\",\"url\":\"$FAKE_STREAMS/720.m3u8\",\"quality\":\"720p\"},
                   {\"channel\":\"Test.zz\",\"url\":\"$FAKE_STREAMS/360.m3u8\",\"quality\":\"360p\"}]" > "$DIR/$side/iptv/streams.json"
            echo '[{"code":"ZZ","name":"Testland","flag":""}]' > "$DIR/$side/iptv/countries.json"
            echo '[{"id":"general","name":"General"}]' > "$DIR/$side/iptv/categories.json"
            echo '[]' | tee "$DIR/$side/iptv/logos.json" > "$DIR/$side/iptv/blocklist.json"
        done
        FAKE=CINEVALE_UNUSED=
    fi
    [ "$MODE" = video ] && HOST_OPEN="CINEVALE_OPEN_VIDEO=${VIDEO:-d9MyW72ELq0}" || HOST_OPEN="CINEVALE_UNUSED="
    GUEST_OPEN="CINEVALE_UNUSED=" # the guest opens nothing (in request mode it asks for the video)
else
    HOST_OPEN="CINEVALE_OPEN=$DIR/film.mp4"; GUEST_OPEN=$HOST_OPEN
fi
if [ "$MODE" = torrent ]; then # the host's copy is in its Downloads folder, its torrent made here; the guest has none
    mkdir -p "$DIR/h/Media" "$DIR/g"
    mv "$DIR/film.mp4" "$DIR/h/Media/film.mp4"
    LT_PY=python3
    $LT_PY -c 'import libtorrent' 2>/dev/null || LT_PY=/opt/homebrew/bin/python3
    $LT_PY -c 'import libtorrent' 2>/dev/null || { echo "skipped: no Python with libtorrent's bindings"; exit 77; }
    INFO=$($LT_PY - "$DIR/h/Media/film.mp4" "$DIR/film.torrent" <<'PY'
import os, sys, warnings
warnings.simplefilter("ignore", DeprecationWarning)
import libtorrent as lt
fs = lt.file_storage(); lt.add_files(fs, sys.argv[1])
t = lt.create_torrent(fs); lt.set_piece_hashes(t, os.path.dirname(sys.argv[1]))
data = lt.bencode(t.generate()); open(sys.argv[2], "wb").write(data)
print(lt.torrent_info(lt.bdecode(data)).info_hashes().v1)
PY
)
    HPORT=$((30000 + $$ % 10000)); GPORT=$((HPORT + 1))
    HOST_OPEN="CINEVALE_OPEN=$(cd "$DIR/h/Media" && pwd -P)/film.mp4"; GUEST_OPEN="CINEVALE_UNUSED="
    HOST_TORRENT="CINEVALE_TORRENT_OFFLINE=$HPORT"; GUEST_TORRENT="CINEVALE_TORRENT_OFFLINE=$GPORT"
fi
if [ "$MODE" = linked ] || [ "$MODE" = torrent ]; then # each side's own copy, linked to the same movie in its library.db, as the link button does
    mkdir -p "$DIR/h" "$DIR/g"
    if [ "$MODE" = linked ]; then
        cp "$DIR/film.mp4" "$DIR/g/my-copy.mp4"
        set -- "$DIR/h" "$DIR/film.mp4" "$DIR/g" "$DIR/g/my-copy.mp4"
    else
        set -- "$DIR/h" "$DIR/h/Media/film.mp4" # only the host has it; the guest's library is empty
    fi
    python3 - "$@" <<'PY'
import hashlib, json, os, sqlite3, sys
def file_hash(path): # MediaLinksData::fileHash: SHA-1 of the size, the first and the last 64 KB
    n = os.path.getsize(path); h = hashlib.sha1(str(n).encode())
    with open(path, 'rb') as f:
        h.update(f.read(65536))
        if n > 65536: f.seek(max(65536, n - 65536)); h.update(f.read(65536))
    return h.hexdigest(), n
for home, film in zip(sys.argv[1::2], sys.argv[2::2]):
    db = sqlite3.connect(os.path.join(home, 'library.db'))
    db.execute("CREATE TABLE titles (media_type TEXT NOT NULL, tmdb_id INTEGER NOT NULL, info TEXT NOT NULL, added INTEGER NOT NULL,"
               " last_season INTEGER, last_episode INTEGER, PRIMARY KEY (media_type, tmdb_id))")
    db.execute("CREATE TABLE files (id INTEGER PRIMARY KEY, media_type TEXT NOT NULL, tmdb_id INTEGER NOT NULL, season INTEGER,"
               " episode INTEGER, path TEXT NOT NULL UNIQUE, size INTEGER NOT NULL, hash TEXT NOT NULL, added INTEGER NOT NULL)")
    db.execute("INSERT INTO titles VALUES ('movie', 949, ?, 1, NULL, NULL)", (json.dumps({"kind": "movie", "id": "949", "title": "Test"}),))
    digest, size = file_hash(film)
    db.execute("INSERT INTO files (media_type, tmdb_id, path, size, hash, added) VALUES ('movie', 949, ?, ?, ?, 1)",
               (os.path.realpath(film), size, digest))
    db.commit()
PY
    [ "$MODE" = linked ] && GUEST_OPEN="CINEVALE_UNUSED=" # the guest opens nothing: its copy opens when the host's state arrives
fi

# Web videos are off until turned on in Settings: on for both, as a user who wants them would have it.
mkdir -p "$DIR/h" "$DIR/g"
printf '[General]\nwebVideo=true\n' | tee "$DIR/h/config.ini" > "$DIR/g/config.ini"
if [ "$MODE" = torrent ]; then # the guest downloads slower than the host could send (local peers limited too)
    # Its real path (mktemp's /var is a link): the library keeps real paths, and the share finds the torrent by its path.
    printf '[downloads]\nfolder=%s\n' "$(cd "$DIR/h/Media" && pwd -P)" >> "$DIR/h/config.ini"
    printf '[downloads]\nfolder=%s/Media\ndownloadLimit=160\nlimitLocal=true\n' "$DIR/g" >> "$DIR/g/config.ini"
fi

env CINEVALE_HOME=$DIR/h CINEVALE_CREATE=$DIR/code CINEVALE_MEDIA=$MEDIA "$HOST_OPEN" "$FAKE" "$HOST_TORRENT" CINEVALE_TRACE=1 \
    CINEVALE_SCRIPT="$HOST" "$APP" 2> "$DIR/host.log" &
HP=$!
env CINEVALE_HOME=$DIR/g CINEVALE_JOIN=$DIR/code "$GUEST_OPEN" "$FAKE" "$GUEST_TORRENT" CINEVALE_TRACE=1 \
    CINEVALE_SCRIPT="$GUEST" "$APP" 2> "$DIR/guest.log" &
GP=$!
if [ "$MODE" = torrent ]; then # through the hooks, as the buttons would: the host seeds and shares, the guest downloads
    $LT_PY - "$DIR" "$INFO" "$GPORT" "$HPORT" "$(cd "$(dirname "$0")" && pwd)" <<'PY' &
import json, os, sys, time
d, info, gport, hport, tests = sys.argv[1:]
sys.path.insert(0, tests)
from downloads_local import Hooks, wait
for side in ("h", "g"):
    wait(lambda: os.path.exists(os.path.join(d, side, "hooks.json")), 60)
host, guest = Hooks(os.path.join(d, "h")), Hooks(os.path.join(d, "g"))
print("host:", host("torrent=add:" + os.path.join(d, "film.torrent")), file=sys.stderr)
seeding = wait(lambda: any(t["progress"] == 1 for t in host.json("torrents").get("items", [])), 60)
print("host seeding:", bool(seeding), file=sys.stderr)
# The guest adds the shared torrent (as Add to collection would) with the host as its peer: no DHT for torrents here.
print("guest:", guest("torrent=add:magnet:?xt=urn:btih:%s&dn=film.mp4&x.pe=127.0.0.1:%s" % (info, hport)), file=sys.stderr)
# Once the guest is in the room (let in, linked to the host), as a host shares after seeing them join.
joined = wait(lambda: (lambda r: r.get("state") == "inRoom" and r.get("peers", 0) > 0)(guest.json("state").get("room", {})), 120)
shared = joined and host("share=room:movie|949|-1|-1|Test") == "ok shared with the room"
print("shared:", bool(shared), file=sys.stderr)
PY
    DP=$!
fi
wait $HP
[ -n "${DP:-}" ] && wait $DP 2>/dev/null || true

python3 - "$DIR" "$MODE" "$HOST" "$GUEST" <<'EOF'
import bisect, statistics, sys
if sys.argv[2] == 'channel': # who opened what, and whether the guest paused with the host
    d = sys.argv[1]
    def media(f): return [(int(p[1]), p[2], int(p[3])) for p in (l.split() for l in open(d + f)) if p and p[0] == 'media']
    def steps(f): return [int(p[1]) for p in (l.split() for l in open(d + f)) if p and p[0] == 'step']
    def trace(f): return [(int(p[1]), p[3] == '1') for p in (l.split() for l in open(d + f)) if p and p[0] == 'trace']
    host, guest = media('/host.log'), media('/guest.log')
    hs, gs = steps('/host.log'), steps('/guest.log')
    print('host opened: ', [(c, s) for _, c, s in host]); print('guest opened:', [(c, s) for _, c, s in guest])
    want = [('Test.zz', 1), ('Test.zz', 0)]
    ok = [(c, s) for _, c, s in host] == want and [(c, s) for _, c, s in guest] == want
    print('%-28s %s' % ('both opened 360p, then 720p', 'ok' if ok else 'FAIL'))
    if len(hs) == 4:
        paused = [p for t, p in trace('/guest.log') if hs[1] + 3000 <= t < hs[2]] # host steps: play, pause, play, quit
        playing = [p for t, p in trace('/guest.log') if hs[2] + 3000 <= t < hs[2] + 10000]
        for name, v, want_paused in (('guest paused with host', paused, True), ('guest plays again', playing, False)):
            good = bool(v) and all(p == want_paused for p in v)
            ok &= good
            print('%-28s %s' % (name, 'ok' if good else 'FAIL'))
    else:
        ok = False; print('the host script did not run: did the guest ever join?')
    print('PASS' if ok else 'FAIL'); sys.exit(0 if ok else 1)
d, mode, host_script, guest_script = sys.argv[1:]
def load(f):
    trace, steps = [], []
    for line in open(f):
        p = line.split()
        if p and p[0] == 'trace': trace.append((int(p[1]), float(p[2])))
        elif p and p[0] == 'step': steps.append(int(p[1]))
    return trace, steps
host, hsteps = load(d + '/host.log')
guest, gsteps = load(d + '/guest.log')
assert len(hsteps) == len(host_script.split(',')), 'the host script did not run: did the guest ever join?'
assert len(gsteps) == len(guest_script.split(',') if guest_script else []), 'the guest script did not run'
t0 = hsteps[0] # the host's first "play"; everything below is seconds from it
H = [(t - t0) / 1000 for t in hsteps]
G = [(t - t0) / 1000 for t in gsteps]
times = [t for t, _ in host]
def host_at(t):
    i = bisect.bisect_left(times, t)
    if i == 0 or i >= len(host): return None
    (a, pa), (b, pb) = host[i - 1], host[i]
    return pa + (pb - pa) * (t - a) / (b - a)
gaps = [((t - t0) / 1000, abs(h - p) * 1000) for t, p in guest if (h := host_at(t)) is not None]

# (name, from, to, limit ms). Each phase starts a few seconds after its step, to settle; the aim is 150 ms.
# After a jump while playing, the guest lands ~350 ms late (decoding from a keyframe) and plays that away at 5% faster,
# so those phases start 6 s on. A negative limit means the gap must be at least that big (the two really differ).
phases = {
    'host': lambda: [('playing', 3, H[1], 150), ('paused', H[1] + 3, H[2], 50), ('paused after seek', H[2] + 3, H[3], 50),
             ('playing after seek', H[3] + 3, H[4], 150), ('1.5x', H[4] + 3, G[0], 150),
             ('guest paused alone', G[0] + 1, G[1], -500), ('guest caught up', G[1] + 6, H[5], 150),
             ('back to 1x', H[5] + 3, H[6], 150)],
    # The guest looks the video up and opens it once the host's state arrives (~3 s); the room holds play meanwhile.
    # Paused phases end 0.5 s early: the host's position is interpolated between samples, which straddle its next jump.
    'video': lambda: [('playing', 8, H[1], 150), ('paused', H[1] + 3, H[2] - 0.5, 50), ('paused after seek', H[2] + 3, H[3] - 0.5, 50),
             ('playing after seek', H[3] + 6, H[4], 150), ('after the host changed quality', H[4] + 4, H[5], 150)],
    # Same phases; the guest's request at 1 s goes to the host and comes back as the room's video before "play" at 8 s.
    # A paused stream resumes ~0.6 s late on the guest, played away at 5% faster: measured from 13 s on.
    # The guest finds its copy and opens it once the host's state arrives (~3 s); the room holds play meanwhile.
    'linked': lambda: [('playing', 8, H[1], 150), ('paused', H[1] + 3, H[2] - 0.5, 50), ('paused after seek', H[2] + 3, H[3] - 0.5, 50),
             ('playing after seek', H[3] + 6, H[4], 150)],
    # The guest opens the film once the offer and the host's state are in, then reads 30 s ahead (the room holds play
    # meanwhile); after the seek it fetches the pieces there first and holds the room again. Measured once each is past.
    'torrent': lambda: [('playing', H[1] - 15, H[1], 150), ('paused', H[1] + 3, H[2] - 0.5, 50),
             ('playing after seek', H[4] - 12, H[4], 150)],
    'request': lambda: [('playing', 13, H[1], 150), ('paused', H[1] + 3, H[2] - 0.5, 50), ('paused after seek', H[2] + 3, H[3] - 0.5, 50),
             ('playing after seek', H[3] + 6, H[4], 150)],
    'free': lambda: [('guest on its own', G[1] + 2, G[2], -5000), ('synced to host', G[2] + 6, H[1], 150),
             ('host paused, guest plays on', H[1] + 3, H[2] - 1, -2000)],
}[mode]()
ok = True
if mode == 'torrent': # the room really waited for the guest: the host stood paused while it was meant to play
    held = [((int(p[1]) - t0) / 1000, p[3] == '1') for p in (l.split() for l in open(d + '/host.log')) if p and p[0] == 'trace']
    for name, a, b in (('room held for the ready check', H[0] + 1, H[1]), ('room held after the seek', H[3], H[4])):
        n = sum(1 for t, paused in held if a <= t < b and paused) / 4 # samples every 250 ms
        ok &= n >= 2
        print('%-28s %6.1f s paused while playing  (min 2)  %s' % (name, n, 'ok' if n >= 2 else 'FAIL'))
for name, a, b, limit in phases:
    v = [g for s, g in gaps if a <= s < b]
    passed = bool(v) and (max(v) <= limit if limit > 0 else min(v) >= -limit)
    ok &= passed
    print('%-28s median %6.0f ms  min %6.0f  max %6.0f  (%s %d)  %s' % (
        name, statistics.median(v) if v else -1, min(v, default=-1), max(v, default=-1),
        'max' if limit > 0 else 'min', abs(limit), 'ok' if passed else 'FAIL'))
print('PASS' if ok else 'FAIL')
sys.exit(0 if ok else 1)
EOF
