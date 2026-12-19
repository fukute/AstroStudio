#!/bin/bash
# Builds LibRaw (camera RAW / DNG) from its source as a static library in ThirdParty/LibRaw,
# so that AstroStudio does not need Homebrew's LibRaw.
#
#   macOS: universal (arm64 + x86_64) for macOS 13 or later -> the app can be built for Intel Macs
#          and Apple silicon, and runs on Macs without Homebrew
#   Linux: this machine's architecture (used by CMakeLists.txt)
#   --ios: iPhone / iPad (iOS 16 or later) in ThirdParty/LibRaw-iOS: the devices (arm64) and the simulator
#          (arm64 + x86_64), used by the "AstroStudio iOS" target of AstroStudio.xcodeproj
#
#   tools/build_libraw.sh                 # LibRaw 0.22.3
#   tools/build_libraw.sh --ios
#   LIBRAW_VERSION=0.21.4 tools/build_libraw.sh
#
# LibRaw is used unmodified under the CDDL 1.0 (it is dual licensed LGPL 2.1 / CDDL 1.0). Its licence
# files are copied to ThirdParty/LibRaw/ and into the app by tools/build_mac_app.sh.
# Built with zlib (deflate-compressed DNG). Without libjpeg, lossy-compressed DNG cannot be read.
set -euo pipefail

VERSION="${LIBRAW_VERSION:-0.22.3}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/ThirdParty/LibRaw"
WORK="$ROOT/build/libraw-$VERSION"
URL="https://github.com/LibRaw/LibRaw/archive/refs/tags/$VERSION.tar.gz"
IOS=0
[ "${1:-}" = "--ios" ] && IOS=1

if [ "$IOS" = 1 ]; then
    # xcode-select may point at the Command Line Tools (no iPhone SDK): then use Xcode.app itself
    if ! xcrun --sdk iphoneos --show-sdk-path >/dev/null 2>&1; then
        for DEV in /Applications/Xcode.app/Contents/Developer /Applications/Xcode*.app/Contents/Developer; do
            if [ -d "$DEV/Platforms/iPhoneOS.platform" ]; then
                export DEVELOPER_DIR="$DEV"
                echo "Using $DEV (xcode-select: $(xcode-select -p 2>/dev/null))"
                break
            fi
        done
    fi
    for SDK in iphoneos iphonesimulator; do
        if ! xcrun --sdk "$SDK" --show-sdk-path >/dev/null 2>&1; then
            echo "No $SDK SDK. Install iOS in Xcode (Settings > Components), or: sudo xcode-select -s /Applications/Xcode.app/Contents/Developer" >&2
            echo "$SDK の SDK がありません。Xcode の設定 > Components で iOS を入れるか、sudo xcode-select -s /Applications/Xcode.app/Contents/Developer を実行してください" >&2
            exit 1
        fi
    done
    OUT="$ROOT/ThirdParty/LibRaw-iOS"
    JOBS="$(sysctl -n hw.ncpu)"
    MIN_IOS="${IPHONEOS_DEPLOYMENT_TARGET:-16.0}"
    # "sdk:arch" … each makes one library; the simulator's are put together (lipo)
    ARCHS="iphoneos:arm64 iphonesimulator:arm64 iphonesimulator:x86_64"
elif [ "$(uname)" = "Darwin" ]; then
    ARCHS="${LIBRAW_ARCHS:-arm64 x86_64}"
    JOBS="$(sysctl -n hw.ncpu)"
    MIN_MACOS="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
else
    ARCHS="native"
    JOBS="$(nproc 2>/dev/null || echo 4)"
fi

echo "LibRaw $VERSION ($ARCHS) -> $OUT"
mkdir -p "$WORK"
if [ ! -f "$WORK/source/Makefile.dist" ]; then
    rm -rf "$WORK/source"
    echo "Downloading $URL"
    if curl -fL --retry 3 -o "$WORK/libraw.tar.gz" "$URL"; then
        mkdir -p "$WORK/source"
        tar -xzf "$WORK/libraw.tar.gz" -C "$WORK/source" --strip-components 1
    else
        echo "Download failed, trying git"
        git clone --quiet --depth 1 --branch "$VERSION" https://github.com/LibRaw/LibRaw.git "$WORK/source"
    fi
fi

if [ "$IOS" = 1 ]; then
    rm -rf "$OUT/include/libraw" "$OUT/iphoneos" "$OUT/iphonesimulator"
    mkdir -p "$OUT/include" "$OUT/iphoneos/lib" "$OUT/iphonesimulator/lib"
    SIM=()
    for ITEM in $ARCHS; do
        SDK="${ITEM%%:*}"
        ARCH="${ITEM##*:}"
        DIR="$WORK/$SDK-$ARCH"
        rm -rf "$DIR"
        cp -R "$WORK/source" "$DIR"
        mkdir -p "$DIR/lib" "$DIR/object"
        SYSROOT="$(xcrun --sdk "$SDK" --show-sdk-path)"
        if [ "$SDK" = "iphoneos" ]; then MIN="-miphoneos-version-min=$MIN_IOS"; else MIN="-mios-simulator-version-min=$MIN_IOS"; fi
        FLAGS="-arch $ARCH -isysroot $SYSROOT $MIN -O3 -I. -w -DUSE_ZLIB"
        echo "Building $SDK $ARCH"
        (cd "$DIR" && make -s -f Makefile.dist -j"$JOBS" CC="$(xcrun --sdk "$SDK" -f clang)" CXX="$(xcrun --sdk "$SDK" -f clang++)" \
            CFLAGS="$FLAGS" lib/libraw_r.a > "$WORK/build-$SDK-$ARCH.log")
        if [ "$SDK" = "iphoneos" ]; then cp "$DIR/lib/libraw_r.a" "$OUT/iphoneos/lib/"; else SIM+=("$DIR/lib/libraw_r.a"); fi
    done
    lipo -create "${SIM[@]}" -output "$OUT/iphonesimulator/lib/libraw_r.a"
    cp -R "$WORK/source/libraw" "$OUT/include/libraw"
    cp "$WORK/source/LICENSE.CDDL" "$WORK/source/LICENSE.LGPL" "$WORK/source/COPYRIGHT" "$OUT/"
    echo "$VERSION" > "$OUT/VERSION"
    echo "Devices: $(lipo -archs "$OUT/iphoneos/lib/libraw_r.a"), simulator: $(lipo -archs "$OUT/iphonesimulator/lib/libraw_r.a")"
    echo "Done: $OUT"
    exit 0
fi

LIBS=()
for ARCH in $ARCHS; do
    DIR="$WORK/$ARCH"
    rm -rf "$DIR"
    cp -R "$WORK/source" "$DIR"
    mkdir -p "$DIR/lib" "$DIR/object"
    FLAGS="-O3 -I. -w -DUSE_ZLIB"
    if [ "$ARCH" != "native" ]; then
        FLAGS="-arch $ARCH -mmacosx-version-min=$MIN_MACOS $FLAGS"
    else
        FLAGS="-fPIC $FLAGS"
    fi
    echo "Building $ARCH"
    (cd "$DIR" && make -s -f Makefile.dist -j"$JOBS" CC="${CC:-cc}" CXX="${CXX:-c++}" CFLAGS="$FLAGS" lib/libraw_r.a > "$WORK/build-$ARCH.log")
    LIBS+=("$DIR/lib/libraw_r.a")
done

rm -rf "$OUT/include/libraw" "$OUT/lib/libraw_r.a"
mkdir -p "$OUT/include" "$OUT/lib"
if [ "${#LIBS[@]}" -gt 1 ]; then
    lipo -create "${LIBS[@]}" -output "$OUT/lib/libraw_r.a"
else
    cp "${LIBS[0]}" "$OUT/lib/libraw_r.a"
fi
cp -R "$WORK/source/libraw" "$OUT/include/libraw"
cp "$WORK/source/LICENSE.CDDL" "$WORK/source/LICENSE.LGPL" "$WORK/source/COPYRIGHT" "$OUT/"
echo "$VERSION" > "$OUT/VERSION"

if [ "$(uname)" = "Darwin" ]; then
    echo "Architectures: $(lipo -archs "$OUT/lib/libraw_r.a")"
fi
echo "Done: $OUT/lib/libraw_r.a (headers in $OUT/include)"
