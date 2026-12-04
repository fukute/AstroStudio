#!/bin/bash
# Installs ZWO's ASI camera SDK library (libASICamera2) for AstroStudio on macOS.
#
#   tools/install_zwo_sdk.sh
#
# ZWO's own "Linux & Mac" SDK has the Mac library for Intel only. ZWO gives the INDI project a build for
# Apple silicon too (github.com/indilib/indi-3rdparty, libasi/mac_arm64; ZWO's licence allows passing it on):
# this script joins the Apple silicon and the Intel library into one and puts it in
#   ~/Library/Application Support/AstroStudio/lib/libASICamera2.dylib
# where AstroStudio looks for it. The library needs libusb (Homebrew: brew install libusb).
set -euo pipefail

if [ "$(uname)" != "Darwin" ]; then
    echo "This script is for macOS. On Linux, use ZWO's SDK (lib/x64 or lib/armv8) or the INDI package libasi."
    exit 1
fi

REF="${INDI_REF:-master}"
BASE="https://raw.githubusercontent.com/indilib/indi-3rdparty/$REF/libasi"
DEST="$HOME/Library/Application Support/AstroStudio/lib"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

echo "Downloading ZWO's library (Apple silicon and Intel) from INDI ($REF)"
curl -fsSL --retry 3 -o "$TMP/arm64.bin" "$BASE/mac_arm64/libASICamera2.bin"
curl -fsSL --retry 3 -o "$TMP/x64.bin" "$BASE/mac_x64/libASICamera2.bin"
curl -fsSL --retry 3 -o "$TMP/license.txt" "$BASE/license.txt"
VERSION="$(curl -fsSL "$BASE/CMakeLists.txt" | sed -n 's/.*ASICAM_VERSION "\([0-9.]*\)".*/\1/p' | head -1 || true)"

# one library for both (the Intel one also has an old 32-bit part, left out)
if ! lipo "$TMP/x64.bin" -thin x86_64 -output "$TMP/x86_64.dylib" 2> /dev/null; then
    cp "$TMP/x64.bin" "$TMP/x86_64.dylib"
fi
lipo -create "$TMP/arm64.bin" "$TMP/x86_64.dylib" -output "$TMP/libASICamera2.dylib"

# it asks for @rpath/libusb-1.0.0.dylib: next to it, or Homebrew's (the app also searches Homebrew's folders)
if ! install_name_tool -add_rpath @loader_path -add_rpath /opt/homebrew/lib -add_rpath /usr/local/lib \
        "$TMP/libASICamera2.dylib" 2> /dev/null; then
    echo "(the library's search paths could not be added; AstroStudio's own are used)"
fi
codesign --force --sign - "$TMP/libASICamera2.dylib" 2> /dev/null

mkdir -p "$DEST"
cp "$TMP/libASICamera2.dylib" "$DEST/libASICamera2.dylib"
cp "$TMP/license.txt" "$DEST/ZWO-ASICamera2-license.txt"
echo "Installed: $DEST/libASICamera2.dylib (SDK ${VERSION:-?}, $(lipo -archs "$DEST/libASICamera2.dylib"))"

# libusb
if [ -e /opt/homebrew/lib/libusb-1.0.0.dylib ] || [ -e /usr/local/lib/libusb-1.0.0.dylib ]; then
    echo "libusb: found"
elif command -v brew > /dev/null 2>&1; then
    echo "Installing libusb (Homebrew)"
    brew install libusb
else
    echo "libusb is needed: install Homebrew (https://brew.sh), then run: brew install libusb"
    exit 1
fi
echo "Done. In AstroStudio, press ↻ in the camera list (Live stack or Polar alignment) to find the camera."
