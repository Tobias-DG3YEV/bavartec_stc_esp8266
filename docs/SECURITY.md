# Security and RED assessment of the Smart Thermo Control

Scope: this firmware (ESP8266), the app (`bavartec_stc_flutter`) and the MQTT server for remote
control (`stc-server`). State: December 2026.

**This is an engineering assessment and not a declaration of conformity.** Whether the
product may carry the CE mark is decided by the manufacturer (or whoever places it
on the market under their own name) on the basis of the complete technical file.
Points marked *(open)* are not solved, and points marked *(lab)* cannot be judged from
the source code.

## 1. Which rules apply

| Rule | Applies here? |
|---|---|
| RED 2014/53/EU Art. 3(1)(a) safety, 3(1)(b) EMC, 3(2) radio spectrum | yes *(lab)*. Relay and mains wiring, emissions and the 2.4 GHz radio need test reports. The ESP8266 module's own report does not cover the finished device |
| Delegated Regulation (EU) 2022/30, RED Art. 3(3)(d) network protection | yes, the device is connected to the internet. EN 18031-1 |
| the same, Art. 3(3)(e) personal data | yes: account name, network name, presence patterns in the schedule. EN 18031-2 |
| the same, Art. 3(3)(f) fraud | no, no money or monetary value is transferred. EN 18031-3 not needed |
| Cyber Resilience Act (EU) 2024/2847 | yes. **The reporting duty for actively exploited vulnerabilities and severe incidents (Art. 14) has applied since 11 September 2026**, also to products sold earlier. Everything else from 11 December 2027 |

2022/30 applies to devices placed on the market from 1 August 2025. Regulation (EU)
2026/339 repeals it on 11 December 2027, when the CRA takes over.

EN 18031-1 and -2 are harmonised by Implementing Decision (EU) 2025/138 with
restrictions. The two that matter are: the sections "rationale" and "guidance" give no
presumption of conformity, and there is no presumption if the user may choose not to set
or use a password. This product has no passwords for access. It uses key pairing
that cannot be skipped. As I read it, the second restriction is therefore not
triggered and the manufacturer's own assessment (module A) may be possible. Let the
test lab confirm this before you rely on it. The restriction about secure updates
is in EN 18031-**3** and does not concern this product. (An earlier version of this
document said the opposite. That was wrong.)

Sources: [2025/138, official text](https://www.boe.es/doue/2025/138/L00001-00004.pdf) ·
[2026/339](https://eur-lex.europa.eu/eli/reg_del/2026/339/oj/eng) ·
[TÜV Rheinland on 2026/339](https://www.tuv.com/regulations-and-standards/en/eu-commission-delegated-regulation-eu-2026-339-of-february-16-2026-repealing-delegated-regulation-eu-2022-30.html) ·
[Commission on CRA reporting](https://digital-strategy.ec.europa.eu/en/policies/cra-reporting) ·
[EN 18031-1](https://www.nek.no/wp-content/uploads/2025/02/nek-en-18031-1_2024_en_001.pdf) ·
[EN 18031-2](https://www.nek.no/wp-content/uploads/2025/02/nek-en-18031-2_2024_en_001.pdf)

## 2. EN 18031-1 and -2, requirement by requirement

In my own words. The standard also demands a written justification for every
decision; this table is a starting point for it.

| Requirement | How it is met | State |
|---|---|---|
| ACM access control | Everything except three pairing endpoints needs a paired key (`web.ino`, `onSecure`) | done |
| AUM authentication | 256-bit key per phone, created at the button. No default password, none to choose. Can be replaced and revoked. Brute force: 5 attempts, then lockout per address | done |
| SUM secure updates | Images are signed (RSA-2048, SHA-256), checked before installation, fetched over TLS, installed automatically. Without a signing key the firmware is built with updates off | done in code; **you must create the key**, `RELEASE.md` |
| SSM secure storage | Keys and passwords are in plain flash, because the ESP8266 cannot encrypt it. They can be read only by opening the device. The standard allows this where the environment restricts physical access, which is plausible for a box in a boiler room, but has to be argued | *(open)* justification; or ESP32 with flash encryption |
| SCM secure communication | Local: ChaCha20-Poly1305 with one-time keys, both directions. Broker and updates: TLS 1.2 with certificate check. MQTT without TLS only to brokers on the local network | done |
| RLM resilience | Malformed input is refused and never ends the program; watchdog; the original sensor is reconnected on failure. A flood of requests on the local network can still make the box unreachable | done, see residual risks |
| NMM, TCM network monitoring, traffic control | Only for network equipment | not applicable |
| CCK keys | 256-bit keys, X25519 (128-bit security), nothing preinstalled or shared. The random numbers come from the hardware generator while the radio runs, conditioned with SHA-256 | done; Espressif publishes no entropy assessment for the ESP8266 *(lab)* |
| GEC-1 known vulnerabilities | Component list in `RELEASE.md`. **The Wi-Fi library of the ESP8266 is a closed binary from 2019**, so the 802.11 fragmentation flaws of 2021 (CVE-2020-24586 to -24588) are probably not fixed in it. They end below the encryption of STC2 and TLS | *(open)* assess and document |
| GEC-2, -4 interfaces and services | Section 3 | done |
| GEC-3 optional services | MQTT is off until an account is entered | done |
| GEC-5 external interfaces | Serial console: refuses commands once a phone is paired. The boot loader on the same pins cannot be closed on an ESP8266 | same argument as SSM |
| GEC-6 input validation | Every value is range-checked, `/control` is all or nothing, stored settings are checked at start | done, tested |
| GEC-7 (Part 2) sensors | Measures the outdoor sensor only. No microphone, camera or location. The Wi-Fi scan runs only when the app asks for it | done |
| CRY cryptography | X25519, HKDF, HMAC and SHA-256, ChaCha20-Poly1305, TLS 1.2, RSA-2048, all from BearSSL | done |
| LGM (Part 2) event log | The last 32 security events with time, kept over restarts, shown in the app | done |
| DLM (Part 2) deletion | Factory reset by button (10 s) or app erases everything the user entered. The app deletes the account on the default server, `stc-server remove` one on a server of your own | done |
| UNM (Part 2) user notification | The app points out new events in the log | done; notices about changed privacy terms are yours |

## 3. Interfaces (GEC-4)

| Interface | When | Protection |
|---|---|---|
| TCP 80, `GET /pair/status`, `GET /auth/nonce` | always | none, no confidential content |
| TCP 80, `POST /pair/begin` | 2 minutes after holding the button for 3 s | the button |
| TCP 80, everything else | always | STC2 |
| UDP 5353, mDNS name `smart-thermo-control` | on the Wi-Fi | none |
| Open access point `STC-Setup-XXYY` | after the button, at most 5 minutes, only if there is no Wi-Fi connection | the button; content protected by STC2 |
| Out: TLS to the MQTT broker | if configured | TLS 1.2, certificate check, password |
| Out: HTTPS to `www.bavartec.de` | at start, then weekly | TLS 1.2, certificate check, signature |
| Out: NTP to `pool.ntp.org`, `time.nist.gov` | on the Wi-Fi | none, see residual risks |
| Serial console 115200 baud, inside the housing | always | read-only once paired |

## 4. What only you can do

1. **Retire the former server on AWS.** `bavartec_vernemq/.ssh/key-ec2-admin.pem` is in the git
   history of a public repository. Deleting the file there changes nothing, because copies exist.
   Delete the instance, its disks and the key pair, and all DNS entries that lead to it. If it is
   still needed, treat everything on it as exposed: TLS key, Erlang cookie, user database.
2. **Install `stc-server` on `mqtt.cartain.de`**, the default server of the app, and switch
   registration on. Until then remote control works only with a server of your own.
3. **Keep that server up to date** (`unattended-upgrades`), and run `stc-server check` now and then.
4. **Create the update signing key** and keep it offline (`RELEASE.md`).
5. **Set up vulnerability handling**: a contact address, someone who can report to the authorities
   within 24 hours (CRA Art. 14), a stated support period.
6. **Privacy**: a privacy notice that covers the accounts and the log of the MQTT server.
7. **Technical file**: risk assessment, justifications for section 2, manual, test reports for
   Art. 3(1) and 3(2), EU declaration of conformity.

If you only resell the device, the manufacturer has to do most of this. If you sell it
with your own firmware, you are probably the manufacturer in the sense of both laws. Ask
your lab or a lawyer.

## 5. Residual risks

* **Active attacker during pairing.** The access point is open and the key exchange is not
  authenticated. Somebody within radio range who acts in exactly those 2 minutes can pretend
  to be the box, or pair with it first. Recorded traffic is useless to them. The app shows the
  number of paired phones and the log, so that an extra pairing is visible. A code printed on
  each device would close this gap, but needs a production step.
* **Physical access** gives everything: the button pairs, the flash can be read. Factory-reset
  the box before you pass it on.
* **NTP is not authenticated.** A wrong time shifts the schedule and could make an
  expired certificate acceptable.
* **Flooding** the box from the local network makes it unreachable. Heating control goes on.
* **An older signed image** is accepted as an update (no rollback protection), but only from
  the update server.
* **Nobody is asked before an update.** It restarts the box, for a few seconds the original
  sensor is connected.

## 6. Findings of the review

| | Finding | State |
|---|---|---|
| critical | HTTP API without any authentication | fixed, STC2 |
| critical | Same access point password on every device | fixed, access point only on request, no password |
| critical | EC2 private key in a public repository | **open, section 4** |
| critical | SmartConfig broadcast the Wi-Fi password to everybody in range | fixed, removed |
| high | Update images were not signed | fixed |
| high | Broker without visible topic ACL | fixed, `stc-server` keeps accounts apart |
| high | The login for the former server went to whoever holds its name | fixed, dropped at the upgrade |
| medium | A server that hangs up after the login was called again without a pause | fixed |
| medium | The MQTT client id was the MAC address. Who knew it could push the box off a shared server | fixed, random |
| high | Schedule ran in UTC with the week starting on Sunday, the app shows Monday and local time | fixed |
| high | Schedule never ran on devices without MQTT, because the clock was not set | fixed |
| high | Remote crash by a bad schedule, calibration text or MQTT topic | fixed |
| high | Stack overflow in the reply of `/config/input` with an extreme reading | fixed |
| medium | Missing sensor was not noticed, the limit was unreachable | fixed |
| medium | Impossible sensor value (NaN) was treated as good and drove the output | fixed |
| medium | Settings read behind the array while the clock was not set | fixed |
| medium | After a failed update the next attempt came only a week later | fixed |
| medium | MQTT buffer too small for a long user name, retained messages fetched every minute | fixed |
| medium | A long button press was lost while a server did not answer | fixed |
| medium | Wi-Fi password in the serial log, in app storage and in `/debug/query` | fixed |
| low | Erlang cookie `vmq`, cluster port open, `$SYS` readable | gone with the former server |

## 7. How it was checked

`bash tools/run_tests.sh` runs the unmodified sketch as a Linux program and talks to it
over real sockets with an independent client: 29 scenarios including first setup, upgrade from the
2019 settings, replay, tampering, lockout, absurd sensor readings, dead and rude brokers and
both ways of factory reset. The primitives are checked against the vectors of RFC 7748,
5869 and 8439. The firmware compiles with ESP8266 core 3.1.2.

**Not checked: anything on real hardware.** That includes the radio, switching between access
point and Wi-Fi, memory use over days, the duration of a pairing, and an update over
the air.
