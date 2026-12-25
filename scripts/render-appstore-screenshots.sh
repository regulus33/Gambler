#!/bin/bash
# Renders the captioned App Store screenshots from packaging/appstore/frame.html
# into packaging/appstore/screenshots/ at iPad 13" landscape size (2752 x 2064, opaque PNG).
#
# The text is in packaging/appstore/captions.js (scripts/edit-appstore-captions.py is an editor for it).
#
# The app captures inside them are iPad mini landscape shots in packaging/appstore/source/:
#   mini-scale.png (Scale view)  mini-melody.png (Melody)  mini-synth.png (Synth, Filter & Amp tab)
#   mini-mod.png (Synth, Mod tab)  mini-locks.png (Locks)
# These were captured from the web UI against the mock engine at iPad mini landscape size
# (1133 x 744 points at 2x) with a scripted demo sequence, synth patch and lanes.
# Retake them from the iPad mini simulator (rotated to landscape) with:
#   xcrun simctl io booted screenshot /tmp/shot.png && sips -r 90 /tmp/shot.png --out packaging/appstore/source/mini-scale.png
# (simctl saves in the device's native portrait orientation, so rotate with -r 90 or -r 270, whichever comes out upright.)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/packaging/appstore/screenshots"
CHROME="${CHROME:-/Applications/Google Chrome.app/Contents/MacOS/Google Chrome}"
W=2752; H=2064
COUNT=9

TMP="$(mktemp -d)"
SERVER=""
trap '[ -n "$SERVER" ] && kill $SERVER 2>/dev/null; rm -rf "$TMP"' EXIT

# Serve the repo over HTTP (the frames use the app's font from web/), on whatever port is free
python3 -u - "$ROOT" >"$TMP/port" 2>/dev/null <<'PY' &
import functools, http.server, sys
handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=sys.argv[1])
server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
print(server.server_port)
server.serve_forever()
PY
SERVER=$!; disown # so bash stays quiet when it is stopped
for _ in $(seq 50); do [ -s "$TMP/port" ] && break; sleep 0.1; done
PORT="$(cat "$TMP/port")"
[ -n "$PORT" ] || { echo "Couldn't start the local web server" >&2; exit 1; }

shoot() { # one screenshot of frame $1 to $2
    "$CHROME" --headless=new --disable-gpu --hide-scrollbars --force-device-scale-factor=1 \
        --user-data-dir="$TMP/chrome" --no-first-run \
        --virtual-time-budget=5000 --window-size="$W,$H" \
        --screenshot="$2" "http://127.0.0.1:$PORT/packaging/appstore/frame.html?n=$1" >/dev/null 2>&1
}

# One at a time: with several Chromes at once, some images came out with a dark strip at the bottom.
# Each is shot until two in a row are identical, in case that ever happens on a busy Mac.
for n in $(seq 1 $COUNT); do
    shoot "$n" "$TMP/last.png"
    for try in 1 2 3 4 5; do
        shoot "$n" "$TMP/shot.png"
        cmp -s "$TMP/last.png" "$TMP/shot.png" && break
        [ "$try" -lt 5 ] || { echo "Screenshot $n keeps coming out differently" >&2; exit 1; }
        mv "$TMP/shot.png" "$TMP/last.png"
    done
    # Drop the alpha channel: App Store Connect rejects transparent screenshots
    sips -s format bmp "$TMP/shot.png" --out "$TMP/shot.bmp" >/dev/null
    sips -s format png "$TMP/shot.bmp" --out "$TMP/ipad-$n.png" >/dev/null
    echo "ipad-$n.png  ($(sips -g pixelWidth -g pixelHeight "$TMP/ipad-$n.png" | awk '/pixel/{printf "%s ", $2}'))"
done

# Only replace the old set once every new image is there
mkdir -p "$OUT"
rm -f "$OUT"/ipad-*.png
mv "$TMP"/ipad-*.png "$OUT/"
echo "Saved in $OUT"
