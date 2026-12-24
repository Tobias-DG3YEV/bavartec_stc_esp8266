#include <ESP8266httpUpdate.h>

#ifndef STC_VERSION
  #define STC_VERSION development
#endif

// Set by the release build: -DSTC_VERSION=2026-12-24-12-00 (docs/RELEASE.md)
#define STC_STRING_(x) #x
#define STC_STRING(x) STC_STRING_(x)

const char VERSION[] = STC_STRING(STC_VERSION);
char VERSION_DATA[20];

boolean updateSoon = false;

// Both images (firmware and data) must carry an RSA-2048/SHA-256 signature made
// with the private key that belongs to ota_public_key.h; see tools/sign_ota.sh.
// Without that file the firmware is built with updates disabled rather than with
// unsigned updates (EN 18031 SUM-2).
#if __has_include("ota_public_key.h")
  #include "ota_public_key.h"
  constexpr boolean otaEnabled = true;

BearSSL::PublicKey otaKey(OTA_PUBLIC_KEY);
BearSSL::HashSHA256 otaHash;
BearSSL::SigningVerifier otaVerifier(&otaKey);
#else
  #warning "ota_public_key.h is missing: this build cannot update itself. See docs/RELEASE.md"
  constexpr boolean otaEnabled = false;
#endif

void readDataVersion() {
  File versionFile = SPIFFS.open("/VERSION", "r");

  if (versionFile) {
    String versionString = versionFile.readString();
    versionString.trim();
    strlcpy(VERSION_DATA, versionString.c_str(), sizeof(VERSION_DATA));
    versionFile.close();
  }
}

void setupOTA() {
  readDataVersion();

#if __has_include("ota_public_key.h")
  Update.installSignature(&otaHash, &otaVerifier);
#endif

  ESPhttpUpdate.rebootOnUpdate(false);
}

// Three installations within a day: the server keeps offering the same image.
// Stop following it, so that the flash is not worn out.
boolean updateLooping() {
  const uint32_t now = time(nullptr);
  int recent = 0;

  for (const LogEntry &entry : config.log.entries) {
    recent += entry.event == EVENT::UPDATE_INSTALLED && now - entry.time < 24 * 3600;
  }

  return recent >= 3;
}

void loopOTA() {
  if (!otaEnabled || !wifiAsUsual() || !clockSet || numCerts <= 0) {
    return;
  }

  constexpr unsigned long HOUR = 3600UL * 1000;
  static boolean checked = false;
  static unsigned long lastChecked = 0;
  static unsigned long wait = 0;

  if (!checked && updateLooping()) {
    checked = true;
    lastChecked = millis();
    wait = 7 * 24 * HOUR;
  }

  if (!updateSoon && checked && millis() - lastChecked < wait) {
    return;
  }

  // a failed attempt is repeated after 6 hours, not after a week
  wait = updateNow() ? 7 * 24 * HOUR : 6 * HOUR;
  checked = true;
  lastChecked = millis();
  updateSoon = false;
}

// Returns false if the server could not be asked or an image was refused.
boolean updateNow() {
  if (mqttClient.connected()) {
    mqttClient.disconnect();
  }

  if (wifiClientSecure.connected()) {
    wifiClientSecure.stop();
  }

  if (wifiClientSecure.probeMaxFragmentLength("www.bavartec.de", 443, 1024)) {
    wifiClientSecure.setBufferSizes(1024, 1024);
  }

  Serial.print(F("Updating data: "));
  const HTTPUpdateResult data = logUpdate(ESPhttpUpdate.updateFS(wifiClientSecure, "https://www.bavartec.de/ota/stc-data", VERSION_DATA));

  // an image waiting in flash must be installed before the next one is written
  if (data != HTTP_UPDATE_OK) {
    Serial.print(F("Updating firmware: "));
    const HTTPUpdateResult firmware = logUpdate(ESPhttpUpdate.update(wifiClientSecure, "https://www.bavartec.de/ota/stc", VERSION));

    if (firmware != HTTP_UPDATE_OK) {
      return data == HTTP_UPDATE_NO_UPDATES && firmware == HTTP_UPDATE_NO_UPDATES;
    }
  }

  logEvent(EVENT::UPDATE_INSTALLED, 0);
  save();
  delay(100);
  ESP.restart();
  return true;
}

HTTPUpdateResult logUpdate(const HTTPUpdateResult result) {
  switch (result) {
    case HTTP_UPDATE_FAILED:
      Serial.printf_P(PSTR("failed (%d): %s\n"), ESPhttpUpdate.getLastError(), ESPhttpUpdate.getLastErrorString().c_str());

      if (Update.getError() == UPDATE_ERROR_SIGN) {
        logEvent(EVENT::UPDATE_REJECTED, 0);
        save();
      }

      break;

    case HTTP_UPDATE_NO_UPDATES:
      Serial.println(F("none"));
      break;

    case HTTP_UPDATE_OK:
      Serial.println(F("ok"));
      break;
  }

  return result;
}
