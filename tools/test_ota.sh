#!/bin/bash
# Signs an image with sign_ota.sh and lets the firmware's own verifier judge it.
set -euo pipefail
cd "$(dirname "$0")/.."
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
mkdir "$work/key" "$work/other" "$work/run"
STC_OTA_HEADER="$work/ota_public_key.h" bash tools/sign_ota.sh new-key "$work/key" > /dev/null
STC_OTA_HEADER="$work/other.h" bash tools/sign_ota.sh new-key "$work/other" > /dev/null

# a second build tree next to the plain one, sharing its compiled core
mkdir -p "$1/signed"; [ -e "$1/signed/core" ] || ln -s ../plain/core "$1/signed/core"
STC_OTA_HEADER="$work/ota_public_key.h" bash tools/emulator/build.sh "$1/signed" > /dev/null

head -c 300000 /dev/urandom > "$work/image"
verdict() { (cd "$work/run" && STC_EMU_VERIFY="$1" "$OLDPWD_/stc" -S 0 -L 0 2>/dev/null < /dev/null | grep -o "signature: [a-z]*"); }
OLDPWD_="$(cd "$1/signed" && pwd)"
expect() { got="$(verdict "$2")" || true; if [ "$got" = "signature: $3" ]; then echo "ok   $1"; else echo "FAIL $1: $got"; exit 1; fi; }

bash tools/sign_ota.sh sign "$work/key/ota_private.pem" "$work/image" > /dev/null
expect "signed image is accepted" "$work/image.signed" good
expect "unsigned image is refused" "$work/image" bad
python3 -I - "$work/image.signed" "$work/changed" <<'P'
import sys
d = bytearray(open(sys.argv[1], "rb").read()); d[1234] ^= 1; open(sys.argv[2], "wb").write(d)
P
expect "changed image is refused" "$work/changed" bad
bash tools/sign_ota.sh sign "$work/other/ota_private.pem" "$work/image" > /dev/null
expect "image signed with another key is refused" "$work/image.signed" bad
