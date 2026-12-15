#include <EEPROM.h>
#include <limits.h>

// factory state: all 0xFF bytes

void load() {
  EEPROM.begin(sizeof(config));
  EEPROM.get(0, config);
  EEPROM.end();

  if (config.wifi.ssid[0] == UCHAR_MAX) {
    config.wifi.ssid[0] = '\0';
  }

  if (config.wifi.pass[0] == UCHAR_MAX) {
    config.wifi.pass[0] = '\0';
  }

  if (isnan(config.adccal.slope)) {
    config.adccal.slope = 1.0;
  }

  if (isnan(config.adccal.offset)) {
    config.adccal.offset = 0.0;
  }

  if (config.enabled == UCHAR_MAX) {
    config.enabled = false;
  }

  if (isnan(config.noControlValue)) {
    config.noControlValue = 20 + KELVIN;
  }

  if (isnan(config.controlValue)) {
    config.controlValue = 20 + KELVIN;
  }

  if (isnan(config.nightValue)) {
    config.nightValue = 17 + KELVIN;
  }

  if (isnan(config.slope)) {
    config.slope = 1.4;
  }

  if (config.weekly[0] == UCHAR_MAX) {
    for (size_t i = 0; i < sizeof(config.weekly); i++) {
      config.weekly[i] = false;
    }
  }

  if (config.nightly[0] == UCHAR_MAX) {
    for (size_t i = 0; i < sizeof(config.nightly); i++) {
      config.nightly[i] = false;
    }
  }

  if (config.mqtt.server[0] == UCHAR_MAX) {
    config.mqtt.server[0] = '\0';
    save(config.mqtt.server, sizeof(config.mqtt.server), "mqtt.bavartec.de");
  }

  if (config.mqtt.port == UINT_MAX) {
    config.mqtt.port = 8883;
  }

  if (config.mqtt.user[0] == UCHAR_MAX) {
    config.mqtt.user[0] = '\0';
  }

  if (config.mqtt.pass[0] == UCHAR_MAX) {
    config.mqtt.pass[0] = '\0';
  }

  // erased flash reads 0xFF, which is "not paired"
  if (config.auth.magic != AUTH_MAGIC) {
    config.auth.magic = 0;
    memset(config.auth.key, 0, sizeof(config.auth.key));
  }
}

// Inputs reach reconfig() from the local API and from MQTT, so every value is
// range-checked; a malformed message must never crash the controller.
constexpr double TEMP_MIN = -40 + KELVIN;
constexpr double TEMP_MAX = 60 + KELVIN;
constexpr double SLOPE_MIN = 0.1;
constexpr double SLOPE_MAX = 10;

boolean parseTemperature(const String &value, double &out) {
  const double t = value.toDouble();

  if (!(t >= TEMP_MIN && t <= TEMP_MAX)) { // also rejects NaN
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

    if (!(slope >= SLOPE_MIN && slope <= SLOPE_MAX)) return false;

    config.slope = slope;
  } else if (key.equals("weekly")) {
    if (!parseSchedule(value, config.weekly)) return false;
  } else if (key.equals("nightly")) {
    if (!parseSchedule(value, config.nightly)) return false;
  } else {
    return false;
  }

  Serial.print(F("config."));
  Serial.print(key);
  Serial.print(F(" = "));
  Serial.println(value);
  return true;
}

void save() {
  EEPROM.begin(sizeof(config));
  EEPROM.put(0, config);
  EEPROM.end();
}
