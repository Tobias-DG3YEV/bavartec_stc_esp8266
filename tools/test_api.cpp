// Integration test: compiles the REAL auth.ino, eeprom.ino, thermistor.ino and
// web.ino against a small Arduino shim and drives them through a fake web
// server with signed requests.
//
//   g++ -std=c++11 -Wall -O1 -Itools/shim -Wno-unused-function -Wno-switch -o test_api tools/test_api.cpp -lm && ./test_api
//
// Limits: the shim is not the real Arduino core. This checks our logic, not
// the core's HTTP parsing, EEPROM wear, or the radio.

#include "arduino_shim.h"

SerialShim Serial; uint32_t shimMillis = 1000; EspShim ESP; EepromShim EEPROM; WiFiShim WiFi;

constexpr double KELVIN = 273.15;

#include "../types.h"
#include "../stc_policy.h"

Config config;
boolean clockSet = false;

// ---- things the sketch defines elsewhere (main, gpio, ota, mqtt) -------------
const String to_string(const double value, const int width, const char format[]) { char b[64]; snprintf(b, sizeof b, format, value); (void)width; return b; }
unsigned long statusLED = 0, pressTime = 0;
boolean checkSoon = false, updateSoon = false, redpencil = false;
double sensorReading = 0.5, sensorVoltage = 0.5, sensorResistance = 1000, sensorTemperature = 293.15, controlTemperature = 293.15,
       controlResistance = 1000, controlFrequency1, controlFrequency2, controlFrequency3;
const char VERSION[] = "test"; char VERSION_DATA[20] = "data";
int resetMqttCalls = 0, resetWifiCalls = 0;
void resetMQTT() { resetMqttCalls++; }
void resetWifi() { resetWifiCalls++; }
void schedule(boolean) {}
boolean setActive(boolean) { return false; }
boolean validHostname(const String &h) { return stc::validHostname(h.c_str()); }                          // as in mqtt.ino
boolean mqttTransportAllowed(const String &h, uint16_t p) { return stc::transportAllowed(h.c_str(), p); }  // as in mqtt.ino

// ---- prototypes the Arduino builder would generate ---------------------------
const INPUT_TYPE typeInput(const SENSOR sensor);
const double inputReference(const INPUT_TYPE type);
boolean sensorRead(const INPUT_TYPE type, double &reading, double &voltage, double &resistance) { (void)type; reading = 0.5; voltage = 0.5; resistance = 1000; return true; }
void handlePairStatus(); void handlePairBegin(); void handleAuthNonce(); void save(); boolean authorize();
void handleGenerate204(); void handleConfigInput(); void handleConfigMQTT(); void handleConfigSensor(); void handleConfigWifi();
void handleControl(); void handleListen(); void handleQuery(); void handleRestart(); void handleUpdate(); void flushServer();

#include "../auth.ino"
#include "../eeprom.ino"
#include "../thermistor.ino"
#include "../web.ino"


// ---- an independent-enough client: HMAC + keystream from stc_crypto.h --------
struct Client {
  uint8_t key[32], kmac[32], kenc[32];
  void setKey(const std::string &hex) { stc::fromHex(hex.c_str(), key, 32); stc::deriveKeys(key, kmac, kenc); }

  std::string nonce() {
    // while locked/unpaired the device refuses to issue one: use a well-formed but unissued nonce
    if (server.request(HTTP_GET, "/auth/nonce") != 200) return std::string(32, '0');
    return server.responseBody.substr(2);
  }
  static std::string enc(const uint8_t *kenc, const std::string &nonce, const std::string &label, const std::string &secret) {
    uint8_t pt[64] = {0}, ct[64];
    pt[0] = (uint8_t)secret.size(); memcpy(pt + 1, secret.data(), secret.size());
    stc::ctrCrypt(kenc, nonce.c_str(), label.c_str(), pt, ct, 64);
    char hex[129]; stc::toHex(ct, 64, hex); return std::string("e") + hex;
  }
  // fields: plain "k=v" pairs already URL-encoded; secrets are encrypted here
  int call(HTTPMethod m, const std::string &uri, std::string body = "", std::vector<std::pair<std::string, std::string>> secrets = {}) {
    const std::string n = nonce();
    for (auto &s : secrets) body += (body.empty() ? "" : "&") + s.first + "=" + enc(kenc, n, s.first, s.second);
    return signed_(m, uri, body, n);
  }
  int signed_(HTTPMethod m, const std::string &uri, const std::string &body, const std::string &n, const uint8_t *useKmac = nullptr) {
    stc::Hmac h; h.init(useKmac ? useKmac : kmac, 32);
    h.update(n.c_str()); h.update("\n"); h.update(m == HTTP_GET ? "GET" : "POST"); h.update("\n"); h.update(uri.c_str()); h.update("\n");
    h.update((const uint8_t *)body.data(), body.size());
    uint8_t mac[32]; h.final(mac); char hex[65]; stc::toHex(mac, 32, hex);
    return server.request(m, uri, body, "STC n=" + n + ",m=" + hex);
  }
};

static int failures = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main() {
  config.mqtt = MQTTConfig("", "", "", "");
  load();                       // factory state: all 0xFF in "flash" -> defaults
  setupServer();                // registers everything incl. auth endpoints
  Client c;

  // 1. unpaired: everything but pairing is closed
  CHECK(server.request(HTTP_GET, "/debug/query") == 403);
  CHECK(server.request(HTTP_POST, "/restart") == 403);
  CHECK(server.request(HTTP_GET, "/auth/nonce") == 403);
  CHECK(server.request(HTTP_GET, "/pair/status") == 200 && server.responseBody == "paired=0&open=0");
  CHECK(server.request(HTTP_POST, "/pair/begin") == 403);                    // window closed

  // 2. pairing window (button long-press) issues the key exactly once
  openPairing();
  CHECK(server.request(HTTP_GET, "/pair/status") == 200 && server.responseBody == "paired=0&open=1");
  loopAuth(); CHECK(statusLED == 0x80);                                       // LED shows the window
  CHECK(server.request(HTTP_POST, "/pair/begin") == 200 && server.responseBody.compare(0, 4, "key=") == 0 && server.responseBody.size() == 4 + 64);
  const std::string keyHex = server.responseBody.substr(4);
  CHECK(server.request(HTTP_POST, "/pair/begin") == 403);                    // single use
  CHECK(config.auth.magic == AUTH_MAGIC && auth.paired);
  { uint8_t k[32]; stc::fromHex(keyHex.c_str(), k, 32); CHECK(memcmp(k, config.auth.key, 32) == 0); }  // persisted key == issued key
  c.setKey(keyHex);

  // window closes by itself
  openPairing(); shimMillis += PAIRING_WINDOW_MS + 1; loopAuth();
  CHECK(!pairingOpen && server.request(HTTP_POST, "/pair/begin") == 403);

  // 3. unsigned / mis-signed requests are refused and change nothing
  CHECK(server.request(HTTP_POST, "/restart") == 401 && !ESP.restarted);
  CHECK(server.request(HTTP_POST, "/control", "enabled=true", "STC n=00,m=00") == 401);
  CHECK(!config.enabled);
  { uint8_t wrong[32] = {1}; std::string n = c.nonce(); CHECK(c.signed_(HTTP_POST, "/control", "enabled=true", n, wrong) == 401); CHECK(!config.enabled); }

  // 4. signed requests work; replay does not
  CHECK(c.call(HTTP_GET, "/debug/query") == 200);
  CHECK(server.responseBody.find("macSTA=") == 0 && server.responseBody.find("wifi.ssid") == std::string::npos);
  { std::string n = c.nonce(); CHECK(c.signed_(HTTP_GET, "/debug/listen", "", n) == 200); CHECK(c.signed_(HTTP_GET, "/debug/listen", "", n) == 401); }
  CHECK(c.call(HTTP_POST, "/restart") == 204 && ESP.restarted);

  // 5. /control validates, and is all-or-nothing
  CHECK(c.call(HTTP_POST, "/control", "enabled=true&noControlValue=293.15&controlValue=295.15&slope=1.5") == 204);
  CHECK(config.enabled && config.controlValue == 295.15 && config.slope == 1.5);
  const std::string sched168(168, '1');
  CHECK(c.call(HTTP_POST, "/control", "weekly=" + sched168) == 204 && config.weekly[0] && config.weekly[167]);
  CHECK(c.call(HTTP_POST, "/control", "enabled=false&controlValue=9999") == 400);   // valid + invalid
  CHECK(config.enabled && config.controlValue == 295.15);                           // nothing applied
  CHECK(c.call(HTTP_POST, "/control", "weekly=101") == 400);                        // was assert() -> reboot loop
  CHECK(c.call(HTTP_POST, "/control", "weekly=" + std::string(168, 'x')) == 400);
  CHECK(c.call(HTTP_POST, "/control", "slope=0") == 400 && config.slope == 1.5);
  CHECK(c.call(HTTP_POST, "/control", "slope=nan") == 400);
  CHECK(c.call(HTTP_POST, "/control", "bogus=1") == 400);
  CHECK(c.call(HTTP_POST, "/control", "noControlValue=%32%39%33.15") == 204);      // percent-decoded

  // 6. secrets travel encrypted and are never visible on the wire
  { const std::string secret = "p&ss=w0rd %1+2";
    std::string n = c.nonce();
    std::string body = "server=mqtt.bavartec.de&port=8883&user=bob&pass=" + Client::enc(c.kenc, n, "pass", secret);
    CHECK(body.find("w0rd") == std::string::npos && body.find(secret) == std::string::npos);
    CHECK(c.signed_(HTTP_POST, "/config/mqtt", body, n) == 204);
    CHECK(secret == config.mqtt.pass && !strcmp(config.mqtt.server, "mqtt.bavartec.de") && config.mqtt.port == 8883 && !strcmp(config.mqtt.user, "bob"));
    CHECK(resetMqttCalls == 1); }
  // ... and a ciphertext replayed under a different field name or nonce does not decrypt to the secret
  { std::string n = c.nonce(); std::string ct = Client::enc(c.kenc, n, "other", "stolen");
    c.signed_(HTTP_POST, "/config/mqtt", "server=a.example.org&port=8883&user=u&pass=" + ct, n);
    CHECK(strcmp(config.mqtt.pass, "stolen") != 0); }
  CHECK(c.call(HTTP_POST, "/config/mqtt", "server=mqtt.bavartec.de&port=1883&user=u", {{"pass", "x"}}) == 400);  // plaintext to the internet
  CHECK(c.call(HTTP_POST, "/config/mqtt", "server=8.8.8.8&port=1883&user=u", {{"pass", "x"}}) == 400);
  CHECK(c.call(HTTP_POST, "/config/mqtt", "server=192.168.1.5&port=1883&user=u", {{"pass", "lanpw"}}) == 204);    // LAN broker is fine
  CHECK(!strcmp(config.mqtt.pass, "lanpw"));
  CHECK(c.call(HTTP_POST, "/config/mqtt", "server=bad host&port=8883&user=u", {{"pass", "x"}}) == 400);
  CHECK(c.call(HTTP_POST, "/config/mqtt", "server=a.example.org&port=70000&user=u", {{"pass", "x"}}) == 400);
  CHECK(c.call(HTTP_POST, "/config/mqtt", "server=a.example.org&port=8883&user=u") == 400);                       // no password field
  CHECK(!strcmp(config.mqtt.server, "192.168.1.5"));                                                              // untouched by the rejects
  CHECK(c.call(HTTP_POST, "/config/mqtt") == 204 && config.mqtt.server[0] == '\0');                              // empty = reset

  // 7. Wi-Fi credentials: ssid/pass must fit the stored layout including the NUL
  CHECK(c.call(HTTP_POST, "/config/wifi", "ssid=Home%20Net", {{"pass", "correct horse"}}) == 204);
  CHECK(!strcmp(config.wifi.ssid, "Home Net") && !strcmp(config.wifi.pass, "correct horse") && resetWifiCalls == 1);
  CHECK(c.call(HTTP_POST, "/config/wifi", "ssid=" + std::string(32, 'a'), {{"pass", "x"}}) == 400);
  CHECK(c.call(HTTP_POST, "/config/wifi", "ssid=ok", {{"pass", std::string(63, 'p')}}) == 204);
  CHECK(c.call(HTTP_POST, "/config/wifi", "", {{"pass", "x"}}) == 400);
  CHECK(c.call(HTTP_POST, "/config/wifi", "ssid=ok&pass=hunter2") == 400 && strcmp(config.wifi.pass, "hunter2") != 0);  // secrets must be encrypted
  CHECK(!strcmp(config.wifi.ssid, "ok"));

  // 8. sensor config: malformed calibration data used to hit assert() and leave config half-written
  const SENSOR before = config.sensor;
  CHECK(c.call(HTTP_POST, "/config/sensor", "sensor=PT1000&eich=25") == 400);            // no resistance
  CHECK(config.sensor == before);
  CHECK(c.call(HTTP_POST, "/config/sensor", "sensor=PT1000") == 200 && config.sensor == SENSOR::PT1000);
  CHECK(c.call(HTTP_POST, "/config/sensor", "sensor=nonsense") == 200 && config.sensor == SENSOR::UNKNOWN);
  CHECK(std::isnan(config.eich.beta));                                                  // not uninitialised garbage

  // 9. brute force: five bad signatures lock the API, even for a correct client
  for (int i = 0; i < 5; i++) server.request(HTTP_POST, "/control", "enabled=false", "STC n=" + c.nonce() + ",m=" + std::string(64, '0'));
  CHECK(c.call(HTTP_GET, "/debug/query") == 429 && server.responseHeaders.count("Retry-After"));
  CHECK(server.request(HTTP_GET, "/auth/nonce") == 403);
  shimMillis += stc::LOCK_BASE_MS + 1;
  CHECK(c.call(HTTP_GET, "/debug/query") == 200);

  // 10. nothing sensitive was ever printed
  CHECK(Serial.log.find("w0rd") == std::string::npos && Serial.log.find("lanpw") == std::string::npos &&
        Serial.log.find("correct horse") == std::string::npos && Serial.log.find(keyHex) == std::string::npos);

  // 11. re-pairing issues a different key and kills the old one
  openPairing(); CHECK(server.request(HTTP_POST, "/pair/begin") == 200);
  const std::string key2 = server.responseBody.substr(4);
  CHECK(key2 != keyHex);
  CHECK(c.call(HTTP_GET, "/debug/query") == 401);                                       // old key
  c.setKey(key2); CHECK(c.call(HTTP_GET, "/debug/query") == 200);

  printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
