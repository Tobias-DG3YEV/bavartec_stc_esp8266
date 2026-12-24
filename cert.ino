#include <CertStoreBearSSL.h>
#include <time.h>
#include <FS.h>

BearSSL::CertStore certStore;
int numCerts = 0;

// heavy object, pre-allocate
BearSSL::WiFiClientSecure wifiClientSecure;

// 2025-01-01; anything earlier means NTP has not answered yet
constexpr time_t CLOCK_VALID = 1735689600;

void applyTimeZone() {
  setenv("TZ", config.tz, 1);
  tzset();
}

void setupClock() {
  configTime(config.tz, "pool.ntp.org", "time.nist.gov");
}

// SNTP runs in the background, so nothing ever waits for the network here. The
// schedule and X.509 validation both need the clock.
void loopClock() {
  if (!clockSet && time(nullptr) >= CLOCK_VALID) {
    clockSet = true;
    const time_t now = time(nullptr);
    Serial.print(F("clock set: "));
    Serial.print(ctime(&now));
  }
}

void setupCert() {
  setupClock();

  SPIFFS.begin();

  numCerts = certStore.initCertStore(SPIFFS, PSTR("/certs.idx"), PSTR("/certs.ar"));
  Serial.print(F("Number of CA certs read: "));
  Serial.println(numCerts);

  if (numCerts <= 0) {
    Serial.println(F("No certs found. Run certs-from-mozilla.py and upload the SPIFFS directory."));
  }

  wifiClientSecure.setCertStore(&certStore);
}
