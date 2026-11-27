#!/bin/bash
# Builds PES2017.ipa on any macOS CI (Bitrise, Codemagic, a Mac): the same
# steps as .github/workflows/ios.yml, without GitHub's releases and caches.
#
#   tools/ci/build_ios.sh prepare   tools, the game's executable, MoltenVK, and
#                                   PPC_KEY: the key the compiled game code is
#                                   cached under (exported with envman on Bitrise)
#   tools/ci/build_ios.sh build     the build; reuses ppc-cache/ when its key
#                                   matches, and leaves ppc-cache/ ready to be
#                                   cached for the next build; the IPA goes to
#                                   $OUT_DIR (default: the source folder)
#
# Needs GAME_URL: a direct or Google Drive link to the Europe Xbox 360 release's
# default.xex (or the disc image, or a .zip of either). Nothing made from the
# game may go anywhere public: the IPA and ppc-cache/ contain its code.
set -euo pipefail
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
GAME_DIR="$ROOT/../GAME"
DEPS="$ROOT/../build-deps"
export PROFILE=${PROFILE:-balanced}
OUT_DIR=${OUT_DIR:-$ROOT}
mkdir -p "$DEPS"

setvar() {   # an environment variable for this and the later steps
    export "$1=$2"
    if command -v envman >/dev/null 2>&1; then envman add --key "$1" --value "$2"; fi
    printf '%s=%s\n' "$1" "$2" >> "$DEPS/env"
}
loadvars() { [ -f "$DEPS/env" ] && set -a && . "$DEPS/env" && set +a || true; }

prepare() {
    : > "$DEPS/env"
    df -h / | tail -1
    brew install ninja zstd >/dev/null 2>&1 || brew install ninja zstd
    command -v cmake >/dev/null 2>&1 || brew install cmake
    xcodebuild -version
    xcrun --sdk iphoneos --show-sdk-version

    # The game's executable (32 MB): the only file of the disc the recompiler reads.
    if [ ! -f "$GAME_DIR/default.xex" ]; then tools/ios/fetch_game.sh "$GAME_DIR"; fi
    size=$(stat -f%z "$GAME_DIR/default.xex")
    [ "$size" -gt 20000000 ] || { echo "error: default.xex is $size bytes, not the game's"; exit 1; }
    xex_sha=$(shasum -a 256 "$GAME_DIR/default.xex" | cut -d' ' -f1)

    tools/ios/fetch_moltenvk.sh "$DEPS/moltenvk" > "$DEPS/moltenvk.env"
    cat "$DEPS/moltenvk.env"
    while IFS='=' read -r k v; do [[ "$k" == MOLTENVK_* ]] && setvar "$k" "$v"; done < "$DEPS/moltenvk.env"

    # The compiled game code depends only on the executable, the recompiler, its
    # flags and the toolchain -- not on the runtime -- so it is cached under a key
    # of those, and a build that finds it compiles only the runtime.
    files=$(find config/PES.toml tools/*.py third_party/XenonRecomp/XenonRecomp third_party/XenonRecomp/XenonUtils \
                 build.sh CMakeLists.txt cmake/ios.cmake runtime/mmio_hook.h runtime/guest_memory.h -type f 2>/dev/null | LC_ALL=C sort)
    files_sha=$(for f in $files; do shasum -a 256 "$f"; done | shasum -a 256 | cut -c1-40)
    xcode=$(xcodebuild -version | tr -d ' \n')
    key=$(printf '%s' "v1|$xex_sha|$PROFILE|$files_sha|$xcode|O2-NDEBUG-diagOFF" | shasum -a 256 | cut -c1-20)
    setvar PPC_KEY "$key"
    echo "the compiled game code's cache key: $key"
}

build() {
    loadvars
    : "${PPC_KEY:?run prepare first}"
    prebuilt=""
    if [ -f ppc-cache/KEY ] && [ "$(cat ppc-cache/KEY)" = "$PPC_KEY" ] && [ -f ppc-cache/libppc_recomp.a ] \
       && [ -f ppc-cache/files.tar ]; then
        tar -xf ppc-cache/files.tar
        prebuilt="$ROOT/ppc-cache/libppc_recomp.a"
        echo "reusing the cached game code: only the runtime is compiled"
    else
        echo "no cached game code for this key: recompiling the game (the long part, once)"
        rm -rf ppc-cache
        GAME="$GAME_DIR" RECOMPILE_ONLY=1 ./build.sh
        tail -3 logs-recomp.txt 2>/dev/null || true
    fi

    # The XMA decoder's FFmpeg branch, with retries and git as a fallback.
    sha=d980192e175e6ff95bcd287af77e16fcb6597974
    ff="$DEPS/ffmpeg_xma"
    if [ ! -f "$ff/libavcodec/avcodec.c" ]; then
        rm -rf "$ff" && mkdir -p "$ff"
        ok=
        for i in 1 2 3 4 5; do
            if curl -fsSL --retry 2 -o "$DEPS/ffmpeg_xma.tar.gz" "https://github.com/has207/FFmpeg/archive/$sha.tar.gz" \
               && echo "9237b42a9d27579127ffdba6e952b8a9c0826495d0bcdbfa19e4a71e39fe8974  $DEPS/ffmpeg_xma.tar.gz" | shasum -a 256 -c - >/dev/null \
               && tar -xzf "$DEPS/ffmpeg_xma.tar.gz" -C "$ff" --strip-components=1; then ok=1; break; fi
            echo "FFmpeg archive attempt $i failed; waiting"; sleep $((i * 20))
        done
        if [ -z "$ok" ]; then
            rm -rf "$ff" && mkdir -p "$ff"
            git -C "$ff" init -q
            git -C "$ff" remote add origin https://github.com/has207/FFmpeg.git
            git -C "$ff" fetch -q --depth 1 origin "$sha"
            git -C "$ff" checkout -q FETCH_HEAD
        fi
        rm -f "$DEPS/ffmpeg_xma.tar.gz"
    fi

    cmake -S . -B build-ios -G Ninja \
        -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 -DCMAKE_OSX_SYSROOT=iphoneos \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
        -DPES17_DIAGNOSTICS=OFF -DPES17_VULKAN_INCLUDE="$MOLTENVK_INCLUDE" \
        ${prebuilt:+-DPES17_PREBUILT_PPC="$prebuilt"} \
        -DFETCHCONTENT_SOURCE_DIR_FFMPEG_XMA="$ff"

    # The runtime first, every error at once: these fail in seconds, the
    # generated code takes most of the build.
    objects=$(ninja -C build-ios -t targets all | grep -o '^CMakeFiles/pes17\.dir/[^:]*\.o' | sort -u)
    ninja -C build-ios -k 0 $objects

    # The generated code: a job per 4 GB of memory (its files are large), at
    # most one per core.
    cores=$(sysctl -n hw.ncpu)
    mem_gb=$(( $(sysctl -n hw.memsize) / 1073741824 ))
    jobs=$(( mem_gb / 4 )); [ "$jobs" -lt 2 ] && jobs=2; [ "$jobs" -gt "$cores" ] && jobs=$cores
    echo "$cores cores, $mem_gb GB: $jobs jobs"
    ninja -C build-ios -j"$jobs" pes17

    # Ready to be cached: the archive, and the headers and tables beside it.
    if [ -z "$prebuilt" ]; then
        rm -rf ppc-cache && mkdir -p ppc-cache
        cp build-ios/libppc_recomp.a ppc-cache/
        tar -cf ppc-cache/files.tar --exclude 'ppc/ppc_recomp.*.cpp' ppc pes config/pes_switch_tables.toml
        echo "$PPC_KEY" > ppc-cache/KEY
        du -sh ppc-cache
    fi

    package
}

package() {
    app=build-ios/PES2017.app
    mkdir -p "$app/Frameworks"
    rm -rf "$app/Frameworks/MoltenVK.framework"
    cp -R "$MOLTENVK_FRAMEWORK" "$app/Frameworks/"
    cp cmake/ios/icon/*.png "$app/"
    xcrun actool cmake/ios/Assets.xcassets --compile "$app" --platform iphoneos \
        --minimum-deployment-target 16.0 --target-device iphone --target-device ipad \
        --app-icon AppIcon --output-partial-info-plist "$DEPS/icon-partial.plist" >/dev/null \
      || echo "warning: actool could not build the icon catalog; the PNG icons are still there"
    rm -rf "$app/Settings.bundle"
    cp -R cmake/ios/Settings.bundle "$app/"
    plutil -lint "$app"/Settings.bundle/*.plist
    codesign --force --sign - "$app/Frameworks/MoltenVK.framework" || echo "warning: could not sign MoltenVK.framework"
    codesign --force --sign - --entitlements cmake/ios/entitlements.plist "$app" \
      || echo "warning: could not sign the app with its entitlements (increased memory limit)"
    codesign -d --entitlements - "$app" || true
    rm -rf "$DEPS/Payload" && mkdir -p "$DEPS/Payload" && cp -R "$app" "$DEPS/Payload/"
    mkdir -p "$OUT_DIR"
    (cd "$DEPS" && rm -f PES2017.ipa && zip -qry PES2017.ipa Payload)
    mv "$DEPS/PES2017.ipa" "$OUT_DIR/PES2017.ipa"
    ls -la "$OUT_DIR/PES2017.ipa"
}

case "${1:-}" in
    prepare) prepare ;;
    build) build ;;
    all) prepare; build ;;
    *) echo "usage: $0 prepare|build|all"; exit 2 ;;
esac
