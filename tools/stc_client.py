#!/usr/bin/env python3
"""Reference client for STC-Auth v1 (see ../docs/PROTOCOL.md).

Independent of the firmware implementation: tools/gen_vectors.py uses it to
produce the test vectors the C++ code is checked against, and the Dart client
in the app is a port of these few functions.

Usage against a real device:
  stc_client.py HOST pair  [--key-file F]     (long-press the device button first)
  stc_client.py HOST get   /debug/query
  stc_client.py HOST post  /control enabled=true
  stc_client.py HOST post  /config/mqtt server=mqtt.example.org port=8883 user=u --secret pass=hunter2
"""
import argparse, hashlib, hmac, os, struct, sys, urllib.parse, urllib.request

FIELD_LEN = 64  # bytes of ciphertext for a secret field


def derive(key: bytes):
    return (hmac.new(key, b"stc-mac-v1", hashlib.sha256).digest(),
            hmac.new(key, b"stc-enc-v1", hashlib.sha256).digest())


def sign(kmac: bytes, nonce: str, method: str, uri: str, body: bytes) -> str:
    msg = f"{nonce}\n{method}\n{uri}\n".encode() + body
    return hmac.new(kmac, msg, hashlib.sha256).hexdigest()


def keystream(kenc: bytes, nonce: str, label: str, n: int) -> bytes:
    out = b""
    for i in range((n + 31) // 32):
        out += hmac.new(kenc, nonce.encode() + label.encode() + struct.pack(">I", i), hashlib.sha256).digest()
    return out[:n]


def encrypt_field(kenc: bytes, nonce: str, label: str, secret: bytes) -> str:
    if len(secret) > FIELD_LEN - 1:
        raise ValueError("secret too long")
    pt = bytes([len(secret)]) + secret + bytes(FIELD_LEN - 1 - len(secret))
    ks = keystream(kenc, nonce, label, FIELD_LEN)
    return bytes(a ^ b for a, b in zip(pt, ks)).hex()


def authorization(kmac: bytes, nonce: str, method: str, uri: str, body: bytes) -> str:
    return f"STC n={nonce},m={sign(kmac, nonce, method, uri, body)}"


# ---------------------------------------------------------------- real device

def _http(host, method, path, body=b"", headers=None):
    req = urllib.request.Request(f"http://{host}{path}", data=body if method == "POST" else None,
                                 method=method, headers=headers or {})
    with urllib.request.urlopen(req, timeout=10) as r:
        return r.status, r.read().decode()


def call(host, key, method, path, fields, secrets):
    kmac, kenc = derive(key)
    _, text = _http(host, "GET", "/auth/nonce")
    nonce = urllib.parse.parse_qs(text)["n"][0]
    pairs = list(fields.items()) + [(k, "e" + encrypt_field(kenc, nonce, k, v.encode())) for k, v in secrets.items()]
    body = urllib.parse.urlencode(pairs, quote_via=urllib.parse.quote).encode() if method == "POST" else b""
    hdr = {"Authorization": authorization(kmac, nonce, method, path, body), "Content-Type": "text/plain"}
    return _http(host, method, path, body, hdr)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host")
    ap.add_argument("cmd", choices=["pair", "get", "post"])
    ap.add_argument("path", nargs="?")
    ap.add_argument("fields", nargs="*", help="name=value")
    ap.add_argument("--secret", action="append", default=[], help="name=value, sent encrypted")
    ap.add_argument("--key-file", default=os.path.expanduser("~/.config/stc/key"))
    a = ap.parse_args()

    if a.cmd == "pair":
        _, text = _http(a.host, "POST", "/pair/begin")
        key = bytes.fromhex(urllib.parse.parse_qs(text)["key"][0])
        os.makedirs(os.path.dirname(a.key_file), exist_ok=True)
        fd = os.open(a.key_file, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(fd, "wb") as f:
            f.write(key.hex().encode())
        print("paired; key stored in", a.key_file)
        return

    key = bytes.fromhex(open(a.key_file).read().strip())
    kv = lambda items: dict(i.split("=", 1) for i in items)
    status, text = call(a.host, key, "GET" if a.cmd == "get" else "POST", a.path, kv(a.fields), kv(a.secret))
    print(status, text)


if __name__ == "__main__":
    main()
