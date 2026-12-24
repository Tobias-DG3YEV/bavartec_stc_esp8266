// Glue between the web server and stc_auth.h (protocol: docs/PROTOCOL.md).
//
// Plain endpoints, by design the only ones:
//   GET  /pair/status   is a pairing window open?
//   POST /pair/begin    key agreement, only while the window is open
//   GET  /auth/nonce    one-time challenge for the next call
// Everything else is registered with onSecure() (web.ino).

#include <ESP8266WebServer.h>

#include "stc_stack.h"

// .ino files are concatenated alphabetically; unlike functions, variables that
// are defined further down get no automatic prototype.
extern ESP8266WebServer server;
extern boolean pairingOpen;

static_assert(stc::PAIR_SLOTS == sizeof(AuthConfig::key) / stc::KEY_LEN, "slot count");

constexpr uint8_t AUTH_MAGIC = 0xA6;

stc::AuthCore auth;

String authBody; // decrypted form of the call being served
int authSlot = -1;

uint32_t ticks() {
  return static_cast<uint32_t>(micros64() / (stc::TICK_MS * 1000));
}

// The hardware RNG, conditioned with SHA-256. Espressif documents the register as
// a true RNG while the radio is on; the radio is on whenever keys are made. Every
// 32 output bytes take 128 bytes of RNG output spread over some 100 us.
void authRandom(uint8_t* out, size_t n) {
  static uint32_t counter = 0;

  for (size_t off = 0; off < n; off += stc::SHA256_LEN) {
    br_sha256_context sha;
    br_sha256_init(&sha);

    for (int i = 0; i < 32; i++) {
      const uint32_t r = RANDOM_REG32;
      br_sha256_update(&sha, &r, sizeof(r));
      delayMicroseconds(1 + (r & 3));
    }

    const uint32_t mix[3] = {static_cast<uint32_t>(micros()), ESP.getCycleCount(), counter++};
    br_sha256_update(&sha, mix, sizeof(mix));

    uint8_t block[stc::SHA256_LEN];
    br_sha256_out(&sha, block);

    memcpy(out + off, block, min(n - off, sizeof(block)));
    stc::wipe(block, sizeof(block));
  }
}

uint32_t authCheck() {
  return stc::crc32(&config.auth, offsetof(AuthConfig, check));
}

void applyAuth() {
  auth.used = config.auth.used;
  memcpy(auth.keys, config.auth.key, sizeof(auth.keys));
}

// Caller must save().
void storeAuth() {
  config.auth.magic = AUTH_MAGIC;
  config.auth.reserved = 0;
  config.auth.check = authCheck();
  applyAuth();
}

void setupAuth() {
  auth.begin(authRandom);
  applyAuth();
  Serial.println(auth.paired() ? F("auth: paired") : F("auth: not paired; hold the button for 3 s"));

  server.on("/pair/status", HTTP_GET, handlePairStatus);
  server.on("/pair/begin", HTTP_POST, handlePairBegin);
  server.on("/auth/nonce", HTTP_GET, handleAuthNonce);
  server.collectHeaders("Authorization");
}

void loopAuth() {
  static uint32_t logged = 0;
  static unsigned long lastLogged = 0;

  // one flash write per hour at most, however hard somebody tries
  if (auth.lockouts != logged && (logged == 0 || millis() - lastLogged >= 3600UL * 1000)) {
    logged = auth.lockouts;
    lastLogged = millis();
    logEvent(EVENT::LOCKOUT, 0);
    save();
  }
}

void handlePairStatus() {
  String text = F("v=2&open=");
  text += pairingOpen ? "1" : "0";
  text += F("&paired=");
  text += auth.paired() ? "1" : "0";
  server.send(200, "text/plain", text);
}

// The button press is the proof of presence. X25519 keeps the key secret from
// anybody who records the exchange; an active man in the middle during the window
// is a documented residual risk (docs/SECURITY.md).
void handlePairBegin() {
  if (!pairingOpen) {
    server.send(403, "text/plain", "closed");
    return;
  }

  char hex[2 * stc::X25519_LEN + 1];
  uint8_t appPub[stc::X25519_LEN];

  if (!stc::formGet(server.arg("plain").c_str(), "pub", hex, sizeof(hex)) || !stc::fromHex(hex, appPub, sizeof(appPub))) {
    server.send(400, "text/plain", "invalid");
    return;
  }

  uint8_t priv[stc::X25519_LEN], devPub[stc::X25519_LEN], key[stc::KEY_LEN], confirm[stc::SHA256_LEN];
  authRandom(priv, sizeof(priv));

  AgreeJob job = {priv, appPub, devPub, key, confirm, false};
  thunk_stc_agree(&job);

  if (!job.ok) {
    server.send(400, "text/plain", "invalid");
    return;
  }

  // first free slot, otherwise replace the pairing that is longest ago
  size_t slot = config.auth.next % stc::PAIR_SLOTS;

  for (size_t i = 0; i < stc::PAIR_SLOTS; i++) {
    if (!(config.auth.used & (1 << i))) {
      slot = i;
      break;
    }
  }

  memcpy(config.auth.key[slot], key, sizeof(key));
  stc::wipe(key, sizeof(key));
  config.auth.used |= 1 << slot;
  config.auth.next = (slot + 1) % stc::PAIR_SLOTS;
  storeAuth();
  logEvent(EVENT::PAIRED, slot);
  save();
  closePairing();

  String text = F("k=");
  text += static_cast<int>(slot);
  text += F("&pub=");
  stc::toHex(devPub, sizeof(devPub), hex);
  text += hex;
  text += F("&confirm=");
  stc::toHex(confirm, sizeof(confirm), hex);
  text += hex;
  server.send(200, "text/plain", text);
}

void handleAuthNonce() {
  if (!auth.paired()) {
    server.send(403, "text/plain", "unpaired");
    return;
  }

  char nonce[stc::NONCE_HEX + 1];
  auth.issueNonce(ticks(), nonce);

  String text = F("n=");
  text += nonce;
  server.send(200, "text/plain", text);
}

// Decrypts the call into authBody. Otherwise the error has been sent already.
boolean authorize() {
  const String header = server.header("Authorization");
  const String uri = server.uri();
  const uint32_t peer = server.client().remoteIP().v4();

  authBody = server.arg("plain");
  size_t length = 0;
  const stc::AuthResult result = auth.open(header.c_str(), uri.c_str(), authBody.begin(), authBody.length(), ticks(), peer, length);

  switch (result) {
    case stc::AuthResult::OK:
      authBody.remove(length); // drops the rest of the hex digits
      authSlot = auth.sessionSlot();
      return true;

    case stc::AuthResult::UNPAIRED:
      server.send(403, "text/plain", "unpaired");
      break;

    case stc::AuthResult::BUSY:
      server.sendHeader("Retry-After", "10");
      server.send(429, "text/plain", "busy");
      break;

    case stc::AuthResult::LOCKED:
      server.sendHeader("Retry-After", String(auth.lockedTicks(ticks(), peer) / 10 + 1));
      server.send(429, "text/plain", "locked");
      break;

    default:
      server.sendHeader("WWW-Authenticate", "STC2");
      server.send(401, "text/plain", "unauthorized");
      break;
  }

  // reason code only; never the header or the body
  Serial.printf_P(PSTR("auth: rejected (%d)\n"), static_cast<int>(result));
  authBody = "";
  return false;
}

// Field of the decrypted form, or "" if absent.
String authArg(const char* name) {
  char buf[257];
  return stc::formGet(authBody.c_str(), name, buf, sizeof(buf)) ? String(buf) : String();
}

// Encrypted reply. Each call is answered exactly once.
void reply(const int status, const String &text) {
  std::unique_ptr<char[]> out(new (std::nothrow) char[stc::AuthCore::sealedSize(text.length())]);

  if (!out || !auth.seal(status, text.c_str(), text.length(), out.get())) {
    server.send(500, "text/plain", "");
    return;
  }

  server.send(200, "text/plain", out.get());
}

void reply(const int status) {
  reply(status, String());
}

// Calls fn(name, value) for every field of the call.
void forEachAuthArg(void (*fn)(const String& name, const String& value)) {
  int index = 0;

  while (index < static_cast<int>(authBody.length())) {
    int end = authBody.indexOf('&', index);

    if (end < 0) {
      end = authBody.length();
    }

    const int eq = authBody.indexOf('=', index);

    if (eq > index && eq < end) {
      const String name = authBody.substring(index, eq);
      fn(name, authArg(name.c_str()));
    }

    index = end + 1;
  }
}

// ---- event log ---------------------------------------------------------------

// Caller must save(). `detail` is the pairing slot, the sensor number, whether the
// setup access point was started, or 0.
void logEvent(const EVENT event, const uint8_t detail) {
  EventLog &log = config.log;
  const size_t size = sizeof(log.entries) / sizeof(log.entries[0]);

  if (log.magic != AUTH_MAGIC) {
    memset(&log, 0, sizeof(log));
    log.magic = AUTH_MAGIC;
  }

  LogEntry &entry = log.entries[log.total % size];
  log.total++;
  entry.time = clockSet ? static_cast<uint32_t>(time(nullptr)) : 0;
  entry.number = log.total;
  entry.event = event;
  entry.detail = detail;
}

// "number,time,event,detail;..." latest first
String logText() {
  const EventLog &log = config.log;
  const size_t size = sizeof(log.entries) / sizeof(log.entries[0]);
  String text;

  if (log.magic != AUTH_MAGIC) {
    return text;
  }

  for (size_t i = 0; i < size; i++) {
    const LogEntry &entry = log.entries[(log.total - 1 - i + size * 4096) % size];

    if (static_cast<uint8_t>(entry.event) == 0) {
      break;
    }

    text += entry.number;
    text += ',';
    text += entry.time;
    text += ',';
    text += static_cast<int>(entry.event);
    text += ',';
    text += entry.detail;
    text += ';';
  }

  return text;
}
