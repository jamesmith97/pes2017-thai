#!/bin/bash
# Fetches the game's executable for the build: default.xex is the only file of
# the disc the recompiler reads (the .cpk archives go to the phone, not here).
#
#   GAME_URL   a direct link (or a Google Drive / OneDrive share link) to default.xex
#              itself, to the disc image (.iso), or to a .zip/.7z of either
#   out        $1, the folder that gets default.xex (default ../GAME)
set -euo pipefail
OUT=${1:-"$(cd "$(dirname "$0")/../.." && pwd)/../GAME"}
[ -n "${GAME_URL:-}" ] || { echo "GAME_URL is not set (repository secret)"; exit 1; }
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
cd "$WORK"

if [[ "$GAME_URL" == *drive.google.com* ]]; then
    python3 -m pip install --quiet --break-system-packages gdown >/dev/null 2>&1 || python3 -m pip install --quiet gdown
    # gdown 6 takes share links as they are and dropped --fuzzy; older ones need it.
    python3 -m gdown "$GAME_URL" -O download.bin || python3 -m gdown --fuzzy "$GAME_URL" -O download.bin
elif [[ "$GAME_URL" == *sharepoint.com* ]]; then
    # OneDrive for work or school: a share link opens a page unless it asks to download.
    url="$GAME_URL"
    [[ "$url" == *download=1* ]] || { [[ "$url" == *\?* ]] && url="$url&download=1" || url="$url?download=1"; }
    curl -fL --retry 3 -o download.bin "$url"
elif [[ "$GAME_URL" == *1drv.ms* || "$GAME_URL" == *onedrive.live.com* ]]; then
    # Personal OneDrive: the share link, encoded, names the file to the sharing API.
    encoded=$(printf '%s' "$GAME_URL" | base64 | tr -d '=\n' | tr '/+' '_-')
    curl -fL --retry 3 -o download.bin "https://api.onedrive.com/v1.0/shares/u!$encoded/root/content"
else
    curl -fL --retry 3 -o download.bin "$GAME_URL"
fi
# A share that is not public answers with a sign-in page, not the file.
if head -c 512 download.bin | grep -qi "<html\|<!doctype"; then
    echo "::error::GAME_URL gave a web page, not the file. Set the link's sharing to 'Anyone with the link' (a work OneDrive may not allow that)."
    exit 1
fi

# An Xbox 360 disc image: only default.xex is read out of it, and the image
# is deleted at once (it is ~8 GB and the runner's disk is needed for the build).
from_image() {
    python3 -I "$HERE/xiso_extract.py" "$1" default.xex x/default.xex
    rm -f "$1"
}

kind=$(file -b download.bin)
size=$(stat -f%z download.bin 2>/dev/null || stat -c%s download.bin)
echo "downloaded $((size / 1048576)) MB: $kind"
mkdir -p x
case "$kind" in
    Zip*)   (cd x && unzip -q ../download.bin) ; rm -f download.bin ;;
    7-zip*) brew list p7zip >/dev/null 2>&1 || brew install p7zip >/dev/null
            7z x -ox download.bin >/dev/null ; rm -f download.bin ;;
    *)      if [ "$size" -gt 100000000 ]; then from_image download.bin
            else cp download.bin x/default.xex; fi ;;
esac
# An archive that held the disc image rather than its files.
if ! find x -iname default.xex -type f | grep -q .; then
    image=$(find x -type f \( -iname '*.iso' -o -iname '*.xiso' \) | head -1)
    [ -n "$image" ] && from_image "$image"
fi

xex=$(find x -iname default.xex -type f | head -1)
[ -n "$xex" ] || { echo "no default.xex in the download"; find x | head -40; exit 1; }
cp "$xex" "$OUT/default.xex"
size=$(stat -f%z "$OUT/default.xex" 2>/dev/null || stat -c%s "$OUT/default.xex")
echo "default.xex: $size bytes, sha256 $(shasum -a 256 "$OUT/default.xex" | cut -d' ' -f1)"
if [ "$size" -lt 1000000 ]; then
    # 7-Zip and Windows open only a disc's DVD-video layer, whose default.xex
    # is a 16 KB "put this disc in an Xbox 360" stub. The game is in the Xbox
    # partition, which needs an Xbox ISO tool (xdvdfs, extract-xiso).
    echo "::error::default.xex is only $size bytes: that is the disc's video-layer stub, not the game (~32 MB). Extract it with an Xbox 360 ISO tool, or point GAME_URL at the .iso itself."
    exit 1
fi
[ "$size" -gt 20000000 ] || echo "warning: default.xex is smaller than the ~32 MB the Europe release has"
rm -rf "$WORK"
