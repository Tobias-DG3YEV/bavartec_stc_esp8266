#include <ESP8266WebServer.h>

ESP8266WebServer server(80);

// Registers a handler that only runs for correctly signed requests.
void onSecure(const char* uri, void (*handler)()) {
  server.on(uri, [handler]() {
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
  onSecure("/restart", handleRestart);
  onSecure("/update", handleUpdate);

  server.on("/generate_204", handleGenerate204);
  server.begin();
}

void loopServer() {
  server.handleClient();
}

void flushServer() {
  server.client().flush();
  schedule(true);
}

void handleGenerate204() {
  server.send(204);
}

void handleConfigInput() {
  const String typeArg = authArg("type");

  if (typeArg.length() == 0) {
    String text = "type=";
    text += inputTypeName(INPUT_TYPE::P10);

    server.send(200, "text/plain", text.c_str());
    return;
  }

  const INPUT_TYPE type = inputTypeByName(typeArg.c_str());

  const boolean relayChanged = setActive(true);

  double reading, voltage, resistance;
  sensorRead(type, reading, voltage, resistance);

  if (relayChanged) {
    setActive(false);
  }

  String text = "value=";
  text += to_string(resistance, 10, "%.2f");
  text += "&type=";
  text += inputTypeName(configInput(type, resistance));

  for (uint8_t i = 0; i <= lastSensor; i++) {
    const SENSOR sensor = static_cast<SENSOR>(i);
    const double temperature = toTemperature(sensor, eichSensor(sensor), resistance);
    text += "&";
    text += sensorName(sensor);
    text += "=";
    text += to_string(temperature, 7, "%.2f");
  }

  server.send(200, "text/plain", text.c_str());
}

void handleBadRequest() {
  server.send(400, "text/plain", "invalid");
}

void handleConfigMQTT() {
  const String serverArg = authArg("server");
  const String portArg = authArg("port");
  const String userArg = authArg("user");

  char pass[stc::SECRET_MAX + 1];
  const boolean hasPass = authSecret("pass", pass, sizeof(pass));

  // no fields at all: forget the broker (app "reset")
  const boolean reset = serverArg.length() == 0 && portArg.length() == 0 && userArg.length() == 0 && !hasPass;

  if (!reset) {
    const long port = portArg.toInt();

    if (!hasPass || !validHostname(serverArg) || port < 1 || port > 65535 || userArg.length() >= sizeof(config.mqtt.user) || !mqttTransportAllowed(serverArg, static_cast<uint16_t>(port))) {
      stc::wipe(pass, sizeof(pass));
      handleBadRequest();
      return;
    }
  } else {
    pass[0] = '\0';
  }

  config.mqtt = MQTTConfig(serverArg, portArg, userArg, String(pass));
  stc::wipe(pass, sizeof(pass));
  save();

  server.send(204);
  flushServer();

  resetMQTT();
}

void handleConfigSensor() {
  const String sensorArg = authArg("sensor");
  const String eichArg = authArg("eich");

  // work on copies: the live config must not change if the input is malformed
  const SENSOR sensor = sensorByName(sensorArg.c_str());
  Eich eich = eichSensor(sensor);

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
  config.sensor = sensor;
  config.eich = eich;
  save();

  checkSoon = true;

  const String text = inputTypeName(typeInput(config.sensor));
  server.send(200, "text/plain", text.c_str());
}

void handleConfigWifi() {
  const String ssidArg = authArg("ssid");

  char pass[stc::SECRET_MAX + 1];
  const boolean hasPass = authSecret("pass", pass, sizeof(pass));

  // ssid[32] and pass[64] in the stored layout must keep their terminating NUL
  if (ssidArg.length() == 0 || ssidArg.length() >= sizeof(config.wifi.ssid) || !hasPass || strlen(pass) >= sizeof(config.wifi.pass)) {
    stc::wipe(pass, sizeof(pass));
    handleBadRequest();
    return;
  }

  config.wifi = WifiConfig(ssidArg, String(pass));
  stc::wipe(pass, sizeof(pass));
  save();

  server.send(204);
  flushServer();

  resetWifi();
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
    handleBadRequest();
    return;
  }

  checkSoon = true;
  save();
  server.send(204);
}

void handleListen() {
  checkSoon = true;

  String text = "sensorReading=";
  text += to_string(sensorReading, 7, "%.4f");
  text += "&sensorVoltage=";
  text += to_string(sensorVoltage, 6, "%.3f");
  text += "&sensorResistance=";
  text += to_string(sensorResistance, 10, "%.2f");
  text += "&sensorTemperature=";
  text += to_string(sensorTemperature, 7, "%.2f");
  text += "&controlTemperature=";
  text += to_string(controlTemperature, 7, "%.2f");
  text += "&controlResistance=";
  text += to_string(controlResistance, 10, "%.2f");
  text += "&controlFrequency1=";
  text += to_string(controlFrequency1, 7, "%.4f");
  text += "&controlFrequency2=";
  text += to_string(controlFrequency2, 7, "%.4f");
  text += "&controlFrequency3=";
  text += to_string(controlFrequency3, 7, "%.4f");
  server.send(200, "text/plain", text.c_str());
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
  text += to_string(config.adccal.slope, 7, "%.4f");
  text += "&adccal.offset=";
  text += to_string(config.adccal.offset, 8, "%.4f");
  text += "&sensor=";
  text += sensorName(config.sensor);
  text += "&enabled=";
  text += config.enabled ? "true" : "false";
  text += "&noControlValue=";
  text += to_string(config.noControlValue, 7, "%.2f");
  text += "&controlValue=";
  text += to_string(config.controlValue, 7, "%.2f");
  text += "&nightValue=";
  text += to_string(config.nightValue, 7, "%.2f");
  text += "&slope=";
  text += to_string(config.slope, 5, "%.2f");
  text += "&mqtt.server=";
  text += config.mqtt.server;
  text += "&mqtt.port=";
  text += config.mqtt.port;
  text += "&mqtt.user=";
  text += config.mqtt.user;
  server.send(200, "text/plain", text.c_str());
}

void handleRestart() {
  server.send(204);
  flushServer();

  ESP.restart();
}

void handleUpdate() {
  updateSoon = true;
  server.send(204);
}
