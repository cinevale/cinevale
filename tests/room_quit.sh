#!/bin/sh
# Rooms torn down in the middle, over the public DHT (not in ctest, like tests/watch_party.sh): a guest quits while
# joining; then, with two guests following the host's film, one leaves and quits at once while a seek is syncing, the
# host quits, and the other guest quits as the host goes. Every app must exit in time, with code 0, and no sanitizer
# report (build it with ASan/UBSan to catch late callbacks). Needs a build with rooms and hooks, and ffmpeg. Windows
# will open. The logs of a failed case are kept and named.
#   tests/room_quit.sh [build-dir]      (default build/asan)
set -eu
BUILD=${1:-build/asan}
APP=$BUILD/openrave.app/Contents/MacOS/openrave
[ -x "$APP" ] || APP=$BUILD/openrave
exec python3 "$(dirname "$0")/quit_midway.py" "$APP" --rooms
