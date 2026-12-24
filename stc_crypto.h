// Cryptographic primitives of the local API, all taken from BearSSL (part of the
// ESP8266 Arduino core): X25519, HKDF-SHA-256, ChaCha20-Poly1305. This file only
// adapts their calling conventions; tools/test_auth.cpp checks the adapters
// against the RFC 7748, RFC 5869 and RFC 8439 vectors.

#ifndef STC_CRYPTO_H
#define STC_CRYPTO_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if __has_include(<bearssl/bearssl.h>)
  #include <bearssl/bearssl.h>
#else
  #include <bearssl.h>
#endif

namespace stc {

constexpr size_t SHA256_LEN = 32;
constexpr size_t X25519_LEN = 32;
constexpr size_t AEAD_KEY_LEN = 32;
constexpr size_t AEAD_IV_LEN = 12;
constexpr size_t AEAD_TAG_LEN = 16;

// Comparison whose run time does not depend on where the inputs differ.
inline bool ctEqual(const uint8_t *a, const uint8_t *b, size_t n) {
  uint8_t diff = 0;

  for (size_t i = 0; i < n; i++) {
    diff |= a[i] ^ b[i];
  }

  return diff == 0;
}

// memset that the compiler may not drop
inline void wipe(void *p, size_t n) {
  volatile uint8_t *v = static_cast<volatile uint8_t *>(p);

  while (n--) {
    *v++ = 0;
  }
}

inline void hmacSha256(const uint8_t *key, size_t keyLen, const void *data, size_t n, uint8_t out[SHA256_LEN]) {
  br_hmac_key_context kc;
  br_hmac_context hc;
  br_hmac_key_init(&kc, &br_sha256_vtable, key, keyLen);
  br_hmac_init(&hc, &kc, 0);
  br_hmac_update(&hc, data, n);
  br_hmac_out(&hc, out);
}

inline void hkdfSha256(const uint8_t *salt, size_t saltLen, const uint8_t *ikm, size_t ikmLen, const void *info, size_t infoLen, uint8_t *out, size_t n) {
  br_hkdf_context hc;
  br_hkdf_init(&hc, &br_sha256_vtable, salt, saltLen);
  br_hkdf_inject(&hc, ikm, ikmLen);
  br_hkdf_flip(&hc);
  br_hkdf_produce(&hc, info, infoLen, out, n);
  wipe(&hc, sizeof(hc));
}

// Encrypts `data` in place and writes the tag.
inline void aeadSeal(const uint8_t key[AEAD_KEY_LEN], const uint8_t iv[AEAD_IV_LEN], const void *aad, size_t aadLen, uint8_t *data, size_t n, uint8_t tag[AEAD_TAG_LEN]) {
  br_poly1305_ctmul32_run(key, iv, data, n, aad, aadLen, tag, br_chacha20_ct_run, 1);
}

// Decrypts `data` in place. Returns false, and erases the data, if the tag is wrong.
inline bool aeadOpen(const uint8_t key[AEAD_KEY_LEN], const uint8_t iv[AEAD_IV_LEN], const void *aad, size_t aadLen, uint8_t *data, size_t n, const uint8_t tag[AEAD_TAG_LEN]) {
  uint8_t expected[AEAD_TAG_LEN];
  br_poly1305_ctmul32_run(key, iv, data, n, aad, aadLen, expected, br_chacha20_ct_run, 0);

  if (!ctEqual(expected, tag, AEAD_TAG_LEN)) {
    wipe(data, n);
    return false;
  }

  return true;
}

// out = scalar * point (RFC 7748, both little-endian). Returns false for the
// all-zero result that low-order points produce.
inline bool x25519(const uint8_t scalar[X25519_LEN], const uint8_t point[X25519_LEN], uint8_t out[X25519_LEN]) {
  uint8_t k[X25519_LEN];

  for (size_t i = 0; i < X25519_LEN; i++) {
    k[i] = scalar[X25519_LEN - 1 - i]; // BearSSL takes the scalar big-endian (and clamps it)
  }

  memmove(out, point, X25519_LEN);
  out[X25519_LEN - 1] &= 0x7f; // RFC 7748 section 5: the unused top bit is ignored
  br_ec_c25519_m15.mul(out, X25519_LEN, k, X25519_LEN, BR_EC_curve25519);
  wipe(k, sizeof(k));

  uint8_t any = 0;

  for (size_t i = 0; i < X25519_LEN; i++) {
    any |= out[i];
  }

  return any != 0;
}

inline void x25519Public(const uint8_t scalar[X25519_LEN], uint8_t out[X25519_LEN]) {
  uint8_t base[X25519_LEN] = {9};
  x25519(scalar, base, out);
}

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

// Decodes exactly 2n hex digits. `out` may be the same buffer as `in`.
inline bool fromHexN(const char *in, uint8_t *out, size_t n) {
  for (size_t i = 0; i < n; i++) {
    const int hi = hexValue(in[2 * i]);
    const int lo = hi < 0 ? -1 : hexValue(in[2 * i + 1]);

    if (lo < 0) return false;

    out[i] = static_cast<uint8_t>(hi << 4 | lo);
  }

  return true;
}

// Like fromHexN, and the string must end there.
inline bool fromHex(const char *in, uint8_t *out, size_t n) {
  return fromHexN(in, out, n) && in[2 * n] == '\0';
}

// CRC-32 (IEEE), to detect a torn or corrupted write of stored data
inline uint32_t crc32(const void *data, size_t n) {
  const uint8_t *p = static_cast<const uint8_t *>(data);
  uint32_t crc = 0xffffffff;

  while (n--) {
    crc ^= *p++;

    for (int i = 0; i < 8; i++) {
      crc = (crc >> 1) ^ (0xedb88320 & (0 - (crc & 1)));
    }
  }

  return ~crc;
}

} // namespace stc

#endif
