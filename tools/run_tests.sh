#!/bin/bash
# Host tests for the security-relevant firmware logic. Needs g++ and python3.
set -euo pipefail
cd "$(dirname "$0")/.."
out="$(mktemp -d)"; trap 'rm -rf "$out"' EXIT
python3 tools/gen_vectors.py > tools/vectors.h
g++ -std=c++11 -Wall -Wextra -O1 -o "$out/test_auth" tools/test_auth.cpp
g++ -std=c++11 -Wall -O1 -Itools/shim -Wno-unused-function -Wno-switch -Wno-unused-variable -o "$out/test_api" tools/test_api.cpp -lm
g++ -std=c++17 -O1 -Wno-switch -Wno-unused-function -o "$out/sensor_sweep" tools/sensor_sweep.cpp -lm
echo "== crypto / protocol / policy";  "$out/test_auth"
echo "== firmware handlers (real auth.ino, web.ino, eeprom.ino)"; "$out/test_api"
echo "== sensor sweep builds and runs"; "$out/sensor_sweep" >/dev/null && echo ok
