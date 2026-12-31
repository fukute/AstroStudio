#!/bin/bash
# Installs the camera makers' SDK libraries for AstroStudio on macOS (Apple silicon and Intel).
#
#   tools/install_camera_sdks.sh                  ZWO, Player One, QHY (PoleMaster too), SVBONY
#   tools/install_camera_sdks.sh zwo qhy          only these
#
# The makers give the INDI project their libraries for Macs (github.com/indilib/indi-3rdparty). This script gets them
# from there and puts them in
#   ~/Library/Application Support/AstroStudio/lib
# where AstroStudio looks for them. They need libusb (Homebrew: brew install libusb). Each is licensed by its maker.
set -euo pipefail

if [ "$(uname)" != "Darwin" ]; then
    echo "This script is for macOS. On Linux, use the makers' SDKs or the INDI packages (libasi, libplayerone, libqhy, libsvbony)."
    exit 1
fi

REF="${INDI_REF:-master}"
BASE="https://raw.githubusercontent.com/indilib/indi-3rdparty/$REF"
DEST="$HOME/Library/Application Support/AstroStudio/lib"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$DEST"

get() { curl -fsSL --retry 3 -o "$TMP/$2" "$BASE/$1"; }

# $1: the library's name; $2: its file for both processors, or $2 (Apple silicon) and $3 (Intel)
install_library() {
    local name="$1" out="$TMP/$1.dylib"
    if [ $# -eq 2 ]; then
        get "$2" "$name.dylib"
    else
        get "$2" arm64.bin
        get "$3" x64.bin
        # one library for both (ZWO's Intel one also has an old 32-bit part, left out)
        lipo "$TMP/x64.bin" -thin x86_64 -output "$TMP/x86_64.dylib" 2> /dev/null || cp "$TMP/x64.bin" "$TMP/x86_64.dylib"
        lipo -create "$TMP/arm64.bin" "$TMP/x86_64.dylib" -output "$out"
    fi
    # they ask for @rpath/libusb-1.0.0.dylib: next to them, or Homebrew's
    if ! install_name_tool -add_rpath @loader_path -add_rpath /opt/homebrew/lib -add_rpath /usr/local/lib "$out" 2> /dev/null; then
        echo "  (the search paths of $name could not be added; AstroStudio's own are used)"
    fi
    codesign --force --sign - "$out" 2> /dev/null
    cp "$out" "$DEST/$name.dylib"
    echo "Installed: $DEST/$name.dylib ($(lipo -archs "$DEST/$name.dylib"))"
}

[ $# -gt 0 ] || set -- zwo playerone qhy svbony
for maker in "$@"; do
    case "$maker" in
        zwo)
            install_library libASICamera2 libasi/mac_arm64/libASICamera2.bin libasi/mac_x64/libASICamera2.bin
            get libasi/license.txt license.txt && cp "$TMP/license.txt" "$DEST/ZWO-ASICamera2-license.txt" ;;
        playerone)
            install_library libPlayerOneCamera libplayerone/mac/libPlayerOneCamera.bin
            get libplayerone/license.txt license.txt && cp "$TMP/license.txt" "$DEST/PlayerOne-license.txt" ;;
        qhy) install_library libqhyccd libqhy/mac_arm64/libqhyccd.bin libqhy/mac_x64/libqhyccd.bin ;;
        svbony) install_library libSVBCameraSDK libsvbony/libSVBCameraSDK_mac64.bin ;;
        *) echo "Unknown: $maker (zwo, playerone, qhy, svbony)"; exit 1 ;;
    esac
done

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
echo "Done. In AstroStudio, press ↻ in the camera list (Live stack or Polar alignment) to find the cameras."
