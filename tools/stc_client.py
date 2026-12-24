#!/usr/bin/env python3
"""Reference client for the STC2 protocol (docs/PROTOCOL.md).

Written against the `cryptography` package, so it shares no code with the
firmware (BearSSL) or the app (Dart). Besides being documentation it drives the
end-to-end tests in test_device.py.

  stc_client.py HOST pair                      hold the device button for 3 s first
  stc_client.py HOST call /debug/query
  stc_client.py HOST call /control enabled=true controlValue=294.15
  stc_client.py HOST call /config/mqtt server=mqtt.example.org port=8883 user=u pass=-
                                               "-" asks for the value on the terminal
"""
import argparse, getpass, hashlib, hmac, http.client, json, os, sys, time, urllib.parse

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.hashes import SHA256
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat


class ProtocolError(Exception):
    pass


def hkdf(ikm, salt, info, n):
    return HKDF(algorithm=SHA256(), length=n, salt=salt, info=info).derive(ikm)


def public(private):
    return private.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)


def pair_key(private, peer, pub_app, pub_dev):
    """-> (K, confirm); works for either side."""
    key = hkdf(private.exchange(X25519PublicKey.from_public_bytes(peer)), None, b"stc2-pair" + pub_app + pub_dev, 32)
    return key, hmac.new(key, b"stc2-confirm", hashlib.sha256).digest()


def message_key(key, n, c, info):
    okm = hkdf(key, n + c, info, 44)
    return ChaCha20Poly1305(okm[:32]), okm[32:]


def seal_request(key, slot, n, c, path, form):
    """-> (Authorization header, body)"""
    aead, iv = message_key(key, n, c, b"stc2-req")
    return f"STC2 k={slot},n={n.hex()},c={c.hex()}", aead.encrypt(iv, form, f"POST {path}".encode()).hex()


def open_response(key, n, c, body):
    """-> (status, text)"""
    status, _, sealed = body.partition(":")
    aead, iv = message_key(key, n, c, b"stc2-res")

    try:
        return int(status), aead.decrypt(iv, bytes.fromhex(sealed), status.encode()).decode()
    except (InvalidTag, ValueError) as e:
        raise ProtocolError("the reply is not authentic") from e


def form(fields):
    return urllib.parse.urlencode(fields, quote_via=urllib.parse.quote)


class Client:
    def __init__(self, host, slot=None, key=None):
        self.host, self.slot, self.key = host, slot, key

    def http(self, method, path, body=None, headers=None):
        """One plain HTTP request -> (status, text)"""
        c = http.client.HTTPConnection(self.host, timeout=10)

        try:
            c.request(method, path, body, {"Content-Type": "text/plain", **(headers or {})})
            r = c.getresponse()
            return r.status, r.read().decode()
        finally:
            c.close()

    def pair(self):
        private = X25519PrivateKey.generate()
        pub_app = public(private)
        status, text = self.http("POST", "/pair/begin", form({"pub": pub_app.hex()}))

        if status != 200:
            raise ProtocolError(f"pairing refused: {status} {text}")

        reply = dict(urllib.parse.parse_qsl(text))
        pub_dev = bytes.fromhex(reply["pub"])
        key, confirm = pair_key(private, pub_dev, pub_app, pub_dev)

        if not hmac.compare_digest(confirm, bytes.fromhex(reply["confirm"])):
            raise ProtocolError("pairing: wrong confirmation")

        self.slot, self.key = int(reply["k"]), key

    def nonce(self):
        status, text = self.http("GET", "/auth/nonce")

        if status != 200:
            raise ProtocolError(f"{status} {text}")

        return bytes.fromhex(dict(urllib.parse.parse_qsl(text))["n"])

    def call(self, path, fields=()):
        """One encrypted call -> (status, text)"""
        for _ in range(12):
            n, c = self.nonce(), os.urandom(16)
            header, body = seal_request(self.key, self.slot, n, c, path, form(fields).encode())
            status, text = self.http("POST", path, body, {"Authorization": header})

            if (status, text) != (429, "busy"):  # more than 32 calls within 10 s
                break

            time.sleep(1)

        if status != 200:
            raise ProtocolError(f"{status} {text}")

        return open_response(self.key, n, c, text)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("host")
    ap.add_argument("cmd", choices=["pair", "call"])
    ap.add_argument("path", nargs="?")
    ap.add_argument("fields", nargs="*", help="name=value")
    ap.add_argument("--key-file", default=os.path.expanduser("~/.config/stc/key.json"))
    a = ap.parse_args()

    if a.cmd == "pair":
        client = Client(a.host)
        client.pair()
        os.makedirs(os.path.dirname(os.path.abspath(a.key_file)), exist_ok=True)
        fd = os.open(a.key_file, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)

        with os.fdopen(fd, "w") as f:
            json.dump({"slot": client.slot, "key": client.key.hex()}, f)

        print("paired; key stored in", a.key_file)
        return 0

    with open(a.key_file) as f:
        stored = json.load(f)

    fields = [f.split("=", 1) for f in a.fields]
    fields = [(k, getpass.getpass(f"{k}: ") if v == "-" else v) for k, v in fields]
    status, text = Client(a.host, stored["slot"], bytes.fromhex(stored["key"])).call(a.path, fields)
    print(status, text)
    return 0 if status < 300 else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except ProtocolError as e:
        sys.exit(str(e))
