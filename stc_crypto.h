// Self-contained SHA-256 / HMAC-SHA-256 and the small helpers built on them.
//
// Header-only, no Arduino dependency, so the same code runs on the ESP8266 and
// in the host tests (tools/test_auth.cpp). Verified against NIST / RFC 4231
// vectors in that test. Not constant-time with respect to the *message* (no
// need: the only secret is the HMAC key, and SHA-256's compression function
// has no secret-dependent branches or table lookups).

#ifndef STC_CRYPTO_H
#define STC_CRYPTO_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace stc {

constexpr size_t SHA256_LEN = 32;

struct Sha256 {
  uint32_t h[8];
  uint8_t buf[64];
  uint64_t bytes;

  void init() {
    static const uint32_t iv[8] = {
      0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
    };
    memcpy(h, iv, sizeof(h));
    bytes = 0;
  }

  void update(const uint8_t *data, size_t n) {
    size_t fill = bytes % 64;
    bytes += n;

    if (fill) {
      const size_t take = 64 - fill < n ? 64 - fill : n;
      memcpy(buf + fill, data, take);
      data += take;
      n -= take;
      fill += take;

      if (fill < 64) {
        return;
      }

      block(buf);
    }

    while (n >= 64) {
      block(data);
      data += 64;
      n -= 64;
    }

    memcpy(buf, data, n);
  }

  void update(const char *s) { update(reinterpret_cast<const uint8_t *>(s), strlen(s)); }

  void final(uint8_t out[SHA256_LEN]) {
    const uint64_t bits = bytes * 8;
    size_t fill = bytes % 64;

    buf[fill++] = 0x80;

    if (fill > 56) {
      memset(buf + fill, 0, 64 - fill);
      block(buf);
      fill = 0;
    }

    memset(buf + fill, 0, 56 - fill);

    for (int i = 0; i < 8; i++) {
      buf[56 + i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
    }

    block(buf);

    for (int i = 0; i < 8; i++) {
      out[4 * i + 0] = static_cast<uint8_t>(h[i] >> 24);
      out[4 * i + 1] = static_cast<uint8_t>(h[i] >> 16);
      out[4 * i + 2] = static_cast<uint8_t>(h[i] >> 8);
      out[4 * i + 3] = static_cast<uint8_t>(h[i]);
    }
  }

private:
  static uint32_t ror(const uint32_t x, const int n) { return (x >> n) | (x << (32 - n)); }

  void block(const uint8_t *p) {
    static const uint32_t k[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };

    uint32_t w[64];

    for (int i = 0; i < 16; i++) {
      w[i] = static_cast<uint32_t>(p[4 * i]) << 24 | static_cast<uint32_t>(p[4 * i + 1]) << 16 |
             static_cast<uint32_t>(p[4 * i + 2]) << 8 | static_cast<uint32_t>(p[4 * i + 3]);
    }

    for (int i = 16; i < 64; i++) {
      const uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];

    for (int i = 0; i < 64; i++) {
      const uint32_t s1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
      const uint32_t ch = (e & f) ^ (~e & g);
      const uint32_t t1 = hh + s1 + ch + k[i] + w[i];
      const uint32_t s0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2 = s0 + maj;

      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }

    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
};

struct Hmac {
  Sha256 inner;
  uint8_t opad[64];

  void init(const uint8_t *key, size_t keyLen) {
    uint8_t k[64];
    memset(k, 0, sizeof(k));

    if (keyLen > 64) {
      Sha256 s;
      s.init();
      s.update(key, keyLen);
      s.final(k);
    } else {
      memcpy(k, key, keyLen);
    }

    uint8_t ipad[64];

    for (int i = 0; i < 64; i++) {
      ipad[i] = k[i] ^ 0x36;
      opad[i] = k[i] ^ 0x5c;
    }

    inner.init();
    inner.update(ipad, 64);
  }

  void update(const uint8_t *data, size_t n) { inner.update(data, n); }
  void update(const char *s) { inner.update(s); }

  void final(uint8_t out[SHA256_LEN]) {
    uint8_t ih[SHA256_LEN];
    inner.final(ih);

    Sha256 outer;
    outer.init();
    outer.update(opad, 64);
    outer.update(ih, SHA256_LEN);
    outer.final(out);
  }
};

// Comparison whose run time does not depend on where the inputs differ.
inline bool ctEqual(const uint8_t *a, const uint8_t *b, size_t n) {
  uint8_t diff = 0;

  for (size_t i = 0; i < n; i++) {
    diff |= a[i] ^ b[i];
  }

  return diff == 0;
}

inline void wipe(void *p, size_t n) {
  volatile uint8_t *v = static_cast<volatile uint8_t *>(p);

  while (n--) {
    *v++ = 0;
  }
}

constexpr size_t HEX_NIBBLES = 2;

inline void toHex(const uint8_t *in, size_t n, char *out) {
  static const char digits[] = "0123456789abcdef";

  for (size_t i = 0; i < n; i++) {
    out[2 * i] = digits[in[i] >> 4];
    out[2 * i + 1] = digits[in[i] & 15];
  }

  out[2 * n] = '\0';
}

inline int hexValue(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Decodes exactly `n` bytes from 2n hex digits; the string must end there.
inline bool fromHex(const char *in, uint8_t *out, size_t n) {
  for (size_t i = 0; i < n; i++) {
    const int hi = hexValue(in[2 * i]);

    if (hi < 0) return false;

    const int lo = hexValue(in[2 * i + 1]);

    if (lo < 0) return false;

    out[i] = static_cast<uint8_t>(hi << 4 | lo);
  }

  return in[2 * n] == '\0';
}

// Key separation: one random pairing key K, two independent sub-keys.
inline void deriveKeys(const uint8_t key[32], uint8_t kmac[32], uint8_t kenc[32]) {
  Hmac a;
  a.init(key, 32);
  a.update("stc-mac-v1");
  a.final(kmac);

  Hmac b;
  b.init(key, 32);
  b.update("stc-enc-v1");
  b.final(kenc);
}

// Stream cipher: keystream block i = HMAC(kenc, nonce || label || be32(i)).
// Safe because `nonce` is unique per request (one-time, device-issued) and the
// ciphertext is covered by the request MAC (encrypt-then-MAC).
inline void ctrCrypt(const uint8_t kenc[32], const char *nonce, const char *label, const uint8_t *in, uint8_t *out, size_t n) {
  for (size_t off = 0, i = 0; off < n; off += SHA256_LEN, i++) {
    uint8_t ctr[4] = {
      static_cast<uint8_t>(i >> 24), static_cast<uint8_t>(i >> 16),
      static_cast<uint8_t>(i >> 8), static_cast<uint8_t>(i),
    };

    uint8_t block[SHA256_LEN];
    Hmac h;
    h.init(kenc, 32);
    h.update(nonce);
    h.update(label);
    h.update(ctr, 4);
    h.final(block);

    const size_t take = n - off < SHA256_LEN ? n - off : SHA256_LEN;

    for (size_t j = 0; j < take; j++) {
      out[off + j] = in[off + j] ^ block[j];
    }

    wipe(block, sizeof(block));
  }
}

} // namespace stc

#endif
