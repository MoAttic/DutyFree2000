#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Checks the built release packages in a folder. The CI job that builds them runs this once on the
# real files.
#   ci/verify-dist.sh <dist folder> <file version> [windows|linux|android]...
# With no platform it checks all three. android needs ANDROID_HOME with build-tools 35.0.0.
set -euo pipefail

fail() {
    echo "ci/verify-dist.sh: $*" >&2
    exit 1
}

[ "$#" -ge 2 ] || fail "usage: ci/verify-dist.sh <dist folder> <file version> [windows|linux|android]..."
dist=$(cd "$1" && pwd)
version=$2
shift 2
[ "$#" -gt 0 ] || set -- windows linux android
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

# A text must hold, or must not hold, a fixed string.
holds() {
    [[ $1 == *"$2"* ]] || fail "$3 lacks '$2'"
}
lacks() {
    [[ $1 != *"$2"* ]] || fail "$3 holds '$2'"
}

# The sorted member names of an archive listing on standard input must be exactly the arguments.
members() {
    local listed
    listed=$(tr -d '\r' | sed -e 's/ *$//' -e '/^$/d' | LC_ALL=C sort)
    [ "$listed" = "$(printf '%s\n' "$@")" ] || fail "an archive holds: $(echo $listed)"
}

verify_windows() {
    local pe="$dist/DutyFree2000-$version-windows-x86_64-installer.exe"
    local zip="$dist/DutyFree2000-$version-windows-x86_64-portable.zip"
    local text image library
    unzip -Z1 "$zip" | members LICENSE README.txt dutyfree2000.exe portable.txt
    text=$(unzip -p "$zip" LICENSE)
    holds "$text" "Loup Vaillant" "the portable LICENSE"
    # The section holds the game as a gzip stream. It is much smaller than the game it carries.
    x86_64-w64-mingw32-objcopy -O binary -j .payload "$pe" game.exe.gz
    [ "$(head -c 3 game.exe.gz | od -An -tx1 | tr -d ' \n')" = 1f8b08 ] || fail "the payload is no gzip stream"
    cp game.exe.gz packed
    gzip -df game.exe.gz
    [ "$(stat -c %s packed)" -lt "$(stat -c %s game.exe)" ] || fail "the payload is not compressed"
    [ "$(head -c 2 game.exe)" = MZ ] || fail "the payload is no Windows program"
    ! cmp -s game.exe "$pe" || fail "the payload is the installer itself"
    for image in "$pe" game.exe; do
        grep -aqF asInvoker "$image" || fail "$image lacks asInvoker"
        grep -aqF PerMonitorV2 "$image" || fail "$image lacks PerMonitorV2"
        ! grep -aqF requireAdministrator "$image" || fail "$image asks for administrator"
    done
    text=$(x86_64-w64-mingw32-objdump -p "$pe")
    lacks "$text" SDL "the imports of the installer"
    text=$(x86_64-w64-mingw32-objdump -p game.exe)
    holds "$text" "DLL Name:" "the imports of the game"
    for library in libwinpthread libstdc++ libgcc SDL; do
        lacks "$text" "$library" "the imports of the game"
    done
}

verify_linux() {
    local run="$dist/DutyFree2000-$version-linux-x86_64-installer.run"
    local tgz="$dist/DutyFree2000-$version-linux-x86_64-portable.tar.gz"
    local dynamic
    tar -tzf "$tgz" | members LICENSE README.txt dutyfree2000 portable.txt
    chmod +x "$run"
    "$run" --check
    "$run" --extract "$work/run"
    [ -f run/installer/dutyfree2000-setup ] || fail "the bundle lacks the setup program"
    [ -f run/game/dutyfree2000 ] || fail "the bundle lacks the game"
    [ ! -e run/installer/shimmy_backend_x11.so ] || fail "the bundle carries an X11 backend"
    dynamic=$(readelf -d run/installer/dutyfree2000-setup)
    lacks "$dynamic" libX11 "the setup program"
    lacks "$dynamic" libSDL "the setup program"
    holds "$dynamic" libwayland-client "the setup program"
}

# One APK carries both ABIs, so phones and x86_64 hosts such as Waydroid run native code.
verify_android() {
    local apk="$dist/DutyFree2000-$version-android-universal-installer.apk"
    local tools="${ANDROID_HOME:?}/build-tools/35.0.0" listing text symbol entry
    "$tools/zipalign" -c -P 16 4 "$apk"
    "$tools/apksigner" verify --verbose "$apk"
    listing=$(unzip -l "$apk")
    for entry in lib/arm64-v8a/libdfinstaller.so lib/arm64-v8a/libdutyfree2000.so \
        lib/x86_64/libdfinstaller.so lib/x86_64/libdutyfree2000.so; do
        holds "$listing" "$entry" "the APK"
    done
    lacks "$listing" assets/game-template.apk "the APK"
    text=$(unzip -p "$apk" assets/shimmy-game.properties)
    holds "$text" dataDir=edition "the APK properties"
    holds "$text" dataMarkerFile=disc.bin "the APK properties"
    unzip -o -j "$apk" lib/arm64-v8a/libdfinstaller.so lib/arm64-v8a/libdutyfree2000.so
    text=$(readelf -d libdfinstaller.so)
    lacks "$text" libSDL "the extractor library"
    text=$(nm -D libdfinstaller.so)
    holds "$text" nativeExtractMediaSet "the extractor library"
    text=$(nm -DC libdutyfree2000.so)
    for symbol in " T ANativeActivity_onCreate" " T android_boot(" " T standalone_bind(" \
        " T r5900_interpret(" " T dfs::sys::presenter("; do
        holds "$text" "$symbol" "the game library"
    done
}

for platform in "$@"; do
    case $platform in
    windows | linux | android) "verify_$platform" ;;
    *) fail "unknown platform '$platform'" ;;
    esac
    echo "ci/verify-dist.sh: $platform packages passed"
done
