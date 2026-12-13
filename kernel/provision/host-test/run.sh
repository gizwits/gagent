#!/bin/bash
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH= cd -- "$script_dir/../../.." && pwd)
out="$repo_dir/build/provision-host-test"
inputs="$repo_dir/build/ios-provision/sources"
esp_provision="$inputs/esp-idf-provisioning-ios/ESPProvision"
idf_source="${IDF_SOURCE:-$HOME/.espressif/v6.0.1/esp-idf}"
tf_psa="$idf_source/components/mbedtls/mbedtls/tf-psa-crypto"
provision="$repo_dir/kernel/provision"

if [ ! -d "$esp_provision" ]; then
    printf '%s\n' 'Prepare the pinned inputs with tools/ios-provision/sources.sh first.' >&2
    exit 1
fi
python3 "$provision/check_sources.py" --crypto-only "$idf_source"
mkdir -p "$out"

tf_src="$tf_psa/drivers/builtin/src"
patch -s -f -F 0 -o "$out/bignum_core.c" "$tf_src/bignum_core.c" < "$provision/crypto/cooperative.patch"
objects=()
for source in "$provision"/{security,protocol,state,wire}.c "$script_dir/server.c" \
    "$tf_src"/{aes,gcm,block_cipher,sha512,bignum,constant_time,platform_util}.c "$out/bignum_core.c"
do
    object="$out/$(basename "$source" .c).o"
    objects+=("$object")
    clang -O2 -ffunction-sections -fdata-sections -I"$repo_dir/kernel/wifi" -I"$repo_dir/kernel" \
        -I"$provision/crypto" -I"$tf_psa/include" -I"$tf_psa/core" \
        -I"$tf_psa/drivers/builtin/include" -I"$tf_src" '-DTF_PSA_CRYPTO_CONFIG_FILE="config.h"' \
        -include "$provision/crypto/cooperative.h" -c "$source" -o "$object"
done

swiftc=$(xcrun --sdk macosx --find swiftc)
sdk=$(xcrun --sdk macosx --show-sdk-path)
"$swiftc" -sdk "$sdk" -swift-version 5 -j 6 -module-cache-path "$out/modules" \
    -parse-as-library -emit-library -static -emit-module -module-name SwiftProtobuf \
    -emit-module-path "$out/SwiftProtobuf.swiftmodule" -o "$out/libSwiftProtobuf.a" \
    "$inputs/swift-protobuf/Sources/SwiftProtobuf/"*.swift
"$swiftc" -sdk "$sdk" -swift-version 5 -j 6 -module-cache-path "$out/modules" \
    -import-objc-header "$script_dir/server.h" -I "$out" \
    "$esp_provision/Security2/ESPSecurity2.swift" "$esp_provision/Security2/SRP/"*.swift \
    "$esp_provision/Security2/BigInt/"*.swift "$esp_provision/Utility/ESPLogging.swift" \
    "$esp_provision/Crypto/ESPCodeable.swift" "$esp_provision/Proto/"*.swift \
    "$script_dir/main.swift" "${objects[@]}" "$out/libSwiftProtobuf.a" \
    -Xlinker -dead_strip -o "$out/host-test"
"$out/host-test"
