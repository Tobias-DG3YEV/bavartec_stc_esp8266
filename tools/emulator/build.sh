#!/bin/bash
# Builds the sketch as a Linux program: build.sh OUTPUT_DIR
# Needs g++ and the ESP8266 Arduino core 3.1.2 (STC_CORE, default: where arduino-cli
# and the IDE install it; it is copied, never changed).
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
mkdir -p "$1"; out="$(cd "$1" && pwd)"
core="${STC_CORE:-$HOME/.arduino15/packages/esp8266/hardware/esp8266/3.1.2}"
pubsub="${STC_PUBSUBCLIENT:-$HOME/Arduino/libraries/PubSubClient}"
jobs="$(nproc)"

if [ ! -d "$out/core" ]; then
  mkdir -p "$out/core/tools"
  cp -r "$core"/{bootloaders,cores,libraries,tests} "$out/core/"
  cp -r "$core/tools/sdk" "$out/core/tools/"
  # glibc 2.38 and later declare these themselves
  sed -i -E '/(strlcpy|strlcat)\(/d' "$out/core/tests/host/common/mock.h"
  make -C "$out/core/tools/sdk/ssl" -j"$jobs" native > "$out/bearssl.log" 2>&1
fi

rm -rf "$out/bavartec_stc"; mkdir -p "$out/bavartec_stc"
cp "$repo"/*.ino "$repo"/*.h "$repo/tools/emulator/emulator.ino" "$out/bavartec_stc/"
rm "$out/bavartec_stc/bavartec_stc.ino.globals.h"
[ -z "${STC_OTA_HEADER:-}" ] || cp "$STC_OTA_HEADER" "$out/bavartec_stc/ota_public_key.h"

# What the Arduino builder does: one translation unit, main file first, with
# prototypes of all functions in front.
python3 -I "$repo/tools/emulator/concat.py" "$out/bavartec_stc"

make -C "$out/core/tests/host" -j"$jobs" FORCE32=0 ULIBDIRS="$pubsub:$out/core/libraries/ESP8266httpUpdate" \
  USERCFLAGS="-DATOMIC_FS_UPDATE ${STC_FLAGS:-}" USERLDFLAGS="-Wl,--allow-multiple-definition" \
  "$out/bavartec_stc/bavartec_stc" > "$out/build.log" 2>&1 || { grep -E "error|Error|undefined" "$out/build.log" | head -40; exit 1; }
cp "$out/core/tests/host/bin/$out/bavartec_stc/bavartec_stc" "$out/stc"
echo "$out/stc"
