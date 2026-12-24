#include <ESP8266WebServer.h>

ESP8266WebServer server(80);

// Registers a handler that only runs for calls from a paired app. It must answer
// with reply() exactly once.
void onSecure(const char* uri, void (*handler)()) {
  server.on(uri, HTTP_POST, [handler]() {
    if (authorize()) {
      handler();
      authBody = "";
    }
  });
}

void setupServer() {
  setupAuth();

  onSecure("/config/input", handleConfigInput);
  onSecure("/config/mqtt", handleConfigMQTT);
  onSecure("/config/sensor", handleConfigSensor);
  onSecure("/config/wifi", handleConfigWifi);
  onSecure("/control", handleControl);
  onSecure("/debug/listen", handleListen);
  onSecure("/debug/query", handleQuery);
  onSecure("/factory-reset", handleFactoryReset);
  onSecure("/log", handleLog);
  onSecure("/pair/forget", handlePairForget);
  onSecure("/restart", handleRestart);
  onSecure("/update", handleUpdate);
  onSecure("/wifi/scan", handleWifiScan);
  onSecure("/wifi/status", handleWifiStatus);

  server.begin();
}

void loopServer() {
  server.handleClient();
}

void flushServer() {
  server.client().flush();
  schedule(true);
}

void handleConfigInput() {
  const String typeArg = authArg("type");

  if (typeArg.length() == 0) {
    String text = "type=";
    text += inputTypeName(INPUT_TYPE::P10);

    reply(200, text);
    return;
  }

  const INPUT_TYPE type = inputTypeByName(typeArg.c_str());

  if (type == INPUT_TYPE::UNKNOWN) {
    handleBadRequest();
    return;
  }

  const boolean relayChanged = setActive(true);

  double reading, voltage, resistance;
  sensorRead(type, reading, voltage, resistance);

  if (relayChanged) {
    setActive(false);
  }

  String text = "value=";
  text += to_string(resistance, "%.2f");
  text += "&type=";
  text += inputTypeName(configInput(type, resistance));

  for (uint8_t i = 0; i <= lastSensor; i++) {
    const SENSOR sensor = static_cast<SENSOR>(i);
    const double temperature = toTemperature(sensor, eichSensor(sensor), resistance);
    text += "&";
    text += sensorName(sensor);
    text += "=";
    text += to_string(temperature, "%.2f");
  }

  reply(200, text);
}

void handleBadRequest() {
  reply(400, F("invalid"));
}

// Secret field of the call. Unlike authArg() the copy can be erased.
boolean authSecret(const char* name, char* out, const size_t size) {
  return stc::formGet(authBody.c_str(), name, out, size);
}

void handleConfigMQTT() {
  const String serverArg = authArg("server");
  const String portArg = authArg("port");
  const String userArg = authArg("user");

  char pass[sizeof(config.mqtt.pass)];
  const boolean hasPass = authSecret("pass", pass, sizeof(pass));

  // an empty form means: forget the broker and the account
  if (authBody.length() == 0) {
    pass[0] = '\0';
  } else {
    const long port = portArg.toInt();

    if (!hasPass || !validHostname(serverArg) || port < 1 || port > 65535 || userArg.length() == 0 || userArg.length() >= sizeof(config.mqtt.user)
        || strpbrk(userArg.c_str(), "/+#") || !mqttTransportAllowed(serverArg, static_cast<uint16_t>(port))) {
      stc::wipe(pass, sizeof(pass));
      handleBadRequest();
      return;
    }
  }

  config.mqtt = MQTTConfig(serverArg, portArg, userArg, "");
  strlcpy(config.mqtt.pass, pass, sizeof(config.mqtt.pass));
  stc::wipe(pass, sizeof(pass));
  logEvent(EVENT::MQTT_CHANGED, 0);
  save();

  reply(204);
  flushServer();

  resetMQTT();
}

void handleConfigSensor() {
  const String sensorArg = authArg("sensor");
  const String eichArg = authArg("eich");

  // work on copies: the live config must not change if the input is malformed
  const SENSOR sensor = sensorByName(sensorArg.c_str());
  Eich eich = eichSensor(sensor);

  if (sensor == SENSOR::UNKNOWN && !sensorArg.equals("UNKNOWN")) {
    handleBadRequest();
    return;
  }

  const double nominal = eich.beta;

  double acc = eich.beta;
  double count = 1;

  int index = 0;

  while (index < static_cast<int>(eichArg.length())) {
    const int delimiter0 = eichArg.indexOf(' ', index);

    if (delimiter0 <= index) {
      handleBadRequest();
      return;
    }

    int delimiter1 = eichArg.indexOf(' ', delimiter0 + 1);

    if (delimiter1 < 0) {
      delimiter1 = eichArg.length();
    }

    const double t = eichArg.substring(index, delimiter0).toDouble();
    const double r = eichArg.substring(delimiter0 + 1, delimiter1).toDouble();

    double weight;
    const double beta = calcBeta(sensor, t, r, weight);

    if (!isnan(beta) && weight >= 1) {
      acc += beta * weight;
      count += weight;
    }

    index = delimiter1 + 1;
  }

  eich.beta = acc / count;

  // measuring points that turn the characteristic curve upside down are typing errors
  if (sensor != SENSOR::UNKNOWN && !inRange(eich.beta / nominal, 0.5, 2)) {
    handleBadRequest();
    return;
  }

  config.sensor = sensor;
  config.eich = eich;
  logEvent(EVENT::SENSOR_CHANGED, static_cast<uint8_t>(sensor));
  save();

  checkSoon = true;
  reply(200, inputTypeName(typeInput(config.sensor)));
}

void handleConfigWifi() {
  const String ssidArg = authArg("ssid");

  char pass[sizeof(config.wifi.pass)];
  const boolean hasPass = authSecret("pass", pass, sizeof(pass));

  // ssid[32] in the stored layout must keep its terminating NUL
  if (ssidArg.length() == 0 || ssidArg.length() >= sizeof(config.wifi.ssid) || !hasPass) {
    stc::wipe(pass, sizeof(pass));
    handleBadRequest();
    return;
  }

  config.wifi = WifiConfig(ssidArg, "");
  strlcpy(config.wifi.pass, pass, sizeof(config.wifi.pass));
  stc::wipe(pass, sizeof(pass));
  logEvent(EVENT::WIFI_CHANGED, 0);
  save();

  reply(204);
  flushServer();

  resetWifi();
}

void handleWifiStatus() {
  String text = F("state=");
  text += wifiState();

  if (WiFi.status() == WL_CONNECTED) {
    text += F("&ip=");
    text += WiFi.localIP().toString();
  }

  reply(200, text);
}

// Percent-encodes a value for a form.
String formEncode(const String &value) {
  String out;

  for (size_t i = 0; i < value.length(); i++) {
    const char c = value.charAt(i);

    if (isalnum(c) || c == '-' || c == '_' || c == '.') {
      out += c;
    } else {
      char hex[4];
      snprintf(hex, sizeof(hex), "%%%02X", static_cast<uint8_t>(c));
      out += hex;
    }
  }

  return out;
}

// The networks the device itself can see, so that the app needs no location
// permission. The first call starts the scan, later ones return
// "n=<count>&s0=<ssid>&r0=<dBm>&e0=<0|1>&s1=..."
void handleWifiScan() {
  const int count = WiFi.scanComplete();

  if (count == WIFI_SCAN_FAILED) {
    WiFi.scanNetworks(true);
  }

  if (count < 0) {
    reply(200, F("state=scanning"));
    return;
  }

  const int shown = min(count, 24);
  String text = F("n=");
  text += shown;

  for (int i = 0; i < shown; i++) {
    text += "&s";
    text += i;
    text += '=';
    text += formEncode(WiFi.SSID(i));
    text += "&r";
    text += i;
    text += '=';
    text += WiFi.RSSI(i);
    text += "&e";
    text += i;
    text += '=';
    text += WiFi.encryptionType(i) == ENC_TYPE_NONE ? "0" : "1";
  }

  WiFi.scanDelete();
  reply(200, text);
}

void handlePairForget() {
  // all=1: every other phone too, for a lost one
  if (authArg("all").equals("1")) {
    memset(&config.auth, 0, sizeof(config.auth));
  } else {
    config.auth.used &= ~(1 << authSlot);
    memset(config.auth.key[authSlot], 0, sizeof(config.auth.key[authSlot]));
  }

  storeAuth();
  logEvent(EVENT::UNPAIRED, authSlot);
  save();

  reply(204); // the key for this reply was derived when the call came in
}

void handleFactoryReset() {
  reply(204);
  flushServer();

  factoryReset();
}

void handleLog() {
  reply(200, logText());
}

boolean controlRejected = false;

void applyControlArg(const String& key, const String& value) {
  if (value.length() && !reconfig(key, value)) {
    controlRejected = true;
  }
}

void handleControl() {
  // all or nothing: a request with one bad value changes nothing
  static Config backup;
  backup = config;

  controlRejected = false;
  forEachAuthArg(applyControlArg);

  if (controlRejected) {
    config = backup;
    applyTimeZone();
    handleBadRequest();
    return;
  }

  checkSoon = true;
  save();
  reply(204);
}

void handleListen() {
  checkSoon = true;

  String text = "sensorReading=";
  text += to_string(sensorReading, "%.4f");
  text += "&sensorVoltage=";
  text += to_string(sensorVoltage, "%.3f");
  text += "&sensorResistance=";
  text += to_string(sensorResistance, "%.2f");
  text += "&sensorTemperature=";
  text += to_string(sensorTemperature, "%.2f");
  text += "&controlTemperature=";
  text += to_string(controlTemperature, "%.2f");
  text += "&controlResistance=";
  text += to_string(controlResistance, "%.2f");
  text += "&controlFrequency1=";
  text += to_string(controlFrequency1, "%.4f");
  text += "&controlFrequency2=";
  text += to_string(controlFrequency2, "%.4f");
  text += "&controlFrequency3=";
  text += to_string(controlFrequency3, "%.4f");
  reply(200, text);
}

void handleQuery() {
  String text = "macSTA=";
  text += WiFi.macAddress().c_str();
  text += "&macAP=";
  text += WiFi.softAPmacAddress().c_str();
  text += "&version=";
  text += VERSION;
  text += "&version-data=";
  text += VERSION_DATA;
  text += "&adccal.slope=";
  text += to_string(config.adccal.slope, "%.4f");
  text += "&adccal.offset=";
  text += to_string(config.adccal.offset, "%.4f");
  text += "&sensor=";
  text += sensorName(config.sensor);
  text += "&enabled=";
  text += config.enabled ? "true" : "false";
  text += "&noControlValue=";
  text += to_string(config.noControlValue, "%.2f");
  text += "&controlValue=";
  text += to_string(config.controlValue, "%.2f");
  text += "&nightValue=";
  text += to_string(config.nightValue, "%.2f");
  text += "&slope=";
  text += to_string(config.slope, "%.2f");
  text += "&tz=";
  text += formEncode(config.tz);
  text += "&pairs=";
  text += __builtin_popcount(config.auth.used);
  text += "&mqtt.server=";
  text += config.mqtt.server;
  text += "&mqtt.port=";
  text += config.mqtt.port;
  text += "&mqtt.user=";
  text += formEncode(config.mqtt.user);
  reply(200, text);
}

void handleRestart() {
  reply(204);
  flushServer();

  ESP.restart();
}

void handleUpdate() {
  if (!otaEnabled) {
    reply(501, F("updates disabled in this build"));
    return;
  }

  updateSoon = true;
  reply(204);
}
