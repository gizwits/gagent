#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    printf 'Usage: sh %s OUTPUT.app\n' "$0" >&2
    exit 2
fi

source_dir=$(cd "$(dirname "$0")" && pwd)
app=$1
case "$app" in
    *.app) ;;
    *) printf 'Output must end in .app\n' >&2; exit 2 ;;
esac

mkdir -p "$app/Contents/MacOS"
cp "$source_dir/Info.plist" "$app/Contents/Info.plist"
xcrun clang -std=gnu17 -fobjc-arc -O2 -Wall -Wextra -Werror \
    -framework Cocoa -framework CoreBluetooth "$source_dir/main.m" \
    -o "$app/Contents/MacOS/ble-timing"
codesign --force --sign - "$app"
codesign --verify --strict "$app"
