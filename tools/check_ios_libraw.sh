#!/bin/sh
# Xcode, target "AstroStudio iOS" (a build phase before the sources): the LibRaw that the app links is the one
# of tools/build_libraw.sh --ios, for the platform being built (devices or simulator). A missing one, or one
# made for the Mac, says so here instead of a linker error ("built for 'macOS'").
set -u

# built without LibRaw (the ASTRO_IOS_LIBRAW_ lines commented out in Config/AstroStudio.xcconfig)
[ -n "${ASTRO_IOS_LIBRAW_DEFINES:-}" ] || exit 0

LIB="$SRCROOT/ThirdParty/LibRaw-iOS/$PLATFORM_NAME/lib/libraw_r.a"
if [ ! -f "$LIB" ]; then
    echo "error: iPhone・iPad 用の LibRaw がありません（$LIB）。ターミナルで tools/build_libraw.sh --ios を実行してください。RAW なしでビルドするときは Config/AstroStudio.xcconfig の ASTRO_IOS_LIBRAW_ の 2 行の先頭に // を付けます。"
    exit 1
fi

# the platform of its objects (LC_BUILD_VERSION): 2 iOS, 7 iOS simulator (1: macOS)
want=2
[ "$PLATFORM_NAME" = "iphonesimulator" ] && want=7
got=$(xcrun otool -l "$LIB" 2>/dev/null | awk '/LC_BUILD_VERSION/ { f = 1 } f && $1 == "platform" { print $2; exit }')
if [ -n "$got" ] && [ "$got" != "$want" ]; then
    case "$got" in
        1) what="macOS" ;;
        2) what="iOS（実機）" ;;
        7) what="iOS シミュレーター" ;;
        *) what="platform $got" ;;
    esac
    echo "error: $LIB は $what 用です（$PLATFORM_NAME には使えません）。tools/build_libraw.sh --ios で作り直してください。"
    exit 1
fi
exit 0
