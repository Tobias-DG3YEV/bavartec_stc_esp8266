// Unit tests of the primitives (against the RFC vectors), of the protocol state
// machine, and of the rules where credentials may be sent. Built by run_tests.sh.

#include <assert.h>
#include <stdio.h>
#include <string>
#include <vector>

#include "../stc_auth.h"
#include "../stc_policy.h"

using namespace stc;

static int checks = 0, failures = 0;

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

typedef std::vector<uint8_t> Bytes;

static Bytes unhex(const std::string &h) {
  Bytes out(h.size() / 2);
  assert(fromHexN(h.c_str(), out.data(), out.size()));
  return out;
}

static std::string hex(const uint8_t *p, size_t n) {
  std::string out(2 * n + 1, '\0');
  toHex(p, n, &out[0]);
  out.resize(2 * n);
  return out;
}

static uint32_t seed = 1;

static void fakeRandom(uint8_t *out, size_t n) {
  while (n--) {
    seed = seed * 1103515245 + 12345;
    *out++ = static_cast<uint8_t>(seed >> 16);
  }
}

static void rfc7748() {
  uint8_t out[32];
  CHECK(x25519(unhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4").data(),
               unhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c").data(), out));
  CHECK(hex(out, 32) == "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
  // this one has the top bit of the coordinate set, which must be ignored
  CHECK(x25519(unhex("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d").data(),
               unhex("e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493").data(), out));
  CHECK(hex(out, 32) == "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957");

  const Bytes a = unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
  const Bytes b = unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
  uint8_t A[32], B[32], s1[32], s2[32];
  x25519Public(a.data(), A);
  x25519Public(b.data(), B);
  CHECK(hex(A, 32) == "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
  CHECK(hex(B, 32) == "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
  CHECK(x25519(a.data(), B, s1) && x25519(b.data(), A, s2) && memcmp(s1, s2, 32) == 0);
  CHECK(hex(s1, 32) == "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");

  // points of low order give an all-zero secret and must be refused
  for (const char *p : {"0000000000000000000000000000000000000000000000000000000000000000",
                        "0100000000000000000000000000000000000000000000000000000000000000",
                        "e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800",
                        "5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157",
                        "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
                        "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
                        "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f"}) {
    CHECK(!x25519(a.data(), unhex(p).data(), out));
  }
}

static void rfc5869() {
  uint8_t okm[42];
  hkdfSha256(unhex("000102030405060708090a0b0c").data(), 13, Bytes(22, 0x0b).data(), 22, unhex("f0f1f2f3f4f5f6f7f8f9").data(), 10, okm, 42);
  CHECK(hex(okm, 42) == "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
  hkdfSha256(nullptr, 0, Bytes(22, 0x0b).data(), 22, "", 0, okm, 42);
  CHECK(hex(okm, 42) == "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8");
}

static void rfc8439() {
  Bytes key(32);
  for (int i = 0; i < 32; i++) key[i] = static_cast<uint8_t>(0x80 + i);

  const Bytes iv = unhex("070000004041424344454647"), aad = unhex("50515253c0c1c2c3c4c5c6c7");
  const std::string text = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
  Bytes data(text.begin(), text.end());
  uint8_t tag[16];
  aeadSeal(key.data(), iv.data(), aad.data(), aad.size(), data.data(), data.size(), tag);
  CHECK(hex(data.data(), 16) == "d31a8d34648e60db7b86afbc53ef7ec2");
  CHECK(hex(tag, 16) == "1ae10b594f09e26a7e902ecbd0600691");

  Bytes copy = data;
  CHECK(aeadOpen(key.data(), iv.data(), aad.data(), aad.size(), copy.data(), copy.size(), tag));
  CHECK(std::string(copy.begin(), copy.end()) == text);

  tag[15] ^= 1;
  copy = data;
  CHECK(!aeadOpen(key.data(), iv.data(), aad.data(), aad.size(), copy.data(), copy.size(), tag));
  CHECK(copy == Bytes(copy.size(), 0)); // nothing unauthenticated is left behind
}

// ---- a minimal client on top of the same primitives; the independent one is stc_client.py

struct Call {
  std::string header, body;
  uint8_t salt[32];
};

static Call makeCall(AuthCore &core, const uint8_t key[32], int slot, const std::string &path, const std::string &form, uint32_t now) {
  Call c;
  char nonce[NONCE_HEX + 1];
  core.issueNonce(now, nonce);
  fromHexN(nonce, c.salt, 16);
  fakeRandom(c.salt + 16, 16);
  c.header = "STC2 k=" + std::to_string(slot) + ",n=" + nonce + ",c=" + hex(c.salt + 16, 16);

  uint8_t okm[44], tag[16];
  hkdfSha256(c.salt, 32, key, 32, "stc2-req", 8, okm, 44);
  Bytes data(form.begin(), form.end());
  const std::string aad = "POST " + path;
  aeadSeal(okm, okm + 32, aad.data(), aad.size(), data.data(), data.size(), tag);
  c.body = hex(data.data(), data.size()) + hex(tag, 16);
  return c;
}

static AuthResult send(AuthCore &core, const Call &c, const std::string &path, uint32_t now, uint32_t peer = 1, std::string *plain = nullptr) {
  std::vector<char> body(c.body.begin(), c.body.end());
  body.push_back('\0');
  size_t n = 0;
  const AuthResult r = core.open(c.header.c_str(), path.c_str(), body.data(), c.body.size(), now, peer, n);
  if (plain && r == AuthResult::OK) *plain = std::string(body.data(), n);
  return r;
}

static void protocol() {
  static AuthCore core;
  core.begin(fakeRandom);
  uint8_t key[32];
  fakeRandom(key, 32);
  uint32_t now = 0xfffffff0; // the arithmetic has to survive a wrap

  Call c = makeCall(core, key, 0, "/x", "", now);
  CHECK(send(core, c, "/x", now) == AuthResult::UNPAIRED);

  core.used = 1 << 2;
  memcpy(core.keys[2], key, 32);

  std::string plain;
  c = makeCall(core, key, 2, "/control", "a=1&b=2", now);
  CHECK(send(core, c, "/control", now + 20, 1, &plain) == AuthResult::OK && plain == "a=1&b=2");

  // reply, exactly once
  for (const std::string &text : {std::string(), std::string("ok"), std::string(2000, 'x')}) {
    c = makeCall(core, key, 2, "/control", "", now);
    CHECK(send(core, c, "/control", now) == AuthResult::OK);
    std::vector<char> out(AuthCore::sealedSize(text.size()) + 1, '#');
    CHECK(core.seal(200, text.c_str(), text.size(), out.data()));
    CHECK(!core.seal(200, text.c_str(), text.size(), out.data()));
    CHECK(out.back() == '#' && strlen(out.data()) + 1 == AuthCore::sealedSize(text.size()));

    uint8_t okm[44];
    hkdfSha256(c.salt, 32, key, 32, "stc2-res", 8, okm, 44);
    Bytes sealed = unhex(out.data() + 4);
    CHECK(strncmp(out.data(), "200:", 4) == 0);
    CHECK(aeadOpen(okm, okm + 32, "200", 3, sealed.data(), sealed.size() - 16, sealed.data() + sealed.size() - 16));
    CHECK(std::string(sealed.begin(), sealed.end() - 16) == text);
  }

  // age: accepted up to 10 s, then refused without counting as an attack
  c = makeCall(core, key, 2, "/x", "", now);
  CHECK(send(core, c, "/x", now + NONCE_TTL_TICKS) == AuthResult::OK);
  CHECK(send(core, c, "/x", now + NONCE_TTL_TICKS) == AuthResult::BAD_NONCE);
  c = makeCall(core, key, 2, "/x", "", now);
  for (int i = 0; i < 10; i++) CHECK(send(core, c, "/x", now + NONCE_TTL_TICKS + 1) == AuthResult::EXPIRED);
  c = makeCall(core, key, 2, "/x", "", now);
  CHECK(send(core, c, "/x", now - 1) == AuthResult::EXPIRED); // "from the future"

  // a nonce that somebody else asked for cannot be pushed out by asking for many
  now += 1000;
  c = makeCall(core, key, 2, "/x", "", now);
  char spam[NONCE_HEX + 1];
  for (int i = 0; i < 10000; i++) core.issueNonce(now, spam);
  CHECK(send(core, c, "/x", now) == AuthResult::OK);

  // replay table: full means wait, never forget
  std::vector<Call> calls;
  now += 1000;
  for (size_t i = 0; i < REPLAY_SLOTS; i++) {
    calls.push_back(makeCall(core, key, 2, "/x", "", now));
    CHECK(send(core, calls.back(), "/x", now) == AuthResult::OK);
  }
  c = makeCall(core, key, 2, "/x", "", now);
  CHECK(send(core, c, "/x", now) == AuthResult::BUSY);
  for (size_t i = 0; i < 4; i++) CHECK(send(core, calls[i], "/x", now + 50, 77) == AuthResult::BAD_NONCE);
  now += NONCE_TTL_TICKS + 2;
  c = makeCall(core, key, 2, "/x", "", now);
  CHECK(send(core, c, "/x", now) == AuthResult::OK);

  // the lockout hits only the address that misbehaves, doubles, and ends
  now += 1000;
  c = makeCall(core, key, 2, "/x", "", now);
  Call bad = c;
  bad.body[0] = bad.body[0] == '0' ? '1' : '0';
  const uint32_t lockouts = core.lockouts;
  for (uint32_t i = 0; i < LOCK_AFTER_FAILURES; i++) CHECK(send(core, bad, "/x", now, 9) == AuthResult::BAD_TAG);
  CHECK(core.lockouts == lockouts + 1);
  CHECK(send(core, c, "/x", now, 9) == AuthResult::LOCKED && core.lockedTicks(now, 9) == LOCK_BASE_TICKS);
  CHECK(send(core, c, "/x", now, 8) == AuthResult::OK);
  now += LOCK_BASE_TICKS;
  bad = makeCall(core, key, 2, "/x", "", now);
  bad.body[0] = bad.body[0] == '0' ? '1' : '0';
  CHECK(send(core, bad, "/x", now, 9) == AuthResult::BAD_TAG);
  CHECK(core.lockedTicks(now, 9) == 2 * LOCK_BASE_TICKS && core.lockouts == lockouts + 1);
  now += 2 * LOCK_BASE_TICKS;
  c = makeCall(core, key, 2, "/x", "", now);
  CHECK(send(core, c, "/x", now, 9) == AuthResult::OK);
  CHECK(!core.isLocked(now, 9));

  for (int i = 0; i < 40; i++) { // long abuse never overflows into a short lock
    now += core.lockedTicks(now, 9);
    bad = makeCall(core, key, 2, "/x", "", now);
    bad.body[0] = bad.body[0] == '0' ? '1' : '0';
    send(core, bad, "/x", now, 9);
    CHECK(core.lockedTicks(now, 9) <= LOCK_MAX_TICKS);
  }
  CHECK(core.lockedTicks(now, 9) == LOCK_MAX_TICKS);

  // headers
  c = makeCall(core, key, 2, "/x", "", now);
  for (std::string h : {std::string(), std::string("STC2"), std::string("Basic eDp5"), c.header + "0", c.header.substr(0, c.header.size() - 1),
                        std::string(c.header).replace(7, 1, "4"), std::string(c.header).replace(7, 1, "/"), std::string(c.header).replace(11, 1, "g")}) {
    Call x = c;
    x.header = h;
    CHECK(send(core, x, "/x", now, 1000 + checks) == AuthResult::BAD_HEADER);
  }
  CHECK(send(core, c, std::string(80, '/'), now, 2000) == AuthResult::BAD_TAG);

  // truncated bodies
  for (size_t n : {size_t(0), size_t(1), size_t(30), size_t(31)}) {
    Call x = c;
    x.body.resize(n);
    CHECK(send(core, x, "/x", now, 3000 + static_cast<uint32_t>(n)) == AuthResult::BAD_HEADER);
  }
}

static void agreement() {
  uint8_t appPriv[32], devPriv[32], appPub[32], devPub[32], key[32], confirm[32], shared[32], mine[32];
  fakeRandom(appPriv, 32);
  fakeRandom(devPriv, 32);
  x25519Public(appPriv, appPub);
  CHECK(agree(devPriv, appPub, devPub, key, confirm));
  CHECK(Bytes(devPriv, devPriv + 32) == Bytes(32, 0)); // used up

  x25519(appPriv, devPub, shared);
  Bytes info = {'s', 't', 'c', '2', '-', 'p', 'a', 'i', 'r'};
  info.insert(info.end(), appPub, appPub + 32);
  info.insert(info.end(), devPub, devPub + 32);
  hkdfSha256(nullptr, 0, shared, 32, info.data(), info.size(), mine, 32);
  CHECK(memcmp(mine, key, 32) == 0);
}

static void forms() {
  char out[8];
  CHECK(formGet("a=1&bb=2&b=3", "b", out, sizeof(out)) && !strcmp(out, "3"));
  CHECK(formGet("a=%41+%25", "a", out, sizeof(out)) && !strcmp(out, "A %"));
  CHECK(formGet("a=", "a", out, sizeof(out)) && !strcmp(out, ""));
  CHECK(formGet("a=1234567", "a", out, sizeof(out)));
  CHECK(!formGet("a=12345678", "a", out, sizeof(out)));
  CHECK(!formGet("a=%4", "a", out, sizeof(out)));
  CHECK(!formGet("a=%4&b=1", "a", out, sizeof(out)));
  CHECK(!formGet("a=%zz", "a", out, sizeof(out)));
  CHECK(!formGet("a=x%00y", "a", out, sizeof(out)));
  CHECK(!formGet("", "a", out, sizeof(out)) && !formGet("a", "a", out, sizeof(out)) && !formGet("&&=&", "a", out, sizeof(out)));
}

static void policy() {
  for (const char *h : {"192.168.1.5", "10.0.0.1", "172.16.0.1", "172.31.255.255", "127.0.0.1", "broker.local", "BROKER.LOCAL"}) CHECK(transportAllowed(h, 1883));
  for (const char *h : {"mqtt.example.org", "8.8.8.8", "172.32.0.1", "192.169.0.1", "10.evil.com", "192.168.1.5.evil.com", "10.0.0", "10.0.0.256", "local", ".local"}) CHECK(!transportAllowed(h, 1883));
  CHECK(transportAllowed("mqtt.example.org", 8883) && transportAllowed("mqtt.example.org", 443) && !transportAllowed("mqtt.example.org", 80));
  CHECK(validHostname("a-b_c.D9") && !validHostname("") && !validHostname("a b") && !validHostname("a/b") && !validHostname(std::string(254, 'a').c_str()));
}

int main() {
  rfc7748();
  rfc5869();
  rfc8439();
  agreement();
  protocol();
  forms();
  policy();
  printf("%d checks, %d failures\n", checks, failures);
  return failures != 0;
}
