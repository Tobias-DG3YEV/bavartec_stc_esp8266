// STC2 — pairing and the encrypted, mutually authenticated local API. Pure logic,
// no Arduino dependency: glue in auth.ino, tests in tools/test_auth.cpp, protocol
// reference in docs/PROTOCOL.md, reference client in tools/stc_client.py.
//
//   pairing (only while the button-opened window is open)
//     K = HKDF(X25519(eph_dev, eph_app), info = "stc2-pair" || pub_app || pub_dev)
//
//   every call: GET /auth/nonce -> n; the client adds its own random c
//     Authorization: STC2 k=<slot>,n=<32 hex>,c=<32 hex>
//     request  body = hex(AEAD(key_req, aad = "POST <path>", form))
//     response body = <status> ":" hex(AEAD(key_res, aad = "<status>", text))
//     key_req, key_res = HKDF(K, salt = n || c, info = "stc2-req" / "stc2-res")

#ifndef STC_AUTH_H
#define STC_AUTH_H

#include <stdio.h>

#include "stc_crypto.h"

namespace stc {

constexpr size_t KEY_LEN = 32;
constexpr size_t NONCE_LEN = 16;
constexpr size_t NONCE_HEX = 2 * NONCE_LEN;
constexpr size_t PAIR_SLOTS = 4;

constexpr uint32_t TICK_MS = 100;
constexpr uint32_t NONCE_TTL_TICKS = 100;         // 10 s
constexpr size_t REPLAY_SLOTS = 32;               // accepted calls per TTL
constexpr size_t PEER_SLOTS = 6;                  // client addresses tracked for rate limiting
constexpr uint32_t LOCK_AFTER_FAILURES = 5;
constexpr uint32_t LOCK_BASE_TICKS = 300;         // 30 s, doubling
constexpr uint32_t LOCK_MAX_TICKS = 9000;         // 15 min
constexpr uint32_t FORGET_TICKS = 36000;          // failures older than an hour do not count

typedef void (*RandomFn)(uint8_t *out, size_t n);

enum class AuthResult : uint8_t { OK, UNPAIRED, LOCKED, BAD_HEADER, BAD_NONCE, EXPIRED, BUSY, BAD_TAG };

inline void putBE32(uint8_t *p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v >> 24);
  p[1] = static_cast<uint8_t>(v >> 16);
  p[2] = static_cast<uint8_t>(v >> 8);
  p[3] = static_cast<uint8_t>(v);
}

inline uint32_t getBE32(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

// Device side of the key agreement. `priv` is a fresh random scalar and is erased.
inline bool agree(uint8_t priv[X25519_LEN], const uint8_t appPub[X25519_LEN], uint8_t devPub[X25519_LEN], uint8_t key[KEY_LEN], uint8_t confirm[SHA256_LEN]) {
  uint8_t shared[X25519_LEN];
  x25519Public(priv, devPub);
  const bool ok = x25519(priv, appPub, shared);
  wipe(priv, X25519_LEN);

  if (ok) {
    uint8_t info[9 + 2 * X25519_LEN];
    memcpy(info, "stc2-pair", 9);
    memcpy(info + 9, appPub, X25519_LEN);
    memcpy(info + 9 + X25519_LEN, devPub, X25519_LEN);
    hkdfSha256(nullptr, 0, shared, sizeof(shared), info, sizeof(info), key, KEY_LEN);
    hmacSha256(key, KEY_LEN, "stc2-confirm", 12, confirm);
  }

  wipe(shared, sizeof(shared));
  return ok;
}

// `now` is a 100 ms tick counter since boot that does not wrap in practice (13 years).
struct AuthCore {
  uint8_t keys[PAIR_SLOTS][KEY_LEN];
  uint8_t used = 0; // bit per slot

  void begin(const RandomFn random) {
    random(bootKey, sizeof(bootKey));
    counter = 0;

    for (auto &r : replay) {
      r.live = false;
    }

    for (auto &p : peers) {
      p = Peer();
    }
  }

  bool paired() const { return used != 0; }

  // Nonces are not stored when issued: they carry their issue time and a tag, so
  // asking for many of them cannot push out somebody else's.
  void issueNonce(const uint32_t now, char out[NONCE_HEX + 1]) {
    uint8_t raw[NONCE_LEN];
    putBE32(raw, ++counter);
    putBE32(raw + 4, now);
    nonceTag(raw, raw + 8);
    toHex(raw, sizeof(raw), out);
  }

  // Checks and decrypts a request. `body` holds hex digits; on OK it is replaced
  // by the NUL-terminated plaintext and seal() may be called once for the reply.
  AuthResult open(const char *header, const char *path, char *body, const size_t bodyLen, const uint32_t now, const uint32_t peerAddress, size_t &plainLen) {
    session.live = false;

    if (!paired()) {
      return AuthResult::UNPAIRED;
    }

    if (isLocked(now, peerAddress)) {
      return AuthResult::LOCKED;
    }

    uint8_t salt[2 * NONCE_LEN]; // n || c
    size_t slot;

    if (!parseHeader(header, slot, salt) || !(used & (1 << slot)) || bodyLen % 2 || bodyLen / 2 < AEAD_TAG_LEN) {
      return fail(now, peerAddress, AuthResult::BAD_HEADER);
    }

    uint8_t tag[8];
    nonceTag(salt, tag);

    if (!ctEqual(tag, salt + 8, sizeof(tag))) {
      return fail(now, peerAddress, AuthResult::BAD_NONCE); // not ours, or from before a restart
    }

    const uint32_t id = getBE32(salt);

    if (now - getBE32(salt + 4) > NONCE_TTL_TICKS) {
      return AuthResult::EXPIRED; // slow client, not an attack
    }

    Replay *free = nullptr;

    for (auto &r : replay) {
      if (r.live && now - r.at > NONCE_TTL_TICKS + 1) {
        r.live = false;
      }

      if (r.live && r.id == id) {
        return fail(now, peerAddress, AuthResult::BAD_NONCE);
      }

      if (!r.live) {
        free = &r;
      }
    }

    if (!free) {
      return AuthResult::BUSY;
    }

    uint8_t *data = reinterpret_cast<uint8_t *>(body);
    const size_t n = bodyLen / 2;
    uint8_t key[AEAD_KEY_LEN], iv[AEAD_IV_LEN];
    char aad[64];
    const int aadLen = snprintf(aad, sizeof(aad), "POST %s", path);
    messageKey(slot, salt, "stc2-req", key, iv);

    const bool ok = aadLen > 0 && static_cast<size_t>(aadLen) < sizeof(aad) && fromHexN(body, data, n) &&
                    aeadOpen(key, iv, aad, aadLen, data, n - AEAD_TAG_LEN, data + n - AEAD_TAG_LEN);
    wipe(key, sizeof(key));

    if (!ok) {
      return fail(now, peerAddress, AuthResult::BAD_TAG);
    }

    // one-time from here on; only an authenticated call can fill the table
    free->live = true;
    free->id = id;
    free->at = now;
    forgive(peerAddress);

    plainLen = n - AEAD_TAG_LEN;
    body[plainLen] = '\0';
    messageKey(slot, salt, "stc2-res", session.key, session.iv);
    session.slot = slot;
    session.live = true;
    return AuthResult::OK;
  }

  static constexpr size_t sealedSize(const size_t n) { return 4 + 2 * (n + AEAD_TAG_LEN) + 1; }

  // Encrypts the reply to the request opened last: "<status>:<hex>". Works once per
  // request, because a second message under the same key would break the cipher.
  bool seal(const int status, const char *text, const size_t n, char *out) {
    if (!session.live || status < 100 || status > 999) {
      return false;
    }

    session.live = false;
    snprintf(out, 5, "%03d:", status);

    // encrypt in the upper half of the buffer, then expand to hex front to back
    uint8_t *data = reinterpret_cast<uint8_t *>(out) + 4 + n + AEAD_TAG_LEN + 1;
    memcpy(data, text, n);
    aeadSeal(session.key, session.iv, out, 3, data, n, data + n);
    wipe(session.key, sizeof(session.key));
    toHex(data, n + AEAD_TAG_LEN, out + 4);
    return true;
  }

  size_t sessionSlot() const { return session.slot; }

  bool isLocked(const uint32_t now, const uint32_t address) {
    for (auto &p : peers) {
      if (p.address == address && p.failures >= LOCK_AFTER_FAILURES && static_cast<int32_t>(p.until - now) > 0) {
        return true;
      }
    }

    return false;
  }

  uint32_t lockedTicks(const uint32_t now, const uint32_t address) {
    for (auto &p : peers) {
      if (p.address == address && isLocked(now, address)) {
        return p.until - now;
      }
    }

    return 0;
  }

private:
  struct Replay {
    uint32_t id;
    uint32_t at;
    bool live;
  } replay[REPLAY_SLOTS];

  struct Peer {
    uint32_t address = 0;
    uint32_t failures = 0;
    uint32_t until = 0; // locked until; otherwise time of the last failure
  } peers[PEER_SLOTS];

  struct {
    uint8_t key[AEAD_KEY_LEN];
    uint8_t iv[AEAD_IV_LEN];
    size_t slot = 0;
    bool live = false;
  } session;

  uint8_t bootKey[32];
  uint32_t counter = 0;

  void nonceTag(const uint8_t head[8], uint8_t tag[8]) const {
    uint8_t mac[SHA256_LEN];
    hmacSha256(bootKey, sizeof(bootKey), head, 8, mac);
    memcpy(tag, mac, 8);
  }

  void messageKey(const size_t slot, const uint8_t salt[2 * NONCE_LEN], const char *info, uint8_t key[AEAD_KEY_LEN], uint8_t iv[AEAD_IV_LEN]) const {
    uint8_t okm[AEAD_KEY_LEN + AEAD_IV_LEN];
    hkdfSha256(salt, 2 * NONCE_LEN, keys[slot], KEY_LEN, info, strlen(info), okm, sizeof(okm));
    memcpy(key, okm, AEAD_KEY_LEN);
    memcpy(iv, okm + AEAD_KEY_LEN, AEAD_IV_LEN);
    wipe(okm, sizeof(okm));
  }

  // Failures are counted per client address, so one misbehaving host on the
  // network cannot lock out the owner's phone.
  AuthResult fail(const uint32_t now, const uint32_t address, const AuthResult why) {
    Peer *pick = nullptr;

    for (auto &p : peers) {
      if (p.failures && p.address == address) {
        pick = &p;
        break;
      }
    }

    if (!pick) {
      pick = &peers[0];

      for (auto &p : peers) {
        if (!p.failures) {
          pick = &p;
          break;
        }

        if (static_cast<int32_t>(p.until - pick->until) < 0) {
          pick = &p;
        }
      }

      *pick = Peer();
      pick->address = address;
    }

    if (static_cast<int32_t>(now - pick->until) > static_cast<int32_t>(FORGET_TICKS)) {
      pick->failures = 0;
    }

    pick->failures++;
    pick->until = now;

    if (pick->failures >= LOCK_AFTER_FAILURES) {
      const uint32_t shift = pick->failures - LOCK_AFTER_FAILURES;
      const uint32_t wait = shift >= 5 ? LOCK_MAX_TICKS : LOCK_BASE_TICKS << shift;
      pick->until = now + (wait < LOCK_MAX_TICKS ? wait : LOCK_MAX_TICKS);
      lockouts += pick->failures == LOCK_AFTER_FAILURES;
    }

    return why;
  }

  void forgive(const uint32_t address) {
    for (auto &p : peers) {
      if (p.address == address) {
        p = Peer();
      }
    }
  }

  static bool parseHeader(const char *h, size_t &slot, uint8_t salt[2 * NONCE_LEN]) {
    // "STC2 k=0,n=<32>,c=<32>"
    if (!h || strlen(h) != 8 + 3 + NONCE_HEX + 3 + NONCE_HEX || strncmp(h, "STC2 k=", 7) != 0) {
      return false;
    }

    slot = static_cast<size_t>(h[7] - '0');
    const char *n = h + 8;
    const char *c = n + 3 + NONCE_HEX;

    return slot < PAIR_SLOTS && strncmp(n, ",n=", 3) == 0 && strncmp(c, ",c=", 3) == 0 &&
           fromHexN(n + 3, salt, NONCE_LEN) && fromHexN(c + 3, salt + NONCE_LEN, NONCE_LEN);
  }

public:
  uint32_t lockouts = 0; // total, for the event log
};

// ---- application/x-www-form-urlencoded --------------------------------------

// Looks `name` up in "a=1&b=2" and writes the percent-decoded value.
// Returns false if absent, malformed, containing NUL, or too long for `out`.
inline bool formGet(const char *body, const char *name, char *out, size_t outSize) {
  const size_t nameLen = strlen(name);
  const char *p = body;

  while (*p) {
    const char *end = strchr(p, '&');
    const size_t pairLen = end ? static_cast<size_t>(end - p) : strlen(p);
    const char *eq = static_cast<const char *>(memchr(p, '=', pairLen));

    if (eq && static_cast<size_t>(eq - p) == nameLen && memcmp(p, name, nameLen) == 0) {
      const char *v = eq + 1;
      const char *vEnd = p + pairLen;
      size_t o = 0;

      while (v < vEnd) {
        char c = *v;

        if (c == '+') {
          c = ' ';
        } else if (c == '%') {
          // "%XX" must lie entirely inside this value
          if (vEnd - v < 3) {
            return false;
          }

          const int hi = hexValue(v[1]);
          const int lo = hexValue(v[2]);

          if (hi < 0 || lo < 0 || (hi | lo) == 0) {
            return false;
          }

          c = static_cast<char>(hi << 4 | lo);
          v += 2;
        }

        if (o + 1 >= outSize) {
          return false;
        }

        out[o++] = c;
        v++;
      }

      out[o] = '\0';
      return true;
    }

    if (!end) {
      break;
    }

    p = end + 1;
  }

  return false;
}

} // namespace stc

#endif
