#!/bin/bash
# All host tests. Needs g++, python3 with the "cryptography" package, openssl, and the
# ESP8266 Arduino core and PubSubClient (see tools/emulator/build.sh for where it looks).
#
#   run_tests.sh [BUILD_DIR]     a kept BUILD_DIR makes the next run much faster
set -euo pipefail
cd "$(dirname "$0")/.."
export PYTHONDONTWRITEBYTECODE=1

if [ $# -gt 0 ]; then mkdir -p "$1"; out="$(cd "$1" && pwd)"; else out="$(mktemp -d)"; trap 'rm -rf "$out"' EXIT; fi

echo "== emulator (real sketch, real sockets)"
bash tools/emulator/build.sh "$out/plain"
ssl="$out/plain/core/tools/sdk/ssl/bearssl"

g++ -std=c++17 -Wall -Wextra -O1 -fsanitize=address,undefined -I"$ssl/inc" -o "$out/test_auth" tools/test_auth.cpp "$ssl/build/libbearssl.a" &
g++ -std=c++17 -O1 -Wno-switch -Wno-unused-function -o "$out/sensor_sweep" tools/sensor_sweep.cpp -lm &
wait -n; wait -n

echo "== primitives (RFC vectors), protocol, policy"; "$out/test_auth"
echo "== sensor sweep"; "$out/sensor_sweep" > /dev/null && echo ok
echo "== device, end to end"; python3 tools/test_device.py "$out/plain/stc"
echo "== signed updates"; bash tools/test_ota.sh "$out"
