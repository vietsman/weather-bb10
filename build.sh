#!/bin/sh
# Build libweatherlib.so.1 with the BlackBerry 10 Native SDK 10.3.1 in Docker.
#
# Usage: ./build.sh [output-path]
# Default output: replacement/libweatherlib.so.1
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=${1:-"$ROOT/replacement/libweatherlib.so.1"}
OUT_DIR=$(CDPATH= cd -- "$(dirname -- "$OUT")" 2>/dev/null && pwd || { mkdir -p "$(dirname -- "$OUT")" && CDPATH= cd -- "$(dirname -- "$OUT")" && pwd; })
OUT_NAME=$(basename -- "$OUT")

command -v docker >/dev/null 2>&1 || { echo "error: docker is required" >&2; exit 1; }

docker run --rm \
    -v "$ROOT:/src" \
    -v "$OUT_DIR:/out" \
    -w /src \
    yamsergey/bb10-ndk:0.6 \
    bash -c "
        source /root/bbndk/bbndk-env_10_3_1_995.sh >/dev/null
        set -eu
        cd replacement
        qcc -Vgcc_ntoarmv7le -std=gnu99 -shared -fPIC \
            -Wl,-soname,libweatherlib.so.1 -o '/out/$OUT_NAME' \
            weatherlib.c -lcurl -llocation_manager
    "

echo "Built $OUT"
