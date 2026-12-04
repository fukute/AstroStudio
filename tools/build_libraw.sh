#!/bin/bash
# Builds LibRaw (camera RAW / DNG) from its source as a static library in ThirdParty/LibRaw,
# so that AstroStudio does not need Homebrew's LibRaw.
#
#   macOS: universal (arm64 + x86_64) for macOS 13 or later -> the app can be built for Intel Macs
#          and Apple silicon, and runs on Macs without Homebrew
#   Linux: this machine's architecture (used by CMakeLists.txt)
#
#   tools/build_libraw.sh                 # LibRaw 0.22.3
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

if [ "$(uname)" = "Darwin" ]; then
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
