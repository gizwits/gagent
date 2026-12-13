#!/usr/bin/env bash
set -euo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
platform=linux/arm64
image=docker.io/espressif/idf:v6.0.1@sha256:622e2c779f855334d1ec093eafc3b767e4a70fec2b7bfaa63863a80a782af7b7

usage() {
    cat >&2 <<'EOF'
Usage: ./idf.sh build [--target esp32c3|esp32c2] hello|periodic
       ./idf.sh build i2c [I2C_ADDRESS [I2C_REGISTER]]
       ./idf.sh build [--target esp32c3|esp32c2] cli|cli-diag
       ./idf.sh build [--target esp32c3|esp32c2] concurrent|concurrent-diag
       ./idf.sh build [--target esp32c3|esp32c2] ble|ble-diag
       ./idf.sh build [--target esp32c3|esp32c2] wifi|wifi-diag
       ./idf.sh build [--target esp32c3|esp32c2] wifi-ap|wifi-ap-diag
       ./idf.sh provisioning fetch|prepare
       ./idf.sh build wifi-prov-softap|wifi-prov-ble
       ./idf.sh image|pull|versions
       ./idf.sh exec COMMAND [ARG ...]
       ./idf.sh shell [DOCKER_RUN_OPTION ...]

I2C values are hex bytes, for example: ./idf.sh build i2c 0x76 0xd0
EOF
    exit 2
}

run_options=(
    --rm --platform "$platform" --network none
    --user "$(id -u):$(id -g)"
    --env IDF_CCACHE_ENABLE=0 --env IDF_COMPONENT_MANAGER=0
    --mount "type=bind,source=$project_dir,target=/work" --workdir /work
)

case "${1:-}" in
    image)
        [[ $# == 1 ]] || usage
        printf '%s\n' "$image"
        ;;
    pull)
        [[ $# == 1 ]] || usage
        exec docker pull --platform "$platform" "$image"
        ;;
    provisioning)
        [[ $# == 2 && ( $2 == fetch || $2 == prepare ) ]] || usage
        exec python3 "$project_dir/provisioning/prepare.py" "$2"
        ;;
    versions)
        [[ $# == 1 ]] || usage
        exec docker run "${run_options[@]}" "$image" bash -ec '
            printf "Image: %s\n" "$1"
            printf "Machine: "; uname -m
            printf "ESP-IDF commit: "; git -C "$IDF_PATH" rev-parse HEAD
            idf.py --version
            riscv32-esp-elf-gcc --version | head -1
            cmake --version | head -1
            printf "Ninja "; ninja --version
            python --version
            python -m esptool version
            python - << "PY"
from importlib.metadata import version

for package in ("esp-idf-size", "esp-idf-monitor"):
    print(package, version(package))
PY
        ' _ "$image"
        ;;
    exec)
        shift
        [[ $# -ge 1 ]] || usage
        exec docker run "${run_options[@]}" "$image" "$@"
        ;;
    shell)
        shift
        if [[ -t 0 && -t 1 ]]; then
            run_options+=(-it)
        fi
        exec docker run "${run_options[@]}" "$@" "$image" bash
        ;;
    build)
        shift
        target=esp32c3
        if [[ ${1:-} == --target ]]; then
            target=${2:-}
            [[ $target == esp32c3 || $target == esp32c2 ]] || usage
            shift 2
        fi
        workload=${1:-}
        build_dir=build/$workload
        if [[ $target == esp32c2 ]]; then
            build_dir=build/esp32c2/$workload
        fi
        defaults="sdkconfig.defaults;sdkconfig.$workload"
        cli_board=
        cli_dir=
        source_dir=/work
        case "$workload" in
            hello|periodic)
                [[ $# == 1 ]] || usage
                ;;
            cli|cli-diag|concurrent|concurrent-diag)
                [[ $# == 1 ]] || usage
                if [[ $target == esp32c2 ]]; then
                    cli_board=esp8684-devkitc-02
                else
                    cli_board=esp32-c3-devkitc-02u
                fi
                cli_dir=/gagents-cli
                cli_source=$(cd -- "$project_dir/../../cli" && pwd)
                run_options+=(--mount "type=bind,source=$cli_source,target=$cli_dir,readonly")
                workload=${workload%-diag}
                ;;
            ble|ble-diag)
                [[ $# == 1 ]] || usage
                defaults="sdkconfig.defaults;sdkconfig.ble"
                if [[ $workload == ble-diag ]]; then
                    defaults="$defaults;sdkconfig.ble-diag"
                fi
                workload=ble
                ;;
            wifi|wifi-diag)
                [[ $# == 1 ]] || usage
                defaults="sdkconfig.defaults;sdkconfig.wifi"
                if [[ $workload == wifi-diag ]]; then
                    defaults="$defaults;sdkconfig.wifi-diag"
                fi
                workload=wifi
                ;;
            wifi-ap|wifi-ap-diag)
                [[ $# == 1 ]] || usage
                defaults="sdkconfig.defaults;sdkconfig.wifi-ap"
                if [[ $workload == wifi-ap-diag ]]; then
                    defaults="$defaults;sdkconfig.wifi-diag"
                fi
                workload=wifi-ap
                if [[ $target == esp32c2 ]]; then
                    run_options+=(--env ESPBAUD=115200)
                fi
                ;;
            wifi-prov-softap|wifi-prov-ble)
                [[ $target == esp32c3 && $# == 1 ]] || usage
                if [[ ! -f $project_dir/build/provisioning/project/main/app_main.c ]]; then
                    printf '%s\n' 'Run ./idf.sh provisioning fetch and ./idf.sh provisioning prepare first.' >&2
                    exit 1
                fi
                source_dir=/work/build/provisioning/project
                defaults=/work/sdkconfig.defaults
                defaults="$defaults;/work/provisioning/sdkconfig.defaults;/work/provisioning/sdkconfig.${workload#wifi-prov-}"
                run_options+=(--pull never)
                ;;
            i2c)
                [[ $target == esp32c3 && $# -le 3 ]] || usage
                address=${2-0x48}
                register=${3-}
                hex_byte='^0[xX][[:xdigit:]]{1,2}$'
                [[ $address =~ $hex_byte ]] || usage
                address_value=$((16#${address:2}))
                ((address_value >= 8 && address_value <= 119)) || usage
                printf -v address '0x%02x' "$address_value"
                if [[ $# == 3 ]]; then
                    [[ $register =~ $hex_byte ]] || usage
                    printf -v register '0x%02x' "$((16#${register:2}))"
                fi
                if [[ $address != 0x48 || -n $register ]]; then
                    build_dir="$build_dir-$address${register:+-$register}"
                fi
                overlay=$build_dir/sdkconfig.i2c-address
                mkdir -p "$project_dir/$build_dir"
                {
                    printf 'CONFIG_GAGENTS_I2C_ADDRESS=%s\n' "$address"
                    if [[ -n $register ]]; then
                        printf 'CONFIG_GAGENTS_I2C_READ_REGISTER=y\nCONFIG_GAGENTS_I2C_REGISTER=%s\n' "$register"
                    fi
                } > "$project_dir/$overlay"
                defaults="$defaults;$overlay"
                ;;
            *) usage ;;
        esac
        exec docker run "${run_options[@]}" "$image" bash -ec '
            build_dir=$1
            defaults=$2
            workload=$3
            target=$4
            cli_board=$5
            cli_dir=$6
            source_dir=$7
            cli_options=()
            if [[ $workload == cli || $workload == concurrent ]]; then
                cli_options=(-D "GAGENTS_CLI_BOARD=$cli_board" -D "GAGENTS_CLI_DIR=$cli_dir")
            fi
            # Reapply the tracked defaults even if an earlier build generated sdkconfig.
            rm -f "$build_dir/sdkconfig" "$build_dir/size.json" "$build_dir/partitions.csv"
            idf.py -C "$source_dir" -B "/work/$build_dir" -D "SDKCONFIG=/work/$build_dir/sdkconfig" \
                -D "SDKCONFIG_DEFAULTS=$defaults" -D "GAGENTS_WORKLOAD=$workload" \
                -D "IDF_TARGET=$target" "${cli_options[@]}" reconfigure build
            idf.py -C "$source_dir" -B "/work/$build_dir" size --format json2 --output-file "$build_dir/size.json"
            python "$IDF_PATH/components/partition_table/gen_esp32part.py" --quiet \
                --flash-size 4MB "$build_dir/partition_table/partition-table.bin" "$build_dir/partitions.csv"
        ' _ "$build_dir" "$defaults" "$workload" "$target" "$cli_board" "$cli_dir" "$source_dir"
        ;;
    *) usage ;;
esac
