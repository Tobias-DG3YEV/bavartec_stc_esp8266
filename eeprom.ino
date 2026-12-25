#include <EEPROM.h>
#include <limits.h>

// factory state: all 0xFF bytes

void load() {
  EEPROM.begin(sizeof(config));
  EEPROM.get(0, config);
  EEPROM.end();

  sanitize();
}

// Limits for values that arrive from the app, from MQTT, or from flash.
constexpr double TEMP_MIN = -40 + KELVIN;
constexpr double TEMP_MAX = 60 + KELVIN;
constexpr double SLOPE_MIN = 0.1;
constexpr double SLOPE_MAX = 10;

const char DEFAULT_TZ[] = "CET-1CEST,M3.5.0,M10.5.0/3";

boolean inRange(const double value, const double low, const double high) {
  return value >= low && value <= high; // false for NaN
}

// An erased string reads 0xFF. The last byte is always forced to NUL, so a
// corrupted sector cannot produce an endless string.
void sanitizeText(char text[], const size_t size) {
  text[size - 1] = '\0';

  if (static_cast<uint8_t>(text[0]) == UCHAR_MAX) {
    text[0] = '\0';
  }
}

void sanitizeSchedule(unsigned char (&hours)[168]) {
  for (size_t i = 0; i < sizeof(hours); i++) {
    if (hours[i] > 1) {
      memset(hours, 0, sizeof(hours));
      return;
    }
  }
}

void sanitize() {
  sanitizeText(config.wifi.ssid, sizeof(config.wifi.ssid));
  sanitizeText(config.wifi.pass, sizeof(config.wifi.pass));

  if (!isfinite(config.adccal.slope) || !isfinite(config.adccal.offset)) {
    config.adccal = AdcCal(1.0, 0.0);
  }

  if (static_cast<uint8_t>(config.sensor) > lastSensor) {
    config.sensor = SENSOR::UNKNOWN;
  }

  if (config.sensor != SENSOR::UNKNOWN && !(isfinite(config.eich.beta) && isfinite(config.eich.r0) && isfinite(config.eich.t0))) {
    config.eich = eichSensor(config.sensor);
  }

  if (config.enabled > 1) {
    config.enabled = false;
  }

  if (!inRange(config.noControlValue, TEMP_MIN, TEMP_MAX)) {
    config.noControlValue = 20 + KELVIN;
  }

  if (!inRange(config.controlValue, TEMP_MIN, TEMP_MAX)) {
    config.controlValue = 20 + KELVIN;
  }

  if (!inRange(config.nightValue, TEMP_MIN, TEMP_MAX)) {
    config.nightValue = 17 + KELVIN;
  }

  if (!inRange(config.slope, SLOPE_MIN, SLOPE_MAX)) {
    config.slope = 1.4;
  }

  sanitizeSchedule(config.weekly);
  sanitizeSchedule(config.nightly);

  // The first server is switched off. Whoever gets hold of its name must not get the
  // login of a box, let alone control over it.
  if (static_cast<uint8_t>(config.mqtt.server[0]) == UCHAR_MAX || strncmp(config.mqtt.server, "mqtt.bavartec.de", sizeof(config.mqtt.server)) == 0) {
    config.mqtt = MQTTConfig("mqtt.cartain.de", "8883", "", "");
  }

  if (config.mqtt.port == 0 || config.mqtt.port == USHRT_MAX) {
    config.mqtt.port = 8883;
  }

  sanitizeText(config.mqtt.server, sizeof(config.mqtt.server));
  sanitizeText(config.mqtt.user, sizeof(config.mqtt.user));
  sanitizeText(config.mqtt.pass, sizeof(config.mqtt.pass));

  if (config.auth.magic != AUTH_MAGIC || config.auth.check != authCheck()) {
    memset(&config.auth, 0, sizeof(config.auth)); // fail closed: not paired
  }

  sanitizeText(config.tz, sizeof(config.tz));

  if (!validTimeZone(config.tz)) {
    save(config.tz, sizeof(config.tz), DEFAULT_TZ);
  }

  if (config.log.magic != AUTH_MAGIC) {
    memset(&config.log, 0, sizeof(config.log));
  }
}

// POSIX TZ string, e.g. "CET-1CEST,M3.5.0,M10.5.0/3" or "<+03>-3"
boolean validTimeZone(const String &tz) {
  if (tz.length() < 4 || tz.length() >= sizeof(config.tz)) {
    return false;
  }

  for (size_t i = 0; i < tz.length(); i++) {
    if (!isalnum(tz.charAt(i)) && !strchr("<>+-,./:", tz.charAt(i))) {
      return false;
    }
  }

  return isalpha(tz.charAt(0)) || tz.charAt(0) == '<';
}

// Deletes everything the user or the network gave the device. The ADC
// calibration is a property of the board and stays.
void factoryReset() {
  Serial.println(F("factory reset"));

  const AdcCal adccal = config.adccal;
  memset(static_cast<void*>(&config), UCHAR_MAX, sizeof(config));
  config.adccal = adccal;
  sanitize();
  logEvent(EVENT::FACTORY_RESET, 0);
  save();

  // older firmware let the SDK keep a second copy of the Wi-Fi credentials
  WiFi.disconnect(true);
  ESP.eraseConfig();
  delay(100);
  ESP.restart();
}

// Inputs reach reconfig() from the local API and from MQTT, so every value is
// range-checked; a malformed message must never crash the controller.
boolean parseTemperature(const String &value, double &out) {
  const double t = value.toDouble();

  if (!inRange(t, TEMP_MIN, TEMP_MAX)) {
    return false;
  }

  out = t;
  return true;
}

boolean parseSchedule(const String &value, unsigned char (&out)[168]) {
  if (value.length() != sizeof(out)) {
    return false;
  }

  for (size_t i = 0; i < sizeof(out); i++) {
    const char c = value.charAt(i);

    if (c != '0' && c != '1') {
      return false;
    }
  }

  for (size_t i = 0; i < sizeof(out); i++) {
    out[i] = value.charAt(i) == '1';
  }

  return true;
}

boolean reconfig(const String &key, const String &value) {
  double t;

  if (key.equals("enabled")) {
    if (value.equals("true")) {
      config.enabled = true;
    } else if (value.equals("false")) {
      config.enabled = false;
    } else {
      return false;
    }
  } else if (key.equals("noControlValue")) {
    if (!parseTemperature(value, t)) return false;
    config.noControlValue = t;
  } else if (key.equals("controlValue")) {
    if (!parseTemperature(value, t)) return false;
    config.controlValue = t;
  } else if (key.equals("nightValue")) {
    if (!parseTemperature(value, t)) return false;
    config.nightValue = t;
  } else if (key.equals("slope")) {
    const double slope = value.toDouble();

    if (!inRange(slope, SLOPE_MIN, SLOPE_MAX)) return false;

    config.slope = slope;
  } else if (key.equals("weekly")) {
    if (!parseSchedule(value, config.weekly)) return false;
  } else if (key.equals("nightly")) {
    if (!parseSchedule(value, config.nightly)) return false;
  } else if (key.equals("tz")) {
    if (!validTimeZone(value)) return false;
    save(config.tz, sizeof(config.tz), value);
    applyTimeZone();
  } else {
    return false;
  }

  return true;
}

// EEPROM.put() marks the sector dirty only if something changed, so saving
// unchanged settings (retained MQTT messages!) does not wear the flash.
void save() {
  EEPROM.begin(sizeof(config));
  EEPROM.put(0, config);
  EEPROM.end();
}
