#!/bin/bash
# MoltenVK for the iOS build: the dynamic framework the app embeds and opens,
# and the Vulkan headers the runtime compiles against. From the latest
# KhronosGroup/MoltenVK release (gh, with the workflow's token).
#   $1  where to put it (default build-ios-deps); prints the two paths it found
set -euo pipefail
DEST=${1:-build-ios-deps}
mkdir -p "$DEST" && cd "$DEST"
if [ ! -d MoltenVK-release ]; then
    mkdir MoltenVK-release
    # The iOS-only package if the release has one, else the full one.
    # With gh where it is signed in (GitHub Actions); elsewhere (Bitrise,
    # Codemagic) from the public release page with curl.
    if command -v gh >/dev/null 2>&1 && gh auth status >/dev/null 2>&1; then
        gh release download --repo KhronosGroup/MoltenVK --pattern 'MoltenVK-ios.tar' --dir MoltenVK-release 2>/dev/null ||
        gh release download --repo KhronosGroup/MoltenVK --pattern 'MoltenVK-all.tar' --dir MoltenVK-release
    else
        api_headers=()
        if [ -n "${GITHUB_TOKEN:-}" ]; then
            api_headers=(-H "Authorization: Bearer $GITHUB_TOKEN")
        fi
        urls=$(curl --fail --show-error --location --silent --retry 8 --retry-all-errors --retry-delay 5 --connect-timeout 30 --max-time 180 "${api_headers[@]}" -H "Accept: application/vnd.github+json" https://api.github.com/repos/KhronosGroup/MoltenVK/releases/latest |
               python3 -c 'import json,sys; [print(a["browser_download_url"]) for a in json.load(sys.stdin)["assets"]]')
        url=$(printf '%s\n' "$urls" | grep '/MoltenVK-ios.tar$' | head -1 || true)
        [ -n "$url" ] || url=$(printf '%s\n' "$urls" | grep '/MoltenVK-all.tar$' | head -1)
        curl --fail --show-error --location --silent --retry 8 --retry-all-errors --retry-delay 5 --connect-timeout 30 --max-time 900 -o "MoltenVK-release/$(basename "$url")" "$url"
    fi
    (cd MoltenVK-release && for t in *.tar; do tar -xf "$t"; done)
fi
framework=$(find "$PWD/MoltenVK-release" -type d -path '*dynamic*' -path '*ios-arm64/MoltenVK.framework' | grep -v simulator | head -1 || true)
include=$(dirname "$(find "$PWD/MoltenVK-release" -type f -path '*include/vulkan/vulkan.h' | head -1)")
include=$(dirname "$include")
if [ -z "$framework" ]; then
    echo "no dynamic iOS MoltenVK.framework in the release; it holds:"
    find "$PWD/MoltenVK-release" -maxdepth 6 -type d | head -60
    exit 1
fi
echo "MOLTENVK_FRAMEWORK=$framework"
echo "MOLTENVK_INCLUDE=$include"
