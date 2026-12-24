// The button, the pairing window and the temporary setup access point.
//
//   hold  3 s  opens the pairing window for 2 minutes. If the device is not on a
//              Wi-Fi network it also starts an open access point "STC-Setup-xxxx",
//              over which the app pairs and then sends the Wi-Fi credentials,
//              encrypted with the key it just agreed on.
//   hold 10 s  factory reset
//
// The access point has no password on purpose: a common default password protects
// nothing, and everything confidential is encrypted above the Wi-Fi layer. It only
// exists while somebody at the device asked for it.

// defined further down in the concatenated sketch (wifi.ino)
extern boolean wifiTrying;
extern wl_status_t wifiFailure;

constexpr unsigned long HOLD_SETUP_MS = 3000;
constexpr unsigned long HOLD_RESET_MS = 10000;
constexpr unsigned long PAIRING_WINDOW_MS = 120UL * 1000;
constexpr unsigned long SETUP_AP_MS = 300UL * 1000;
constexpr unsigned long SETUP_AP_GRACE_MS = 30UL * 1000;

boolean pairingOpen = false;
unsigned long pairingSince = 0;

boolean setupAPActive = false;
unsigned long setupAPSince = 0;
unsigned long setupAPLifetime = 0;

boolean setupBusy() {
  return pairingOpen || setupAPActive;
}

void openPairing() {
  pairingOpen = true;
  pairingSince = millis();
  Serial.println(F("setup: pairing window open"));

  if (setupAPActive) {
    setupAPSince = pairingSince; // asked for again: the five minutes start over
    setupAPLifetime = SETUP_AP_MS;
  } else if (WiFi.status() != WL_CONNECTED) {
    startSetupAP();
  }

  logEvent(EVENT::SETUP_OPENED, setupAPActive);
  save();
}

void closePairing() {
  pairingOpen = false;
  Serial.println(F("setup: pairing window closed"));
}

void startSetupAP() {
  uint8_t mac[6];
  WiFi.macAddress(mac);

  char ssid[20];
  snprintf_P(ssid, sizeof(ssid), PSTR("STC-Setup-%02X%02X"), mac[4], mac[5]);

  WiFi.disconnect();
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));

  if (!WiFi.softAP(ssid, nullptr, 1, 0, 2)) {
    Serial.println(F("setup: access point failed"));
    WiFi.mode(WIFI_STA);
    return;
  }

  // the station stays quiet until the app sends credentials
  wifiTrying = false;
  wifiFailure = WL_IDLE_STATUS;

  setupAPActive = true;
  setupAPSince = millis();
  setupAPLifetime = SETUP_AP_MS;
  Serial.print(F("setup: access point "));
  Serial.println(ssid);
}

void stopSetupAP() {
  setupAPActive = false;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);

  if (WiFi.status() != WL_CONNECTED) {
    resetWifi();
  }

  Serial.println(F("setup: access point closed"));
}

// Leaves the app time to read the result before its network disappears.
void setupAPConnected() {
  if (setupAPActive && millis() - setupAPSince + SETUP_AP_GRACE_MS < setupAPLifetime) {
    setupAPLifetime = millis() - setupAPSince + SETUP_AP_GRACE_MS;
  }
}

void loopSetup() {
  if (pressTime >= HOLD_RESET_MS) {
    factoryReset();
  } else if (pressTime >= HOLD_SETUP_MS) {
    openPairing();
  }

  if (pairingOpen && millis() - pairingSince >= PAIRING_WINDOW_MS) {
    closePairing();
  }

  if (setupAPActive && millis() - setupAPSince >= setupAPLifetime) {
    stopSetupAP();
  }

  // overrides what loopWiFi() set in this iteration
  if (holdTime >= HOLD_RESET_MS) {
    statusLED = 0x20;
  } else if (holdTime >= HOLD_SETUP_MS || pairingOpen) {
    statusLED = 0x80;
  } else if (setupAPActive) {
    statusLED = 0x100;
  }
}
