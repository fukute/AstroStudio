#!/bin/bash
# Builds AstroStudio.app for distribution: Release, for Apple silicon and Intel (universal), with LibRaw
# linked statically (tools/build_libraw.sh), so it runs on any Mac with macOS 12 or later, without Homebrew.
#
#   tools/build_mac_app.sh                 # -> build/AstroStudio.app, build/AstroStudio-<version>-macOS.zip
#   ARCHS=x86_64 tools/build_mac_app.sh    # one architecture only
#
# The app is signed "to run locally" (ad hoc): on another Mac, macOS asks once (System Settings > Privacy &
# Security > Open Anyway), see README.md. With a Developer ID (Apple Developer Program) it is signed for
# distribution, and notarized, so that it opens without that:
#   DEVELOPER_ID="Developer ID Application: NAME (TEAMID)" NOTARY_PROFILE=AstroStudio tools/build_mac_app.sh
# (once before: xcrun notarytool store-credentials AstroStudio). Or an App Store Connect API key:
#   NOTARY_KEY=AuthKey_X.p8 NOTARY_KEY_ID=X NOTARY_ISSUER=… instead of NOTARY_PROFILE.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
ARCHS="${ARCHS:-arm64 x86_64}"
LIB="ThirdParty/LibRaw/lib/libraw_r.a"

# xcodebuild needs Xcode itself: when the active developer directory is the Command Line Tools
# (xcode-select -p), use an installed Xcode for this script only (DEVELOPER_DIR)
if ! xcodebuild -version > /dev/null 2>&1; then
    XCODE=""
    while IFS= read -r APP; do
        if [ -n "$APP" ] && [ -x "$APP/Contents/Developer/usr/bin/xcodebuild" ]; then
            XCODE="$APP"
            break
        fi
    done < <(printf '%s\n' /Applications/Xcode.app /Applications/Xcode-beta.app; \
             mdfind "kMDItemCFBundleIdentifier == 'com.apple.dt.Xcode'" 2>/dev/null)
    if [ -z "$XCODE" ]; then
        echo "Xcode が見つかりません（xcodebuild には Command Line Tools ではなく Xcode が必要です）。"
        echo "App Store から Xcode を入れてから、もう一度実行してください。"
        exit 1
    fi
    export DEVELOPER_DIR="$XCODE/Contents/Developer"
    echo "Using $XCODE (DEVELOPER_DIR)"
    if ! xcodebuild -version > /dev/null 2>&1; then
        xcodebuild -version || true
        echo "Xcode を一度起動して追加のコンポーネントを入れるか、sudo xcodebuild -license accept を実行してください。"
        exit 1
    fi
fi

# LibRaw for every architecture
NEED_LIBRAW=0
if [ ! -f "$LIB" ]; then
    NEED_LIBRAW=1
else
    for A in $ARCHS; do
        lipo "$LIB" -verify_arch "$A" 2>/dev/null || NEED_LIBRAW=1
    done
fi
if [ "$NEED_LIBRAW" = 1 ]; then
    LIBRAW_ARCHS="$ARCHS" tools/build_libraw.sh
fi

# the app
DERIVED="build/DerivedData"
LOG="build/xcodebuild.log"
mkdir -p build
echo "Building AstroStudio ($ARCHS), log: $LOG"
if ! xcodebuild -project AstroStudio.xcodeproj -scheme AstroStudio -configuration Release \
        -derivedDataPath "$DERIVED" ARCHS="$ARCHS" ONLY_ACTIVE_ARCH=NO build > "$LOG" 2>&1; then
    grep -E "error:" "$LOG" | head -30 || true
    tail -5 "$LOG"
    echo "Build failed (see $LOG)"
    exit 1
fi

APP="build/AstroStudio.app"
rm -rf "$APP"
ditto "$DERIVED/Build/Products/Release/AstroStudio.app" "$APP"
BIN="$APP/Contents/MacOS/AstroStudio"

# nothing from Homebrew
if otool -L "$BIN" | grep -E "/opt/homebrew|/usr/local" ; then
    echo "The app links a library from Homebrew (above): run tools/build_libraw.sh, then this script again"
    exit 1
fi

# licences in the app
LIC="$APP/Contents/Resources/Licenses"
mkdir -p "$LIC"
cp LICENSE THIRD_PARTY_NOTICES.md "$LIC/"
cp ThirdParty/LibRaw/LICENSE.CDDL ThirdParty/LibRaw/LICENSE.LGPL ThirdParty/LibRaw/COPYRIGHT "$LIC/" 2>/dev/null || true
[ -f ThirdParty/LibRaw/VERSION ] && cp ThirdParty/LibRaw/VERSION "$LIC/LibRaw-VERSION"

# sign again after adding the files (ad hoc: "Sign to Run Locally")
if [ -n "${DEVELOPER_ID:-}" ]; then
    codesign --force --options runtime --timestamp --entitlements Config/AstroStudio-Mac.entitlements \
        --sign "$DEVELOPER_ID" "$APP"
else
    codesign --force --deep --sign - "$APP"
fi
codesign --verify --deep --strict "$APP"

VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Contents/Info.plist" 2>/dev/null || echo dev)"
ZIP="build/AstroStudio-$VERSION-macOS.zip"
rm -f "$ZIP"
ditto -c -k --sequesterRsrc --keepParent "$APP" "$ZIP"

NOTARY=()
if [ -n "${NOTARY_PROFILE:-}" ]; then
    NOTARY=(--keychain-profile "$NOTARY_PROFILE")
elif [ -n "${NOTARY_KEY:-}" ]; then
    NOTARY=(--key "$NOTARY_KEY" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER")
fi
if [ -n "${DEVELOPER_ID:-}" ] && [ ${#NOTARY[@]} -gt 0 ]; then
    echo "Notarizing (some minutes)…"
    xcrun notarytool submit "$ZIP" "${NOTARY[@]}" --wait | tee build/notary.log
    if ! grep -q "status: Accepted" build/notary.log; then
        ID="$(awk '/^ *id:/ {print $2; exit}' build/notary.log)"
        [ -n "$ID" ] && xcrun notarytool log "$ID" "${NOTARY[@]}" || true
        exit 1
    fi
    xcrun stapler staple "$APP"
    rm -f "$ZIP"
    ditto -c -k --sequesterRsrc --keepParent "$APP" "$ZIP"
    spctl --assess --type execute --verbose "$APP"
fi

echo
echo "Architectures: $(lipo -archs "$BIN")"
echo "App: $APP"
echo "Zip: $ZIP"
