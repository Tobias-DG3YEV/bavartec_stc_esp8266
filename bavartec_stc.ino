#include <assert.h>
#include <memory>
#include <stddef.h>
#include <ESP8266httpUpdate.h>

#include "types.h"

constexpr double KELVIN = 273.15;

Config config;
boolean clockSet = false;

// Number as text. The buffer fits any double with %.4f that the firmware can
// produce; larger ones are cut off instead of overwriting the stack.
String to_string(const double value, const char format[]) {
  char numstr[32];
  snprintf(numstr, sizeof(numstr), format, value);
  return numstr;
}

// Hour of the week in local time, 0 = Monday 00:00, as shown in the app.
int weekHour() {
  if (!clockSet) {
    return -1;
  }

  const time_t now = time(nullptr);
  const tm* timeinfo = localtime(&now);
  return (timeinfo->tm_wday + 6) % 7 * 24 + timeinfo->tm_hour;
}

void setup() {
  setupGPIO();

  Serial.begin(115200);
  Serial.println();
  Serial.println();

  load();

  setupWiFi();
  setupServer();
  setupCert();
  setupOTA();
  setupMQTT();

  Serial.println(F("setup done"));

  schedule(false);
}

void loop() {
  loopGPIO();
  loopWiFi();
  loopSetup();
  loopClock();
  loopServer();
  loopOTA();
  loopMQTT();
  loopSerial();
  loopAuth();

  schedule(false);
}

void schedule(const boolean longer) {
  // seems to help with scheduling
  delay(longer ? 200 : 8);
}
