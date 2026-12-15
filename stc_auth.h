// STC-Auth v1 — request authentication and secret-field encryption for the
// local API. Pure logic, no Arduino dependency; glue is in auth.ino, tests in
// tools/test_auth.cpp, protocol reference in docs/PROTOCOL.md and
// tools/stc_client.py.
//
//   pairing key K (32 random bytes, issued once while the pairing window is open)
//   kmac = HMAC(K, "stc-mac-v1")     kenc = HMAC(K, "stc-enc-v1")
//
//   GET /auth/nonce  ->  n=<32 hex>              one-time, 15 s, 4 outstanding
//   Authorization: STC n=<nonce>,m=<64 hex>
//   m = HMAC(kmac, n "\n" METHOD "\n" URI "\n" BODY)
//
//   Secret form fields are sent as hex(ct), ct = 64 bytes = [len][data][0 pad]
//   XOR keystream(kenc, n, field name); covered by m (encrypt-then-MAC).

#ifndef STC_AUTH_H
#define STC_AUTH_H

#include "stc_crypto.h"

namespace stc {

constexpr size_t KEY_LEN = 32;
constexpr size_t NONCE_BYTES = 16;
constexpr size_t NONCE_HEX = 2 * NONCE_BYTES;
constexpr size_t MAC_HEX = 2 * SHA256_LEN;
constexpr size_t SECRET_FIELD_LEN = 64; // bytes of ciphertext
constexpr size_t SECRET_MAX = SECRET_FIELD_LEN - 1;
constexpr uint32_t NONCE_TTL_MS = 15 * 1000;
constexpr size_t NONCE_SLOTS = 4;
constexpr uint32_t LOCK_AFTER_FAILURES = 5;
constexpr uint32_t LOCK_BASE_MS = 30 * 1000;
constexpr uint32_t LOCK_MAX_MS = 15 * 60 * 1000;

typedef void (*RandomFn)(uint8_t *out, size_t n);

enum class AuthResult : uint8_t { OK, UNPAIRED, LOCKED, BAD_HEADER, BAD_NONCE, BAD_MAC };

// signed difference, correct across the 49-day millis() wrap
inline int32_t since(const uint32_t now, const uint32_t then) { return static_cast<int32_t>(now - then); }

struct AuthCore {
  bool paired = false;
  uint8_t kmac[32];
  uint8_t kenc[32];
  RandomFn random = nullptr;

  struct Slot {
    char hex[NONCE_HEX + 1];
    uint32_t issued;
    bool live;
  } slots[NONCE_SLOTS];

  uint32_t failures = 0;
  uint32_t lockedUntil = 0;
  bool locked = false;

  AuthCore() {
    for (auto &s : slots) {
      s.live = false;
      s.hex[0] = '\0';
    }
  }

  void setKey(const uint8_t key[KEY_LEN]) {
    deriveKeys(key, kmac, kenc);
    paired = true;
    failures = 0;
    locked = false;

    for (auto &s : slots) {
      s.live = false;
    }
  }

  void clear() {
    wipe(kmac, sizeof(kmac));
    wipe(kenc, sizeof(kenc));
    paired = false;
  }

  bool isLocked(const uint32_t now) {
    if (locked && since(now, lockedUntil) >= 0) {
      locked = false;
    }

    return locked;
  }

  // Issues a nonce into the oldest slot (overwriting an unused one is fine:
  // it only costs a legitimate client one retry).
  void issueNonce(const uint32_t now, char out[NONCE_HEX + 1]) {
    size_t pick = 0;
    bool found = false;

    for (size_t i = 0; i < NONCE_SLOTS; i++) {
      if (!slots[i].live) {
        pick = i;
        found = true;
        break;
      }
    }

    if (!found) {
      for (size_t i = 1; i < NONCE_SLOTS; i++) {
        if (since(slots[i].issued, slots[pick].issued) < 0) {
          pick = i;
        }
      }
    }

    uint8_t raw[NONCE_BYTES];
    random(raw, sizeof(raw));
    toHex(raw, sizeof(raw), slots[pick].hex);
    slots[pick].issued = now;
    slots[pick].live = true;
    memcpy(out, slots[pick].hex, NONCE_HEX + 1);
  }

  // header: "STC n=<32 hex>,m=<64 hex>"; body need not be NUL-terminated.
  AuthResult verify(const char *header, const char *method, const char *uri, const char *body, size_t bodyLen, const uint32_t now, char nonceOut[NONCE_HEX + 1]) {
    if (!paired) {
      return AuthResult::UNPAIRED;
    }

    if (isLocked(now)) {
      return AuthResult::LOCKED;
    }

    char nonce[NONCE_HEX + 1];
    uint8_t mac[SHA256_LEN];

    if (!parseHeader(header, nonce, mac)) {
      return fail(now, AuthResult::BAD_HEADER);
    }

    Slot *slot = nullptr;

    for (auto &s : slots) {
      if (s.live && memcmp(s.hex, nonce, NONCE_HEX) == 0) {
        slot = &s;
        break;
      }
    }

    if (!slot) {
      return fail(now, AuthResult::BAD_NONCE);
    }

    // one-time: consumed whether or not the MAC turns out to be right
    slot->live = false;

    if (since(now, slot->issued) > static_cast<int32_t>(NONCE_TTL_MS)) {
      return fail(now, AuthResult::BAD_NONCE);
    }

    uint8_t expected[SHA256_LEN];
    Hmac h;
    h.init(kmac, sizeof(kmac));
    h.update(nonce);
    h.update("\n");
    h.update(method);
    h.update("\n");
    h.update(uri);
    h.update("\n");
    h.update(reinterpret_cast<const uint8_t *>(body), bodyLen);
    h.final(expected);

    if (!ctEqual(expected, mac, SHA256_LEN)) {
      return fail(now, AuthResult::BAD_MAC);
    }

    failures = 0;
    memcpy(nonceOut, nonce, NONCE_HEX + 1);
    return AuthResult::OK;
  }

  // Decrypts one secret field into `out` (NUL-terminated). `hexCt` is the raw
  // 128-digit hex value from the form.
  bool decryptField(const char *nonce, const char *label, const char *hexCt, char *out, size_t outSize) {
    uint8_t ct[SECRET_FIELD_LEN];
    uint8_t pt[SECRET_FIELD_LEN];

    if (!fromHex(hexCt, ct, sizeof(ct))) {
      return false;
    }

    ctrCrypt(kenc, nonce, label, ct, pt, sizeof(pt));

    const size_t len = pt[0];
    const bool ok = len <= SECRET_MAX && len < outSize;

    if (ok) {
      memcpy(out, pt + 1, len);
      out[len] = '\0';
    }

    wipe(pt, sizeof(pt));
    return ok;
  }

private:
  AuthResult fail(const uint32_t now, const AuthResult why) {
    failures++;

    if (failures >= LOCK_AFTER_FAILURES) {
      const uint32_t shift = failures - LOCK_AFTER_FAILURES;
      uint32_t wait = shift >= 5 ? LOCK_MAX_MS : LOCK_BASE_MS << shift;

      if (wait > LOCK_MAX_MS) {
        wait = LOCK_MAX_MS;
      }

      locked = true;
      lockedUntil = now + wait;
    }

    return why;
  }

  static bool parseHeader(const char *header, char nonce[NONCE_HEX + 1], uint8_t mac[SHA256_LEN]) {
    if (!header || strncmp(header, "STC n=", 6) != 0) {
      return false;
    }

    const char *n = header + 6;

    if (strlen(n) != NONCE_HEX + 3 + MAC_HEX || n[NONCE_HEX] != ',' || n[NONCE_HEX + 1] != 'm' || n[NONCE_HEX + 2] != '=') {
      return false;
    }

    uint8_t raw[NONCE_BYTES];
    char tmp[NONCE_HEX + 1];
    memcpy(tmp, n, NONCE_HEX);
    tmp[NONCE_HEX] = '\0';

    if (!fromHex(tmp, raw, sizeof(raw))) {
      return false;
    }

    // normalise to lower case so it compares against what we issued
    toHex(raw, sizeof(raw), nonce);
    return fromHex(n + NONCE_HEX + 3, mac, SHA256_LEN);
  }
};

// ---- application/x-www-form-urlencoded --------------------------------------

// Looks `name` up in "a=1&b=2" and writes the percent-decoded value.
// Returns false if absent or if the value does not fit.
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

          if (hi < 0 || lo < 0) {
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
