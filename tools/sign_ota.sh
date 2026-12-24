#!/bin/bash
# Signing of over-the-air updates (docs/RELEASE.md).
#
#   sign_ota.sh new-key DIRECTORY     creates DIRECTORY/ota_private.pem and writes the
#                                     matching ota_public_key.h into the sketch
#   sign_ota.sh sign KEY.pem IMAGE    writes IMAGE.signed
set -euo pipefail
repo="$(cd "$(dirname "$0")/.." && pwd)"

case "${1:-}" in
  new-key)
    header="${STC_OTA_HEADER:-$repo/ota_public_key.h}"
    dir="$(cd "${2:?directory for the private key}" && pwd)"
    case "$dir/" in "$repo"/*) echo "The private key must not lie inside the repository." >&2; exit 1;; esac
    [ ! -e "$dir/ota_private.pem" ] || { echo "$dir/ota_private.pem exists. Devices in the field need it, so it is not replaced." >&2; exit 1; }
    (umask 077; openssl genrsa -out "$dir/ota_private.pem" 2048 2>/dev/null)
    {
      echo "// Public half of the update signing key. Not a secret. Devices accept only"
      echo "// images signed with the private half: replacing this file strands them."
      echo "static const char OTA_PUBLIC_KEY[] PROGMEM = R\"PEM("
      openssl rsa -in "$dir/ota_private.pem" -pubout 2>/dev/null
      echo ")PEM\";"
    } > "$header"
    echo "Private key: $dir/ota_private.pem  (keep it offline, with a backup)"
    echo "Public key:  $header"
    ;;
  sign)
    key="${2:?private key}"; image="${3:?image}"
    sig="$(mktemp)"; trap 'rm -f "$sig"' EXIT
    openssl dgst -sha256 -sign "$key" -out "$sig" "$image"
    # image | signature | length of the signature, 32 bit little-endian
    { cat "$image" "$sig"; python3 -I -c 'import struct,sys; sys.stdout.buffer.write(struct.pack("<L", int(sys.argv[1])))' "$(stat -c %s "$sig")"; } > "$image.signed"
    echo "$image.signed"
    ;;
  *)
    sed -n '2,7p' "$0" >&2; exit 2
    ;;
esac
