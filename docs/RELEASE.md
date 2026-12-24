# Building and releasing

## Tools

| | |
|---|---|
| ESP8266 Arduino core | 3.1.2, board `esp8266:esp8266:generic:eesz=4M1M` |
| PubSubClient | 2.8.0 |

The sketch folder must be called `bavartec_stc`:

    git clone <this repository> bavartec_stc
    arduino-cli compile -b esp8266:esp8266:generic:eesz=4M1M \
      --build-property compiler.cpp.extra_flags=-DSTC_VERSION=2026-12-24-12-00 bavartec_stc

The core has to be compiled with `ATOMIC_FS_UPDATE`. `bavartec_stc.ino.globals.h` does that
by itself with arduino-cli and Arduino IDE 2.

## Update signing key, once

    bash tools/sign_ota.sh new-key /path/outside/the/repository

This creates `ota_private.pem` there and `ota_public_key.h` in the sketch. Commit the header.
Keep the private key offline with a backup. **Devices accept only images signed with it:** if it
is lost, devices in the field cannot be updated any more; if it leaks, anybody who controls
the update server can replace the firmware. A build without `ota_public_key.h` cannot update
itself and says so in a compiler warning.

## Release

1. `bash tools/run_tests.sh`, then the checks on hardware below.
2. Compile with a new `STC_VERSION`.
3. Data image with the CA certificates: `python3 certs-from-mozilla.py`, write the version to
   `data/VERSION`, then `mkspiffs -c data -p 256 -b 8192 -s 0xFA000 data.bin`.
4. `bash tools/sign_ota.sh sign ota_private.pem <image>` for both images.
5. Upload the `.signed` files. The server gets the installed version in the header
   `x-ESP8266-version` and must answer 304 if it is current. If it always sends the image, the
   device stops after three installations in a day.

Devices in the field with firmware from before 2026 do not check signatures. They
install the signed image as it is and check from then on.

The first update to this version removes all access: every user has to install the
new app and hold the button for 3 s once. Settings and Wi-Fi are kept.

## Checks on hardware

- [ ] first setup with an iPhone and an Android phone, including a wrong Wi-Fi password
- [ ] pairing takes less than 2 s, no restart (`Soft WDT reset` on the serial console)
- [ ] free heap stable over a week with MQTT connected
- [ ] update over the air, firmware and data; refusal of an unsigned image
- [ ] relay releases when the sensor is unplugged
- [ ] output resistance against a decade box for each sensor type in use
- [ ] schedule switches at the right local hour

## Components (for the SBOM)

| Component | Version | License |
|---|---|---|
| ESP8266 Arduino core | 3.1.2 | LGPL-2.1 |
| Espressif NONOS SDK, binary, in the core | 2.2.x, build 190703 | Espressif MIT |
| lwIP, in the core | 2.1.3 | BSD |
| BearSSL, in the core | see core 3.1.2 | MIT |
| PubSubClient | 2.8.0 | MIT |
| ESP8266 new PWM (`pwm.c`) | in this repository | GPL-2.0-or-later |
| Mozilla CA certificates | date of `certs-from-mozilla.py` | MPL-2.0 |
