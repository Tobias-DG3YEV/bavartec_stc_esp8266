#include <ESP8266mDNS.h>

const __FlashStringHelper* statusName(const wl_status_t status) {
  switch (status) {
    case WL_IDLE_STATUS: return F("WL_IDLE_STATUS");
    case WL_NO_SSID_AVAIL: return F("WL_NO_SSID_AVAIL");
    case WL_SCAN_COMPLETED: return F("WL_SCAN_COMPLETED");
    case WL_CONNECTED: return F("WL_CONNECTED");
    case WL_CONNECT_FAILED: return F("WL_CONNECT_FAILED");
    case WL_WRONG_PASSWORD: return F("WL_WRONG_PASSWORD");
    case WL_CONNECTION_LOST: return F("WL_CONNECTION_LOST");
    case WL_DISCONNECTED: return F("WL_DISCONNECTED");
  }

  return F("WL_UNKNOWN");
}

const char HOSTNAME[] = "smart-thermo-control";

int wifiRetryCount = 0;
unsigned long wifiRetryWait = 0;

// Set while the app waits for the outcome of new credentials in setup mode.
boolean wifiTrying = false;
unsigned long wifiTryingSince = 0;
wl_status_t wifiFailure = WL_IDLE_STATUS;

const __FlashStringHelper* wifiState() {
  if (WiFi.status() == WL_CONNECTED) {
    return F("connected");
  }

  if (config.wifi.ssid[0] == '\0') {
    return F("idle");
  }

  if (wifiTrying) {
    return F("connecting");
  }

  switch (wifiFailure) {
    case WL_IDLE_STATUS: return F("idle");
    case WL_NO_SSID_AVAIL: return F("notfound");
    default: return F("refused");
  }
}

// For everything that may block the loop: not while the app is talking to us
boolean wifiAsUsual() {
  return WiFi.status() == WL_CONNECTED && !setupBusy();
}

void resetWifi() {
  wifiTrying = true;
  wifiTryingSince = millis();
  wifiRetryCount = 0;
  wifiRetryWait = 0;
  WiFi.disconnect();
  schedule(true);
}

void setupWiFi() {
  WiFi.persistent(false);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);

  // reset to healthy state
  WiFi.disconnect();
  WiFi.mode(WIFI_OFF);
  WiFi.mode(WIFI_STA);
  schedule(false);

  setupMDNS();
}

boolean setupMDNS() {
  if (!MDNS.begin(HOSTNAME)) {
    Serial.println(F("MDNS setup failed"));
    return false;
  }

  MDNS.addService("http", "tcp", 80);
  return true;
}

void loopWiFi() {
  loopSTA();

  const wl_status_t status = WiFi.status();

  if (status == WL_CONNECTED) {
    statusLED = ULONG_MAX;
  } else if (status == WL_DISCONNECTED) {
    statusLED = 0x200;
  } else {
    statusLED = 0x0;
  }

  if (WiFi.isConnected()) {
    MDNS.update();
  }
}

// In setup mode a failure is final until the app sends other credentials: more
// attempts would keep pulling the access point off its channel.
void stopTrying(const wl_status_t why) {
  wifiTrying = false;
  wifiFailure = why;
  WiFi.disconnect();
}

void loopSTA() {
  static wl_status_t lastStatus = WL_IDLE_STATUS;
  static unsigned long lastConnect = 0;

  const wl_status_t status = WiFi.status();
  const unsigned long time = millis();

  if (lastStatus != status) {
    Serial.println(statusName(status));

    if (lastStatus == WL_DISCONNECTED) {
      lastConnect = time;
    }

    if (status == WL_CONNECTED) {
      const IPAddress ip = WiFi.localIP();
      Serial.print(F("local station IP: "));
      Serial.println(ip);

      wifiRetryCount = 0;
      wifiRetryWait = 0;
      setupAPConnected();
    } else if (setupAPActive && (status == WL_NO_SSID_AVAIL || status == WL_WRONG_PASSWORD || status == WL_CONNECT_FAILED)) {
      stopTrying(status);
    } else if (status == WL_NO_SSID_AVAIL) {
      wifiRetryCount = 0;
      wifiRetryWait = 1 << 16;
    }
  }

  lastStatus = status;

  // some routers never answer a wrong password at all
  if (setupAPActive && wifiTrying && status != WL_CONNECTED && time - wifiTryingSince >= 30 * 1000) {
    stopTrying(WL_CONNECT_FAILED);
    return;
  }

  if (config.wifi.ssid[0] == '\0' || status == WL_CONNECTED || status == WL_DISCONNECTED) {
    return;
  }

  if ((setupAPActive && !wifiTrying) || (wifiRetryWait && time - lastConnect < wifiRetryWait)) {
    return;
  }

  Serial.println(F("Connecting to WiFi"));

  // switching the station off as well would also drop the setup access point's clients
  WiFi.disconnect(!setupAPActive);
  schedule(true);

  WiFi.hostname(HOSTNAME);
  WiFi.begin(config.wifi.ssid, config.wifi.pass);
  schedule(false);

  // randomized truncated binary exponential backoff
  wifiRetryWait = 1 << (10 + min(wifiRetryCount, 5));
  wifiRetryWait += RANDOM_REG32 % wifiRetryWait;
  wifiRetryCount++;
}
