// Host tests for stc_crypto.h and stc_auth.h.
//   python3 tools/gen_vectors.py > tools/vectors.h
//   g++ -std=c++11 -Wall -Wextra -O1 -o test_auth tools/test_auth.cpp && ./test_auth

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../stc_auth.h"
#include "../stc_policy.h"
#include "vectors.h"

using namespace stc;

static int failures = 0, checks = 0;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void testRandom(uint8_t *out, size_t n) {  // deterministic, distinct per call
  static uint32_t c = 1;
  for (size_t i = 0; i < n; i++) { c = c * 1664525u + 1013904223u; out[i] = c >> 24; }
}

static std::string hexOf(const uint8_t *p, size_t n) { std::vector<char> b(2 * n + 1); toHex(p, n, b.data()); return b.data(); }

static void testPrimitives() {
  for (const ShaVec &v : SHA_VECS) {
    std::vector<uint8_t> msg(v.len);
    for (size_t i = 0; i < v.len; i++) msg[i] = i % 251;
    // feed in awkward chunk sizes to exercise the buffering path
    Sha256 s; s.init();
    for (size_t off = 0, step = 1; off < v.len; step = step % 70 + 3) { size_t t = std::min(step, v.len - off); s.update(msg.data() + off, t); off += t; }
    uint8_t d[32]; s.final(d);
    CHECK(hexOf(d, 32) == v.digest);
  }
  for (const HmacVec &v : HMAC_VECS) {
    std::vector<uint8_t> key(v.keyLen);
    for (size_t i = 0; i < v.keyLen; i++) key[i] = (7 * i + 1) % 256;
    Hmac h; h.init(key.data(), key.size()); h.update(v.msg);
    uint8_t m[32]; h.final(m);
    CHECK(hexOf(m, 32) == v.mac);
  }
  { uint8_t kmac[32], kenc[32]; deriveKeys(V_KEY, kmac, kenc);
    CHECK(hexOf(kmac, 32) == V_KMAC); CHECK(hexOf(kenc, 32) == V_KENC); CHECK(memcmp(kmac, kenc, 32) != 0); }
  { uint8_t a[4] = {1, 2, 3, 4}, b[4] = {1, 2, 3, 4}; CHECK(ctEqual(a, b, 4)); b[3] = 5; CHECK(!ctEqual(a, b, 4)); }
  { uint8_t o[3]; CHECK(fromHex("00ffAb", o, 3) && o[1] == 0xff && o[2] == 0xab);
    CHECK(!fromHex("00ff", o, 3)); CHECK(!fromHex("00ffabcd", o, 3)); CHECK(!fromHex("00fg00", o, 3)); }
}

static AuthCore make() { AuthCore a; a.random = testRandom; a.setKey(V_KEY); return a; }

// The nonce in the test vectors is fixed; plant it in a slot instead of issuing.
static void plant(AuthCore &a, const char *nonce, uint32_t now) {
  a.slots[0].live = true; a.slots[0].issued = now; strcpy(a.slots[0].hex, nonce);
}

static void testProtocol() {
  char n[NONCE_HEX + 1];
  const size_t bl = strlen(V_BODY);

  { AuthCore a = make(); plant(a, V_NONCE, 1000);
    CHECK(a.verify(V_AUTH, "POST", "/control", V_BODY, bl, 2000, n) == AuthResult::OK);
    CHECK(strcmp(n, V_NONCE) == 0);
    CHECK(a.verify(V_AUTH, "POST", "/control", V_BODY, bl, 2001, n) == AuthResult::BAD_NONCE); }       // replay

  { AuthCore a = make(); plant(a, V_NONCE, 1000);
    CHECK(a.verify(V_AUTH_GET, "GET", "/debug/query", "", 0, 1500, n) == AuthResult::OK); }            // empty body

  { AuthCore a = make(); plant(a, V_NONCE, 1000);
    CHECK(a.verify(V_AUTH, "POST", "/control", "enabled=false&slope=1.4", 23, 1500, n) == AuthResult::BAD_MAC); }
  { AuthCore a = make(); plant(a, V_NONCE, 1000);
    CHECK(a.verify(V_AUTH, "POST", "/restart", V_BODY, bl, 1500, n) == AuthResult::BAD_MAC); }          // path bound
  { AuthCore a = make(); plant(a, V_NONCE, 1000);
    CHECK(a.verify(V_AUTH, "GET", "/control", V_BODY, bl, 1500, n) == AuthResult::BAD_MAC); }           // method bound
  { AuthCore a = make(); plant(a, V_NONCE, 1000);
    CHECK(a.verify(V_AUTH, "POST", "/control", V_BODY, bl, 1000 + NONCE_TTL_MS + 1, n) == AuthResult::BAD_NONCE); }  // expired
  { AuthCore a = make(); plant(a, V_NONCE, 1000);
    CHECK(a.verify(V_AUTH, "POST", "/control", V_BODY, bl, 1000 + NONCE_TTL_MS, n) == AuthResult::OK); }            // boundary
  { AuthCore a = make();  // never issued
    CHECK(a.verify(V_AUTH, "POST", "/control", V_BODY, bl, 1500, n) == AuthResult::BAD_NONCE); }
  { AuthCore a; a.random = testRandom;  // unpaired
    CHECK(a.verify(V_AUTH, "POST", "/control", V_BODY, bl, 1500, n) == AuthResult::UNPAIRED); }
  { const char *bad[] = { "", "STC", "Bearer x", "STC n=zz", "STC n=00112233445566778899aabbccddeeff,m=00",
                          "STC n=00112233445566778899aabbccddeeff;m=0000000000000000000000000000000000000000000000000000000000000000",
                          nullptr };
    // fresh instance per header: seven in a row would (correctly) trip the lockout
    for (const char **h = bad; *h; h++) { AuthCore a = make(); plant(a, V_NONCE, 1000);
      CHECK(a.verify(*h, "POST", "/control", V_BODY, bl, 1500, n) == AuthResult::BAD_HEADER); }
    AuthCore a = make(); CHECK(a.verify(nullptr, "POST", "/control", V_BODY, bl, 1500, n) == AuthResult::BAD_HEADER); }
  { AuthCore a = make(); plant(a, V_NONCE, 1000);                                                          // upper-case hex accepted
    std::string up = V_AUTH; for (char &c : up) if (c >= 'a' && c <= 'f') c -= 32; up.replace(0, 3, "STC");
    CHECK(a.verify(up.c_str(), "POST", "/control", V_BODY, bl, 1500, n) == AuthResult::OK); }

  // issued nonces are unique, usable once, and at most NONCE_SLOTS are outstanding
  { AuthCore a = make(); char x[NONCE_HEX + 1], y[NONCE_HEX + 1];
    a.issueNonce(10, x); a.issueNonce(10, y); CHECK(strcmp(x, y) != 0); CHECK(strlen(x) == NONCE_HEX);
    char first[NONCE_HEX + 1]; a.issueNonce(11, first);
    for (int i = 0; i < 3; i++) { char t[NONCE_HEX + 1]; a.issueNonce(20 + i, t); }  // evicts the oldest
    int live = 0; for (auto &s : a.slots) live += s.live; CHECK(live == (int)NONCE_SLOTS); }

  // brute-force protection: lock after 5 failures, back off exponentially, recover
  { AuthCore a = make(); uint32_t t = 100000;
    for (int i = 0; i < 4; i++) CHECK(a.verify("STC n=x", "GET", "/x", "", 0, t, n) == AuthResult::BAD_HEADER);
    CHECK(a.verify("STC n=x", "GET", "/x", "", 0, t, n) == AuthResult::BAD_HEADER);                  // 5th failure -> locked
    plant(a, V_NONCE, t);
    CHECK(a.verify(V_AUTH, "POST", "/control", V_BODY, bl, t + 1000, n) == AuthResult::LOCKED);      // even a valid request
    CHECK(a.verify(V_AUTH, "POST", "/control", V_BODY, bl, t + LOCK_BASE_MS - 1, n) == AuthResult::LOCKED);
    t += LOCK_BASE_MS; plant(a, V_NONCE, t);
    CHECK(a.verify(V_AUTH, "POST", "/control", V_BODY, bl, t, n) == AuthResult::OK);                 // unlocked, success resets
    CHECK(a.failures == 0); }
  { AuthCore a = make(); uint32_t t = 0;
    for (int i = 0; i < 5; i++) a.verify("x", "GET", "/", "", 0, t, n);
    uint32_t w1 = a.lockedUntil - t; t = a.lockedUntil;
    a.verify("x", "GET", "/", "", 0, t, n);
    uint32_t w2 = a.lockedUntil - t;
    CHECK(w1 == LOCK_BASE_MS); CHECK(w2 == 2 * LOCK_BASE_MS);
    for (int i = 0; i < 40; i++) { t = a.lockedUntil; a.verify("x", "GET", "/", "", 0, t, n); }
    CHECK(a.lockedUntil - t == LOCK_MAX_MS); }                                                        // capped
  { AuthCore a = make(); uint32_t t = 0xFFFFFFF0u;                                                    // millis() wraps
    for (int i = 0; i < 5; i++) a.verify("x", "GET", "/", "", 0, t, n);
    CHECK(a.isLocked(t + 5)); CHECK(!a.isLocked(t + LOCK_BASE_MS + 1)); }
}

static void testFields() {
  AuthCore a = make(); char out[80];
  CHECK(a.decryptField(V_NONCE, "pass", V_ENC_PASS, out, sizeof(out)) && strcmp(out, V_PLAIN_PASS) == 0);
  CHECK(a.decryptField(V_NONCE, "pass2", V_ENC_PASS2, out, sizeof(out)) && strcmp(out, V_PLAIN_PASS2) == 0 && strlen(out) == 63);
  CHECK(a.decryptField(V_NONCE, "empty", V_ENC_EMPTY, out, sizeof(out)) && out[0] == 0);
  CHECK(!a.decryptField(V_NONCE, "pass2", V_ENC_PASS2, out, 63));                  // does not fit
  CHECK(!a.decryptField(V_NONCE, "pass", "00", out, sizeof(out)));                 // wrong length
  std::string flipped = V_ENC_PASS; flipped[0] = flipped[0] == '0' ? '1' : '0';
  CHECK(!(a.decryptField(V_NONCE, "pass", flipped.c_str(), out, sizeof(out)) && strcmp(out, V_PLAIN_PASS) == 0));
  // different field name or nonce must not decrypt to the same plaintext (keystream separation)
  CHECK(!(a.decryptField(V_NONCE, "other", V_ENC_PASS, out, sizeof(out)) && strcmp(out, V_PLAIN_PASS) == 0));
  CHECK(!(a.decryptField("ffeeddccbbaa99887766554433221100", "pass", V_ENC_PASS, out, sizeof(out)) && strcmp(out, V_PLAIN_PASS) == 0));
}

static void testForm() {
  char o[16];
  CHECK(formGet("a=1&b=two&c=", "b", o, sizeof(o)) && !strcmp(o, "two"));
  CHECK(formGet("a=1&b=two&c=", "c", o, sizeof(o)) && !strcmp(o, ""));
  CHECK(formGet("a=1&b=two", "a", o, sizeof(o)) && !strcmp(o, "1"));
  CHECK(!formGet("a=1&b=two", "x", o, sizeof(o)));
  CHECK(!formGet("ab=1", "a", o, sizeof(o)));                                  // exact name match, not prefix
  CHECK(!formGet("", "a", o, sizeof(o)));
  CHECK(formGet("p=a%26b%3Dc%25+d", "p", o, sizeof(o)) && !strcmp(o, "a&b=c% d"));
  CHECK(!formGet("p=%4", "p", o, sizeof(o)));                                  // truncated escape
  CHECK(!formGet("p=%zz", "p", o, sizeof(o)));
  CHECK(formGet("p=%41&q=%", "p", o, sizeof(o)) && !strcmp(o, "A"));           // later junk does not matter
  CHECK(!formGet("p=0123456789abcdef", "p", o, sizeof(o)));                    // 16 chars do not fit in 16 bytes
  CHECK(formGet("p=0123456789abcde", "p", o, sizeof(o)) && strlen(o) == 15);
}

static void testPolicy() {
  CHECK(validHostname("mqtt.bavartec.de")); CHECK(validHostname("a")); CHECK(validHostname("my_host-1.local"));
  CHECK(!validHostname("")); CHECK(!validHostname(nullptr)); CHECK(!validHostname("a b")); CHECK(!validHostname("a/b"));
  CHECK(!validHostname("a:1883")); CHECK(!validHostname("a\n")); CHECK(!validHostname(std::string(254, 'a').c_str()));
  CHECK(validHostname(std::string(253, 'a').c_str()));
  uint8_t ip[4];
  CHECK(parseIPv4("192.168.1.10", ip) && ip[0] == 192 && ip[3] == 10);
  CHECK(parseIPv4("0.0.0.0", ip)); CHECK(parseIPv4("255.255.255.255", ip));
  CHECK(!parseIPv4("256.1.1.1", ip)); CHECK(!parseIPv4("1.2.3", ip)); CHECK(!parseIPv4("1.2.3.4.5", ip));
  CHECK(!parseIPv4("1.2.3.", ip)); CHECK(!parseIPv4("1..3.4", ip)); CHECK(!parseIPv4("1.2.3.4x", ip)); CHECK(!parseIPv4("1234.1.1.1", ip));
  CHECK(!parseIPv4("", ip)); CHECK(!parseIPv4("a.b.c.d", ip));
  // local: RFC 1918, loopback, .local
  CHECK(hostIsLocal("10.0.0.1")); CHECK(hostIsLocal("192.168.0.5")); CHECK(hostIsLocal("127.0.0.1"));
  CHECK(hostIsLocal("172.16.0.1")); CHECK(hostIsLocal("172.31.255.255")); CHECK(hostIsLocal("broker.local")); CHECK(hostIsLocal("Broker.LOCAL"));
  CHECK(!hostIsLocal("172.15.0.1")); CHECK(!hostIsLocal("172.32.0.1")); CHECK(!hostIsLocal("192.169.0.1")); CHECK(!hostIsLocal("8.8.8.8"));
  CHECK(!hostIsLocal("mqtt.bavartec.de")); CHECK(!hostIsLocal(".local")); CHECK(!hostIsLocal("local")); CHECK(!hostIsLocal("evil.local.example.com"));
  CHECK(!hostIsLocal("10.0.0.1.example.com")); CHECK(!hostIsLocal("010.0.0.1x"));
  // transport: TLS ports anywhere; anything else only on the LAN
  CHECK(transportAllowed("mqtt.bavartec.de", 8883)); CHECK(transportAllowed("example.org", 443));
  CHECK(!transportAllowed("mqtt.bavartec.de", 1883)); CHECK(!transportAllowed("8.8.8.8", 1883)); CHECK(!transportAllowed("example.org", 80));
  CHECK(transportAllowed("192.168.1.2", 1883)); CHECK(transportAllowed("homeassistant.local", 1883));
}

int main() {
  testPrimitives(); testProtocol(); testFields(); testForm(); testPolicy();
  printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
