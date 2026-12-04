
#!/bin/bash
# Download and extract the game's default.xex for the iOS build.
# Supports direct XEX, ISO/XISO, ZIP, 7Z, Google Drive and OneDrive.

set -Eeuo pipefail

OUT="${1:-"$(cd "$(dirname "$0")/../.." && pwd)/../GAME"}"
HERE="$(cd "$(dirname "$0")" && pwd)"

if [ -z "${GAME_URL:-}" ]; then
    echo "::error::GAME_URL is not set (repository secret)"
    exit 1
fi

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"

WORK="$(mktemp -d)"
cleanup() {
    rm -rf "$WORK"
}
trap cleanup EXIT

cd "$WORK"

download_file() {
    if [[ "$GAME_URL" == *drive.google.com* ]]; then
        echo "Downloading from Google Drive..."

        python3 -m venv "$WORK/gdown-venv"

        GDOWN_PY="$WORK/gdown-venv/bin/python"

        "$GDOWN_PY" -m pip install \
            --disable-pip-version-check \
            --quiet \
            "gdown==5.2.0"

        DRIVE_ID="$(printf '%s' "$GAME_URL" | sed -nE 's#.*[?&]id=([^&/]+).*#\1#p; s#.*drive.google.com/file/d/([^/?]+).*#\1#p' | head -1)"

        if ! "$GDOWN_PY" -m gdown --fuzzy "$GAME_URL" -O download.bin; then
            echo "gdown failed; trying Google Drive confirmation-download endpoint..."
            rm -f download.bin
            [ -n "$DRIVE_ID" ] || {
                echo "::error::Could not extract Google Drive file ID from GAME_URL"
                exit 1
            }

            curl -fL --retry 4 --retry-all-errors \
                --connect-timeout 30 \
                -c drive-cookies.txt -b drive-cookies.txt \
                -o download.bin \
                "https://drive.usercontent.google.com/download?id=${DRIVE_ID}&export=download&confirm=t"
        fi

    elif [[ "$GAME_URL" == *sharepoint.com* ]]; then
        echo "Downloading from SharePoint..."

        url="$GAME_URL"

        if [[ "$url" != *download=1* ]]; then
            [[ "$url" == *\?* ]] && url="${url}&download=1" \
                || url="${url}?download=1"
        fi

        curl -fL --retry 3 --retry-all-errors \
            -o download.bin "$url"

    elif [[ "$GAME_URL" == *1drv.ms* || "$GAME_URL" == *onedrive.live.com* ]]; then
        echo "Downloading from OneDrive..."

        encoded="$(printf '%s' "$GAME_URL" | base64 | tr -d '=\n' | tr '/+' '_-')"

        curl -fL --retry 3 --retry-all-errors \
            -o download.bin \
            "https://api.onedrive.com/v1.0/shares/u!${encoded}/root/content"

    elif [[ "$GAME_URL" == *github.com/*/releases/download/* ]]; then
        echo "Resolving private GitHub Release asset through the GitHub API..."
        : "${GITHUB_RELEASE_TOKEN:?Set PES_GAME_RELEASE_TOKEN with read access to the private game-release repository}"

        # Resolve the release tag and asset ID first. This distinguishes an inaccessible
        # private repository/release from a stale or incorrect browser-download URL.
        if [[ "$GAME_URL" =~ ^https://github.com/([^/]+)/([^/]+)/releases/download/([^/]+)/(.+)$ ]]; then
            RELEASE_OWNER="${BASH_REMATCH[1]}"
            RELEASE_REPO="${BASH_REMATCH[2]}"
            RELEASE_TAG="${BASH_REMATCH[3]}"
            RELEASE_ASSET_PATH="${BASH_REMATCH[4]}"
        else
            echo "::error::Unsupported GitHub Release URL format."
            exit 1
        fi

        RELEASE_API_URL="https://api.github.com/repos/${RELEASE_OWNER}/${RELEASE_REPO}/releases/tags/${RELEASE_TAG}"
        API_STATUS="$(curl -sS -L --retry 3 --retry-all-errors \
            --connect-timeout 30 \
            -H "Authorization: Bearer $GITHUB_RELEASE_TOKEN" \
            -H "Accept: application/vnd.github+json" \
            -H "X-GitHub-Api-Version: 2022-11-28" \
            -o release.json -w '%{http_code}' "$RELEASE_API_URL")"

        if [ "$API_STATUS" != "200" ]; then
            echo "::error::GitHub Release API returned HTTP $API_STATUS for ${RELEASE_OWNER}/${RELEASE_REPO} tag ${RELEASE_TAG}."
            echo "Check that the token can read this private repository and that the release tag exists."
            if [ "$API_STATUS" = "404" ]; then
                echo "GitHub returns 404 for both missing releases and private resources the token cannot access."
            fi
            exit 1
        fi

        ASSET_NAME="$(basename "$RELEASE_ASSET_PATH")"
        python3 - "$ASSET_NAME" <<'PY'
import json, sys
wanted = sys.argv[1]
with open("release.json", encoding="utf-8") as f:
    release = json.load(f)
matches = [a for a in release.get("assets", []) if a.get("name") == wanted]
if len(matches) != 1:
    print(f"::error::Expected exactly one release asset named {wanted!r}; found {len(matches)}.")
    print("Available assets:", [a.get("name") for a in release.get("assets", [])])
    sys.exit(1)
asset = matches[0]
if not asset.get("id"):
    print("::error::GitHub Release asset has no numeric ID.")
    sys.exit(1)
with open("release-asset-id.txt", "w", encoding="ascii") as f:
    f.write(str(asset["id"]))
print("Resolved release asset:", asset["name"], "size:", asset.get("size"), "bytes")
PY
        ASSET_ID="$(cat release-asset-id.txt)"
        ASSET_STATUS="$(curl -sS -L --retry 4 --retry-all-errors \
            --connect-timeout 30 \
            -H "Authorization: Bearer $GITHUB_RELEASE_TOKEN" \
            -H "Accept: application/octet-stream" \
            -H "X-GitHub-Api-Version: 2022-11-28" \
            -o download.bin -w '%{http_code}' \
            "https://api.github.com/repos/${RELEASE_OWNER}/${RELEASE_REPO}/releases/assets/${ASSET_ID}")"

        if [ "$ASSET_STATUS" != "200" ]; then
            echo "::error::GitHub Release asset API returned HTTP $ASSET_STATUS for asset ID $ASSET_ID."
            exit 1
        fi

    elif [[ "$GAME_URL" == *gofile.io/d/* || "$GAME_URL" == *gofile.io/file/* ]]; then
        echo "Resolving GoFile share link through the authenticated GoFile API..."

        : "${GOFILE_ACCOUNT_TOKEN:?Set the GOFILE_ACCOUNT_TOKEN GitHub Actions secret to use GoFile links}"
        CONTENT_ID="$(printf '%s' "$GAME_URL" | sed -nE 's#.*gofile\.io/d/([^/?#]+).*#\1#p; s#.*gofile\.io/file/([^/?#]+).*#\1#p' | head -1)"
        [ -n "$CONTENT_ID" ] || {
            echo "::error::Could not extract a GoFile share ID from GAME_URL"
            exit 1
        }

        curl -fsSL --retry 3 --retry-all-errors \
            -H "Authorization: Bearer $GOFILE_ACCOUNT_TOKEN" \
            -H "Accept: application/json" \
            "https://api.gofile.io/contents/$CONTENT_ID?page=1&pageSize=1000" \
            -o gofile-metadata.json

        python3 - <<'PY'
import json, sys
with open("gofile-metadata.json", encoding="utf-8") as f:
    payload = json.load(f)
if payload.get("status") != "ok":
    print("::error::GoFile API did not return status=ok:", payload.get("status"))
    sys.exit(1)
found = []
def walk(node):
    if isinstance(node, dict):
        if node.get("type") == "file" and node.get("link"):
            found.append((node.get("name", ""), node["link"], int(node.get("size") or 0)))
        for value in node.values():
            walk(value)
    elif isinstance(node, list):
        for value in node:
            walk(value)
walk(payload.get("data") or {})
preferred = [x for x in found if x[0].lower().endswith((".xex", ".iso", ".xiso", ".zip", ".7z"))]
if len(preferred) == 1:
    selected = preferred[0]
elif len(found) == 1:
    selected = found[0]
else:
    print("::error::GoFile share must contain exactly one unambiguous game file (XEX/ISO/XISO/ZIP/7Z).")
    print("Files:", [x[0] for x in found])
    sys.exit(1)
with open("gofile-download-url.txt", "w", encoding="utf-8") as f:
    f.write(selected[1])
print("GoFile file selected:", selected[0], "size:", selected[2])
PY

        GOFILE_DOWNLOAD_URL="$(cat gofile-download-url.txt)"
        curl -fL --retry 4 --retry-all-errors \
            --connect-timeout 30 \
            -H "Authorization: Bearer $GOFILE_ACCOUNT_TOKEN" \
            -b "accountToken=$GOFILE_ACCOUNT_TOKEN" \
            -o download.bin "$GOFILE_DOWNLOAD_URL"

    else
        echo "Downloading from direct URL..."

        curl -fL --retry 3 --retry-all-errors \
            -o download.bin "$GAME_URL"
    fi
}

echo "Starting game file download..."
download_file

[ -s download.bin ] || {
    echo "::error::Download failed or returned an empty file"
    exit 1
}

if head -c 1024 download.bin | grep -Eiq '<html|<!doctype'; then
    echo "::error::The URL returned a web page instead of a game file."
    echo "Check Google Drive sharing permissions: Anyone with the link."
    exit 1
fi

kind="$(file -b download.bin)"
size="$(stat -f%z download.bin 2>/dev/null || stat -c%s download.bin)"

echo "Downloaded: $((size / 1048576)) MB"
echo "File type: $kind"

mkdir -p extracted

extract_iso() {
    local image="$1"

    [ -f "$HERE/xiso_extract.py" ] || {
        echo "::error::xiso_extract.py is missing beside this script"
        exit 1
    }

    echo "Extracting Xbox 360 disc image..."

    python3 -I "$HERE/xiso_extract.py" \
        "$image" default.xex extracted/default.xex

    [ -s extracted/default.xex ] || {
        echo "::error::Could not extract default.xex from disc image"
        exit 1
    }
}

case "$kind" in
    *Zip*|*ZIP*)
        echo "Extracting ZIP archive..."
        unzip -q download.bin -d extracted
        ;;

    *7-zip*|*7-Zip*)
        echo "Extracting 7Z archive..."

        brew list p7zip >/dev/null 2>&1 || brew install p7zip

        7z x -y -oextracted download.bin >/dev/null
        ;;

    *)
        # A standalone Xbox 360 XEX is also reported by macOS file(1) as
        # "Microsoft Xbox 360 executable". Do not confuse that with an
        # Xbox 360 disc image; only route actual disc/container signatures
        # through the XDVDFS extractor.
        if [[ "$kind" == *"Xbox 360 executable"* || "$kind" == *"Xbox executable"* ]]; then
            echo "Detected standalone Xbox executable; staging it directly..."
            cp download.bin extracted/default.xex
        elif [[ "$kind" == *"Xbox"* || "$kind" == *"ISO 9660"* ]] \
            || [ "$size" -gt 100000000 ]; then
            extract_iso download.bin
        else
            echo "Treating download as a direct XEX file..."
            cp download.bin extracted/default.xex
        fi
        ;;
esac

XEX="$(find extracted -type f -iname default.xex -print -quit || true)"

if [ -z "$XEX" ]; then
    IMAGE="$(find extracted -type f \
        \( -iname '*.iso' -o -iname '*.xiso' \) \
        -print -quit || true)"

    if [ -n "$IMAGE" ]; then
        extract_iso "$IMAGE"
        XEX="$(find extracted -type f -iname default.xex -print -quit || true)"
    fi
fi

[ -n "$XEX" ] && [ -s "$XEX" ] || {
    echo "::error::default.xex was not found in downloaded files"
    echo "Files found:"
    find extracted -type f | head -40
    exit 1
}

cp "$XEX" "$OUT/default.xex"

FINAL_SIZE="$(stat -f%z "$OUT/default.xex" 2>/dev/null || stat -c%s "$OUT/default.xex")"
SHA="$(shasum -a 256 "$OUT/default.xex" | cut -d' ' -f1)"

echo "----------------------------------------"
echo "default.xex extracted successfully"
echo "Size: $FINAL_SIZE bytes"
echo "SHA256: $SHA"
echo "Output: $OUT/default.xex"
echo "----------------------------------------"

if [ "$FINAL_SIZE" -lt 1000000 ]; then
    echo "::error::default.xex is too small to be a valid game executable"
    exit 1
fi

if [ "$FINAL_SIZE" -lt 20000000 ]; then
    echo "::warning::default.xex is smaller than expected. Verify the game version."
fi
