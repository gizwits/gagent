#!/bin/sh
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH= cd -- "$script_dir/../.." && pwd)
build_dir="$repo_dir/build/ios-provision"
download_dir="$build_dir/downloads"
sdk_commit=78e58f010f8539f800bce063a26d3e4c4ac596b9
protobuf_commit=f25867a208f459d3c5a06935dceb9083b11cd539
sdk_archive=esp-idf-provisioning-ios-$sdk_commit.tar.gz
protobuf_archive=swift-protobuf-$protobuf_commit.tar.gz
temporary=
trap 'if [ -n "$temporary" ]; then rm -rf -- "$temporary"; fi' EXIT

fetch_archive() {
    archive=$1
    url=$2
    temporary=$(mktemp "$download_dir/$archive.XXXXXXXX")
    curl --fail --location --connect-timeout 15 --max-time 60 --retry 2 --output "$temporary" "$url"
    mv -f -- "$temporary" "$download_dir/$archive"
    temporary=
}

verify_archives() {
    (cd "$download_dir" && shasum -a 256 -c "$script_dir/sources.sha256")
}

case "${1:-}" in
    fetch)
        mkdir -p "$download_dir"
        fetch_archive "$sdk_archive" "https://codeload.github.com/espressif/esp-idf-provisioning-ios/tar.gz/$sdk_commit"
        fetch_archive "$protobuf_archive" "https://codeload.github.com/apple/swift-protobuf/tar.gz/$protobuf_commit"
        verify_archives
        ;;
    prepare)
        verify_archives
        temporary=$(mktemp -d "$build_dir/sources.XXXXXXXX")
        mkdir "$temporary/esp-idf-provisioning-ios" "$temporary/swift-protobuf"
        tar -xzf "$download_dir/$sdk_archive" --strip-components 1 -C "$temporary/esp-idf-provisioning-ios"
        tar -xzf "$download_dir/$protobuf_archive" --strip-components 1 -C "$temporary/swift-protobuf"
        patch -s -d "$temporary/esp-idf-provisioning-ios" -p1 <<'PATCH'
--- a/Package.swift
+++ b/Package.swift
@@ -15,7 +15,6 @@
         .package(
             name: "SwiftProtobuf",
-            url: "https://github.com/apple/swift-protobuf.git",
-            "1.20.3" ..< "2.0.0"
+            path: "../swift-protobuf"
         )
     ],
     targets: [
PATCH
        rm -rf -- "$build_dir/sources"
        mv -- "$temporary" "$build_dir/sources"
        temporary=
        ;;
    *)
        printf 'Usage: sh %s fetch|prepare\n' "$0" >&2
        exit 2
        ;;
esac
