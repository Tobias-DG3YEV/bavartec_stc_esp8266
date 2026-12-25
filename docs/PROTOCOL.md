# STC2: the local API of the controller

HTTP on port 80, reachable over the user's Wi-Fi or, during setup, over the
controller's own access point. Implemented in `stc_crypto.h`, `stc_auth.h`,
`auth.ino` and `web.ino`. `tools/stc_client.py` is the reference client, the app's
client is `lib/secure.dart` and `lib/device.dart`.

STC2 replaces "STC-Auth v1", which was on `master` for a few days in December 2026 and
was never released. v1 sent the pairing key in the clear, encrypted only the
passwords, and a fake device could make the app reuse a keystream.

## What it protects

| | |
|---|---|
| Every call and every reply is encrypted and authenticated, in both directions | yes |
| Replay of a recorded call | refused, one-time nonce |
| A reply is tied to its request | yes, different keys per call and per direction |
| Somebody who records the pairing learns the key | no, X25519 |
| Somebody who *actively* sits between phone and controller during the 2-minute pairing window | **can pair in the user's place**, see `SECURITY.md` |
| Hiding that a call happened, its path and its length | no |

All primitives come from BearSSL, which is part of the ESP8266 Arduino core.

## Plain endpoints

These three are everything an unpaired client can reach.

| | |
|---|---|
| `GET /pair/status` | `v=2&open=<0\|1>&paired=<0\|1>` |
| `POST /pair/begin` | body `pub=<64 hex>`; `200 k=<slot>&pub=<64 hex>&confirm=<64 hex>`, `403` while the window is closed, `400` for an invalid key |
| `GET /auth/nonce` | `n=<32 hex>`, or `403` if nobody is paired |

## Pairing

Holding the button for 3 s opens the window for 2 minutes. If the controller is
not on a Wi-Fi network, it also starts the open access point `STC-Setup-XXYY`
(address 192.168.4.1) for at most 5 minutes. The first successful pairing closes
the window.

    app:    (a, A) = fresh X25519 key pair          -> pub = A
    device: (d, D) = fresh X25519 key pair          <- pub = D, k, confirm
    K       = HKDF-SHA-256(ikm = X25519(a, D) = X25519(d, A), salt = none,
                           info = "stc2-pair" || A || D, 32 bytes)
    confirm = HMAC-SHA-256(K, "stc2-confirm")

Both sides refuse an all-zero X25519 result. The app stores `K` and the slot number
`k` only if `confirm` is right. There are four slots, one per phone; a fifth
pairing replaces the oldest.

## Calls

Every other endpoint is `POST`. One call is two HTTP requests:

    GET /auth/nonce                                     -> n (16 bytes)
    c = 16 random bytes, chosen by the client
    key_req || iv_req = HKDF-SHA-256(K, salt = n || c, info = "stc2-req", 32 + 12 bytes)
    key_res || iv_res = HKDF-SHA-256(K, salt = n || c, info = "stc2-res", 32 + 12 bytes)

    POST <path>
    Content-Type: text/plain
    Authorization: STC2 k=<slot>,n=<32 hex>,c=<32 hex>

    hex(ChaCha20-Poly1305(key_req, iv_req, aad = "POST <path>", plaintext = form))

`form` is `application/x-www-form-urlencoded` (percent-encoded UTF-8). `%00` is
refused. The reply to an authentic call is always HTTP 200 with

    <status>:hex(ChaCha20-Poly1305(key_res, iv_res, aad = "<status>", plaintext = text))

where `<status>` is the real three-digit result. Anything else is an
unauthenticated error; clients must not act on its content beyond these:

| HTTP | text | meaning |
|---|---|---|
| 401 | `unauthorized` | wrong key, expired or used nonce. Retry once with a new nonce; if it persists, pair again |
| 403 | `unpaired` | the device was reset, or all phones were removed |
| 429 | `busy` | more than 32 calls in 10 s. Wait a second |
| 429 | `locked` | too many failures from this address, see `Retry-After` |

A nonce is valid for 10 s and for one successful call. It carries its own issue time and
a tag, so the device keeps no list of issued ones that a flood could exhaust. After 5
failures within an hour an IP address is locked out for 30 s, doubling up to
15 minutes; others are not affected.

## Endpoints

| Path | Form | Reply |
|---|---|---|
| `/debug/query` | | all settings except passwords |
| `/debug/listen` | | live measurement and output |
| `/control` | any of `enabled` (`true`/`false`), `noControlValue`, `controlValue`, `nightValue` (K, 233.15–333.15), `slope` (0.1–10), `weekly`, `nightly` (168 × `0`/`1`, Monday 00:00 first, local time), `tz` (POSIX time zone) | 204, or 400 and nothing changed |
| `/config/input` | `type` = P1, P5, P10, N2, N10, N20, or nothing | measured resistance, next input setting to try, temperature under every sensor type |
| `/config/sensor` | `sensor`, `eich` = `"T1 R1 T2 R2 …"` (K, Ω) or empty | required input setting |
| `/config/wifi` | `ssid` (1–31 bytes), `pass` (0–63 bytes) | 204; the device then connects |
| `/wifi/scan` | | `state=scanning`, then `n=<count>&s0=&r0=&e0=&s1=…` (name, dBm, encrypted) |
| `/wifi/status` | | `state=idle\|connecting\|connected\|notfound\|refused`, `ip` |
| `/config/mqtt` | `server`, `port`, `user`, `pass`; empty form = remove | 204. Ports other than 8883 and 443 only for brokers on the local network |
| `/log` | | event log, latest first: `number,unixtime,event,detail;…` |
| `/pair/forget` | `all=1` for every phone | 204 |
| `/factory-reset`, `/restart`, `/update` | | 204 |

Numbers that are not available are sent as `nan`.

## Remote control

MQTT 3.1.1 over TLS. Topics are `user/<user>/device/<mac>/<setting>` with the
settings of `/control`; the device publishes `sensorTemperature` (K) once per
minute while it is controlling. Who may use which topic is decided by the broker;
`stc-server` allows every account `user/<user>/#` only. The client id is random.
