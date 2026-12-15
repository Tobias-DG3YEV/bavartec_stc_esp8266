// Authentication glue for the local HTTP API. Logic lives in stc_auth.h
// (host-tested); protocol description in docs/PROTOCOL.md.
//
// Unauthenticated endpoints, by design the only ones:
//   GET  /pair/status   paired?, window open?
//   POST /pair/begin    only while the pairing window is open (button long-press)
//   GET  /auth/nonce    one-time nonce for the next signed request
//   GET  /generate_204  captive-portal probe
// Everything else goes through authorize().

#include <ESP8266WebServer.h>

#include "stc_auth.h"

// .ino files are concatenated alphabetically; these are defined further down
// (web.ino, gpio.ino) and unlike functions get no automatic prototype.
extern ESP8266WebServer server;
extern unsigned long statusLED;

constexpr unsigned long PAIRING_WINDOW_MS = 120UL * 1000;
constexpr uint8_t AUTH_MAGIC = 0xA5;

stc::AuthCore auth;
boolean pairingOpen = false;
unsigned long pairingUntil = 0;

// Parsed body of the request being served (only valid inside an authorized handler).
String authBody;
char authNonce[stc::NONCE_HEX + 1];

// Hardware RNG register, mixed with timing jitter and whitened through SHA-256.
// The ESP8266 RNG is only a true RNG while the radio is on, which it always is
// when this runs (the API is only reachable over Wi-Fi).
void authRandom(uint8_t* out, size_t n) {
  static uint32_t counter = 0;

  for (size_t off = 0; off < n; off += stc::SHA256_LEN) {
    stc::Sha256 sha;
    sha.init();

    for (int i = 0; i < 8; i++) {
      const uint32_t r = RANDOM_REG32;
      sha.update(reinterpret_cast<const uint8_t*>(&r), sizeof(r));
      delayMicroseconds(1 + (r & 3));
    }

    const uint32_t mix[3] = {micros(), ESP.getCycleCount(), counter++};
    sha.update(reinterpret_cast<const uint8_t*>(mix), sizeof(mix));

    uint8_t block[stc::SHA256_LEN];
    sha.final(block);

    const size_t take = n - off < stc::SHA256_LEN ? n - off : stc::SHA256_LEN;
    memcpy(out + off, block, take);
    stc::wipe(block, sizeof(block));
  }
}

void setupAuth() {
  auth.random = authRandom;

  if (config.auth.magic == AUTH_MAGIC) {
    auth.setKey(config.auth.key);
    Serial.println(F("auth: paired"));
  } else {
    Serial.println(F("auth: not paired; long-press the button to pair"));
  }

  server.on("/pair/status", handlePairStatus);
  server.on("/pair/begin", handlePairBegin);
  server.on("/auth/nonce", handleAuthNonce);

  const char* headers[] = {"Authorization"};
  server.collectHeaders(headers, 1);
}

void openPairing() {
  pairingOpen = true;
  pairingUntil = millis() + PAIRING_WINDOW_MS;
  Serial.println(F("auth: pairing window open"));
}

void closePairing() {
  pairingOpen = false;
  Serial.println(F("auth: pairing window closed"));
}

void loopAuth() {
  if (pairingOpen && stc::since(millis(), pairingUntil) >= 0) {
    closePairing();
  }

  if (pairingOpen) {
    // fast blink; overrides what loopWiFi/loopSmartConfig set this iteration
    statusLED = 0x80;
  }
}

void handlePairStatus() {
  String text = "paired=";
  text += auth.paired ? "1" : "0";
  text += "&open=";
  text += pairingOpen ? "1" : "0";
  server.send(200, "text/plain", text.c_str());
}

void handlePairBegin() {
  if (!pairingOpen) {
    server.send(403, "text/plain", "pairing window closed");
    return;
  }

  uint8_t key[stc::KEY_LEN];
  authRandom(key, sizeof(key));

  config.auth.magic = AUTH_MAGIC;
  memcpy(config.auth.key, key, sizeof(key));
  save();

  auth.setKey(key);
  closePairing();

  char hex[2 * stc::KEY_LEN + 1];
  stc::toHex(key, sizeof(key), hex);
  stc::wipe(key, sizeof(key));

  String text = "key=";
  text += hex;
  server.send(200, "text/plain", text.c_str());
  stc::wipe(hex, sizeof(hex));
}

void handleAuthNonce() {
  if (!auth.paired || auth.isLocked(millis())) {
    server.send(403, "text/plain", "");
    return;
  }

  char nonce[stc::NONCE_HEX + 1];
  auth.issueNonce(millis(), nonce);

  String text = "n=";
  text += nonce;
  server.send(200, "text/plain", text.c_str());
}

// Returns true if the request carries a valid signature. Otherwise the error
// response has been sent already. On success authBody/authNonce are set.
boolean authorize() {
  const String header = server.header("Authorization");
  authBody = server.arg("plain");

  const char* method = "OTHER";

  switch (server.method()) {
    case HTTP_GET: method = "GET"; break;
    case HTTP_POST: method = "POST"; break;
    default: break;
  }

  const String uri = server.uri();

  const stc::AuthResult result = auth.verify(header.c_str(), method, uri.c_str(), authBody.c_str(), authBody.length(), millis(), authNonce);

  switch (result) {
    case stc::AuthResult::OK:
      return true;

    case stc::AuthResult::UNPAIRED:
      server.send(403, "text/plain", "unpaired");
      break;

    case stc::AuthResult::LOCKED:
      server.sendHeader("Retry-After", "60");
      server.send(429, "text/plain", "locked");
      break;

    default:
      server.sendHeader("WWW-Authenticate", "STC");
      server.send(401, "text/plain", "unauthorized");
      break;
  }

  // reason code only; never the header, nonce or body
  Serial.print(F("auth: rejected "));
  Serial.print(uri);
  Serial.print(F(" ("));
  Serial.print(static_cast<int>(result));
  Serial.println(F(")"));

  authBody = "";
  return false;
}

// Plain (non-secret) form field of the authorized request.
String authArg(const char* name) {
  char buf[257];
  return stc::formGet(authBody.c_str(), name, buf, sizeof(buf)) ? String(buf) : String();
}

// Encrypted form field: value is "e" + 128 hex digits (see stc_auth.h).
boolean authSecret(const char* name, char* out, size_t outSize) {
  char buf[1 + 2 * stc::SECRET_FIELD_LEN + 1];

  if (!stc::formGet(authBody.c_str(), name, buf, sizeof(buf)) || buf[0] != 'e') {
    return false;
  }

  return auth.decryptField(authNonce, name, buf + 1, out, outSize);
}

// Calls fn(name, value) for every field of the authorized request body.
void forEachAuthArg(void (*fn)(const String& name, const String& value)) {
  const String body = authBody;
  int index = 0;

  while (index <= static_cast<int>(body.length())) {
    int end = body.indexOf('&', index);

    if (end < 0) {
      end = body.length();
    }

    const int eq = body.indexOf('=', index);

    if (eq > index && eq < end) {
      const String name = body.substring(index, eq);
      fn(name, authArg(name.c_str()));
    }

    index = end + 1;
  }
}
