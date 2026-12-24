#!/bin/bash
# iPhone / iPad that Xcode does not offer as a run destination (Xcode 27 and a device on iOS 16, such as the
# first iPad Pro): builds and signs the app from the terminal, makes AstroStudio.ipa, and installs it with
# ios-deploy when that is there (brew install ios-deploy). Without ios-deploy: drag build/AstroStudio.ipa onto the
# device in the Finder (the device's page, General) or in Apple Configurator. Then start it from the home screen.
#
#   tools/ios_device_install.sh            # Debug (the default; what Xcode runs)
#   CONFIG=Release tools/ios_device_install.sh
#   tools/ios_device_install.sh <UDID>     # one device of several (ios-deploy --detect lists them)
#
# The device has to be in the team's devices (it was run once from Xcode, or added on developer.apple.com), and
# the Team ID set in Config/AstroStudio.local.xcconfig (ASTRO_IOS_TEAM). If the app closes at once on iOS 16, the
# reason is in the device's crash report (設定 → プライバシーとセキュリティ → 解析および改善 → 解析データ →
# AstroStudio-…): Xcode 27 can leave references to iOS 17 parts of the Swift runtime in an app ("Symbol not
# found … libswiftCore"), which no setting of the project can avoid.
set -euo pipefail
cd "$(dirname "$0")/.."
CONFIG="${CONFIG:-Debug}"
OUT=build/ios-device

xcodebuild -project AstroStudio.xcodeproj -scheme "AstroStudio iOS" -configuration "$CONFIG" \
    -sdk iphoneos -destination 'generic/platform=iOS' -derivedDataPath "$OUT" -allowProvisioningUpdates build
APP="$OUT/Build/Products/$CONFIG-iphoneos/AstroStudio.app"
[ -d "$APP" ] || { echo "error: $APP is missing" >&2; exit 1; }

# the .ipa (a zip with Payload/AstroStudio.app) for the Finder / Apple Configurator
rm -rf "$OUT/Payload" build/AstroStudio.ipa
mkdir -p "$OUT/Payload"
cp -R "$APP" "$OUT/Payload/"
(cd "$OUT" && /usr/bin/zip -qry ../AstroStudio.ipa Payload)
rm -rf "$OUT/Payload"
echo "made build/AstroStudio.ipa"

if command -v ios-deploy >/dev/null 2>&1; then
    if [ $# -ge 1 ]; then ios-deploy --bundle "$APP" --id "$1"; else ios-deploy --bundle "$APP"; fi
    echo "installed: start AstroStudio on the device"
else
    echo "ios-deploy is not installed (brew install ios-deploy): drag build/AstroStudio.ipa onto the device in the Finder"
fi
