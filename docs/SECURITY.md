# Security and RED assessment — Smart Thermo Control

Scope: this firmware (ESP8266), the Flutter app (`bavartec_stc_flutter`), the MQTT
broker config (`bavartec_vernemq`). Written 2026-12-15 from a source review.

**This is an engineering assessment, not a conformity assessment.** Nothing here
is a statement that the product complies with the Radio Equipment Directive.
That is decided against the harmonised standards by you and, where required, a
notified body. Things I could not verify are marked **(unverified)**.

## 1. Where this stands

The RED Delegated Regulation (EU) 2022/30 (Art. 3(3)(d), (e), (f)) applies since
1 August 2025. The EN 18031-1/-2/-3:2024 standards were cited in the Official
Journal in January 2025 (Implementing Decision (EU) 2025/138) **with
restrictions**. The restricted clauses, as secondary sources describe them, are
default passwords, access control and secure updates. Those are the areas this
product was weakest in. For restricted clauses the presumption of conformity does
not apply; ask your test lab whether the product therefore needs a notified body
(EN 18031-1 for network protection is the relevant part for an internet-connected
device; -2 applies if you treat the MQTT account and usage data as personal data;
-3 concerns financial fraud and does not apply). Read the Decision itself on
EUR-Lex before relying on my summary. **(unverified: current citation status, a
2026 EUR-Lex entry suggests the Regulation is itself being replaced.)**

The Cyber Resilience Act also applies to this product class: manufacturer
vulnerability-reporting duties start 11 September 2026 and the main obligations
(secure-by-default, update support period, SBOM) on 11 December 2027
**(unverified: dates from memory, please check)**.

**The platform is the biggest issue.** The controller uses an **ESP8266**. It has
no secure boot, no flash encryption and no hardware key storage. Software cannot
fix that, see section 4.

## 2. Findings and what was done

| # | Severity | Finding | Status |
|---|---|---|---|
| F1 | critical | Whole HTTP API unauthenticated: anyone on the LAN (or in range of the AP) could change setpoints, read config, reboot, trigger an update, set MQTT/Wi-Fi credentials | **Fixed in code** — STC-Auth v1, `docs/PROTOCOL.md` |
| F2 | critical | Setup AP password identical on every device (`smart-thermo-control`), hard-coded in firmware **and** in the Android app | **Fixed** — AP off by default; `-DSTC_SETUP_AP` requires a per-device password at build time; dead app code removed |
| F3 | critical | AWS admin private key `bavartec_vernemq/.ssh/key-ec2-admin.pem` is committed to git | **Open — you must act**, section 3 |
| F4 | high | Broker topic isolation: only `auth_on_register` is hooked; no ACL visible in this repo | **Open — verify** with `tests/mqtt/acl_isolation`, section 3 |
| F5 | high | Wi-Fi and MQTT passwords sent in cleartext to the device | **Fixed** — encrypted fields |
| F6 | high | Wi-Fi/MQTT passwords stored in plaintext in app `SharedPreferences`; MQTT password written to the log | **Fixed** — Keystore/Keychain, existing installs migrate on first read; log removed |
| F7 | high | Remote crash / reboot loop: `assert()` on attacker-controlled input (`/control` schedule length, calibration string, MQTT topic parsing) | **Fixed** — validation; `/control` is all-or-nothing; tested |
| F8 | high | `urlEncode` did not percent-encode: a password containing `&`/`=`/`%` corrupted the request or injected fields | **Fixed** (app) |
| F9 | medium | MQTT could be configured to a plaintext port; credentials then travel in the clear | **Fixed** — TLS ports only, except for a broker on the LAN (RFC 1918 / `.local`); firmware and app enforce the same rule. Devices already configured for plaintext to an internet host will stop connecting (log line explains) |
| F10 | medium | SmartConfig copied SSID/password with `memcpy` and no terminator: a 32-byte SSID ran into the password field | **Fixed** for ≤ 31 bytes; a 32-byte SSID is truncated (stored layout has no room for the NUL, changing it would invalidate stored config of fielded devices) |
| F11 | medium | `/debug/query` disclosed the Wi-Fi network name; Wi-Fi password echoed on the serial console by the `WIFI` command | **Fixed** |
| F12 | medium | `eichSensor(UNKNOWN)` returned uninitialised stack values | **Fixed** (NaN) |
| F13 | medium | Broker: unlimited message size, cluster listener on `0.0.0.0`, `$SYS` enabled, default Erlang cookie `vmq` | **Partly fixed** in `vernemq.conf`; the cookie needs a secret you set at deploy time |
| F14 | medium | OTA authenticity relies on TLS to `www.bavartec.de` only; the image itself is not signed; `/update` was open to anyone | `/update` now authenticated. **Image signing open** — section 4 |
| F15 | low | App `allowBackup` is already `false`; cleartext traffic still allowed for the LAN device (Android cannot scope it to an address range) | Documented in `network_security_config.xml` |

## 3. Things only you can do

### 3.1 Rotate the EC2 key (F3) — do this first

The private key is in the git history of `bavartec_vernemq` (`d2031bf`, "Initial
commit"). Anyone with a clone of that repository has it, so removing the file
from the working tree achieves nothing. Order matters:

1. Create a new key pair in AWS, install the new public key on the instance,
   **remove the old one from `~/.ssh/authorized_keys`**, then delete the old key
   pair in the AWS console. Check CloudTrail / `last` for use you do not
   recognise.
2. Only then clean the repository:
   ```
   git rm --cached .ssh/key-ec2-admin.pem
   git commit -m "Stop tracking SSH key"
   # optional, rewrites history and breaks every clone:
   #   git filter-repo --path .ssh/key-ec2-admin.pem --invert-paths
   ```
   `.gitignore` already blocks `*.pem` in future. History rewriting is optional
   once the key is dead; I did not do it because it is destructive.
3. Treat anything that key could reach (the broker host, the Let's Encrypt keys in
   `/etc/letsencrypt`, the user database behind `api.mqtt.bavartec.de`) as
   exposed. Rotate the TLS key and the Erlang cookie, and consider a forced
   reset of MQTT passwords.

### 3.2 Check topic isolation (F4)

`vernemq.conf` enables `vmq_webhooks` for `auth_on_register` only. Unless the backend
at `api.mqtt.bavartec.de/auth` returns per-user `publish_acl` / `subscribe_acl`
modifiers (its source is not in these repos, **unverified**), every registered user
can subscribe to `#` and publish `user/<anyone>/device/<mac>/enabled`, i.e. read
every customer's temperatures and switch other people's heating off. Run
`tests/mqtt/acl_isolation USER_A PASS_A USER_B PASS_B` with two test accounts.
If it fails, return ACLs from the auth hook (or enable `vmq_acl`) before
anything else. The device accepts any setting that arrives on its own topic, so
the broker ACL is the only barrier on that path.

### 3.3 Decisions that change the product

* **Rollout.** After the firmware update, every device is *unpaired* and
  the old app no longer works. Each customer must update the app and long-press
  the device button once. Plan the release and the support text for that; there is
  no safe way to keep old apps working (that would re-open F1).
* **Hardware.** See section 4.
* **Wi-Fi provisioning.** See section 5.

## 4. What software cannot fix on the ESP8266

| Requirement area (EN 18031-1 topic) | Gap | What it needs |
|---|---|---|
| Secure storage of security parameters | Pairing key, Wi-Fi and MQTT passwords sit in plain flash; anyone with physical access (UART, desoldering) can read them. There is no key to encrypt them with that is not also in the flash. | Flash encryption with a key in eFuse — **ESP32-C3/-S3/-C6**, not ESP8266 |
| Secure update mechanism | No secure boot: a modified image written by serial or by a compromised OTA server runs. Updates are authenticated by TLS only; no image signature, no rollback protection. | Secure Boot v2 + signed OTA on ESP32. On ESP8266, `Update.installSignature` (signed images) is available in the Arduino core and would be a worthwhile stopgap; I did not add it because I cannot build or flash here **(unverified API details)** |
| Cryptographic key generation | Keys come from the ESP8266 RNG register, whitened with SHA-256. Espressif documents it as a true RNG only while the radio is on; entropy not validated. | ESP32 hardware RNG with documented entropy |
| Secure communication | Application-layer authenticated/encrypted design instead of TLS, because the device cannot hold a per-device certificate. Telemetry other than passwords is readable on the LAN. | TLS 1.2+ on the local API with a per-device key, standard protocol on ESP32 |

The only meaningful path to full conformity for these is an ESP32-family redesign.
Until then the product is better protected than before, and the remaining gaps
should be stated honestly in the technical documentation and risk assessment.

## 5. Residual risks of the new design

* **Pairing key crosses the LAN in cleartext once** (section "Pairing" of
  `PROTOCOL.md`). Needs an attacker already on the LAN, sniffing during the 2-minute
  window after a physical button press. Fix: X25519 key agreement.
* **SmartConfig (ESP-Touch) still broadcasts the Wi-Fi password** over the air during
  setup, obfuscated, not encrypted. This is the largest remaining exposure of
  customer credentials. Fix: provision over a per-device-protected setup AP
  (unique password on a label/QR, which also satisfies the "no universal default
  password" requirement) or BLE on ESP32. That needs a production-line step
  (printing a per-device code), so it is your decision.
* **One key per device.** Pairing a second phone unpairs the first. The device
  holds one key slot.
* **Lockout is global**: someone on the LAN can keep the real app locked out. Nonce
  slots (4) can also be exhausted by a flood. Both are denial of service, not
  loss of control.
* **Non-secret traffic is readable on the LAN**: temperatures, schedule, `macSTA`.
* **MQTT-originated settings** are accepted for the device's own topic; the broker
  ACL (F4) is the barrier.
* **Serial console / physical access** can still set Wi-Fi credentials and sensor.
  Physical access is outside the network-protection scope but not outside the
  product's.
* **Not code:** vulnerability disclosure contact and process, SBOM, security
  support period, default-configuration documentation, user guidance on
  pairing and updates, the technical file and risk assessment.

## 6. Behaviour changes

| Before | Now |
|---|---|
| Any LAN client could call the API | Only a paired app, requests signed |
| Button press (any length) = SmartConfig | Short press = SmartConfig (unchanged), **≥ 3 s = pairing window** |
| Setup AP always on | Off (`-DSTC_SETUP_AP` + per-device password to enable) |
| MQTT to any host/port | TLS only, except broker on the LAN |
| `/control` applied valid fields and ignored bad ones | All or nothing; invalid values → `400` |
| Setpoints accepted any number | −40…60 °C, slope 0.1…10 |

Existing EEPROM layouts remain valid: `config.auth` was appended at the end.

## 7. Verification status

| What | How | Result |
|---|---|---|
| SHA-256 / HMAC / keystream / field format | `tools/test_auth.cpp` against Python `hashlib`/`hmac` vectors | 130 checks pass |
| Protocol state machine: replay, expiry, tamper, method/path binding, lockout, clock wrap | same | pass |
| Real `auth.ino`, `web.ino`, `eeprom.ino` handlers behind a shimmed Arduino core | `tools/test_api.cpp` | 67 checks pass |
| Mutation checks (disable MAC compare, bypass `authorize()`, drop pairing check, allow plaintext MQTT, non-atomic `/control`) | manual | each caught by at least one test |
| Jumper wizard decision logic | `bavartec_stc_flutter/tools/dip_sim.py` | 0 wrong in 20 000 runs with a correct user |
| **Not verified** | Arduino compile for the ESP8266 (no toolchain here), flashing, real radio, the Dart app (no Flutter SDK here: **it has not been compiled or run**), dependency resolution of `crypto` / `flutter_secure_storage` against your pinned old Flutter, `.local`/NSD behaviour, the ESP8266 core's HTTP parsing | needs a build on your machine |

Run the host tests: `bash tools/run_tests.sh`.
