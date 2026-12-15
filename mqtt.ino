#define MQTT_MAX_PACKET_SIZE 512
#define MQTT_KEEPALIVE 60
#define MQTT_SOCKET_TIMEOUT 60

#include <PubSubClient.h>

#include "stc_policy.h"

const __FlashStringHelper* stateName(const int state) {
  switch (state) {
    case -4: return F("MQTT_CONNECTION_TIMEOUT");
    case -3: return F("MQTT_CONNECTION_LOST");
    case -2: return F("MQTT_CONNECT_FAILED");
    case -1: return F("MQTT_DISCONNECTED");
    case 0: return F("MQTT_CONNECTED");
    case 1: return F("MQTT_CONNECT_BAD_PROTOCOL");
    case 2: return F("MQTT_CONNECT_BAD_CLIENT_ID");
    case 3: return F("MQTT_CONNECT_UNAVAILABLE");
    case 4: return F("MQTT_CONNECT_BAD_CREDENTIALS");
    case 5: return F("MQTT_CONNECT_UNAUTHORIZED");
  }

  return F("MQTT_UNKNOWN");
}

int mqttRetryCount = 0;
unsigned long mqttRetryWait = 0;

PubSubClient mqttClient;
WiFiClient* mqttWifiClient = nullptr;

void resetMQTT() {
  mqttRetryCount = 0;
  mqttRetryWait = 0;
  mqttClient.disconnect();

  initMQTT();
}

boolean validHostname(const String &host) {
  return stc::validHostname(host.c_str());
}

// Credentials are only ever sent over TLS, except to a broker on the local network.
boolean mqttTransportAllowed(const String &host, const uint16_t port) {
  return stc::transportAllowed(host.c_str(), port);
}

// Topic: user/<user>/device/<mac>/<setting>. Anything else is ignored; a
// malformed message from the network must never crash the controller.
void mqttCallback(const char* topicRaw, const uint8_t* payload, const unsigned int length) {
  if (length > 256) {
    return;
  }

  String prefix = "user/";
  prefix += config.mqtt.user;
  prefix += "/device/";
  prefix += WiFi.macAddress();
  prefix += "/";

  const String topic = String(topicRaw);

  if (!topic.startsWith(prefix)) {
    return;
  }

  const String key = topic.substring(prefix.length());

  char valueRaw[257];
  memcpy(valueRaw, payload, length);
  valueRaw[length] = '\0';

  if (reconfig(key, String(valueRaw))) {
    save();
  }
}

void setupMQTT() {
  initMQTT();
}

void initMQTT() {
  if (mqttWifiClient && mqttWifiClient != &wifiClientSecure) {
    delete mqttWifiClient;
    mqttWifiClient = nullptr;
  }

  if (config.mqtt.port == 8883 || config.mqtt.port == 443) {
    mqttWifiClient = &wifiClientSecure;
  } else {
    mqttWifiClient = new WiFiClient();
  }

  mqttClient.setClient(*mqttWifiClient);
  mqttClient.setServer(config.mqtt.server, config.mqtt.port);
  mqttClient.setCallback(mqttCallback);
}

void loopMQTT() {
  if (!wifiAsUsual()) {
    return;
  }

  loopMQTT_STA();

  if (!mqttClient.loop()) {
    return;
  }

  static unsigned long lastPublish = 1E9;
  const unsigned long time = millis();

  if (time - lastPublish < 60 * 1000) {
    return;
  }

  {
    String topic = "user/";
    topic += config.mqtt.user;
    topic += "/device/";
    topic += WiFi.macAddress();
    topic += "/#";
    mqttClient.subscribe(topic.c_str());
  }

  {
    String topic = "user/";
    topic += config.mqtt.user;
    topic += "/device/";
    topic += WiFi.macAddress();
    topic += "/sensorTemperature";

    const String payload = to_string(sensorTemperature, 7, "%.2f");

    mqttClient.publish(topic.c_str(), payload.c_str());
    lastPublish = time;
  }
}

void loopMQTT_STA() {
  static int lastState = MQTT_DISCONNECTED;
  static unsigned long lastConnect = 1E9;

  const int state = mqttClient.state();
  const unsigned long time = millis();

  if (lastState != state) {
    Serial.println(stateName(state));

    if (state == MQTT_CONNECTED) {
      mqttRetryCount = 0;
      mqttRetryWait = 0;
    }
  }

  lastState = state;

  if (config.mqtt.user[0] == '\0' || state == MQTT_CONNECTED || time - lastConnect < mqttRetryWait) {
    return;
  }

  if (!mqttTransportAllowed(String(config.mqtt.server), config.mqtt.port)) {
    static boolean warned = false;

    if (!warned) {
      Serial.println(F("MQTT: refusing to send credentials unencrypted; use port 8883"));
      warned = true;
    }

    return;
  }

  Serial.print(F("Connecting to MQTT: "));
  Serial.println(config.mqtt.user);

  if (config.mqtt.port == 8883 || config.mqtt.port == 443) {
    setClock();
  }

  if (mqttWifiClient == &wifiClientSecure && wifiClientSecure.probeMaxFragmentLength(config.mqtt.server, config.mqtt.port, 1024)) {
    wifiClientSecure.setBufferSizes(1024, 1024);
  }

  mqttClient.connect(WiFi.macAddress().c_str(), config.mqtt.user, config.mqtt.pass);
  lastConnect = millis();

  // randomized truncated binary exponential backoff
  mqttRetryWait = 1 << (10 + min(mqttRetryCount, 5));
  mqttRetryWait += RANDOM_REG32 % mqttRetryWait;
  mqttRetryCount++;
}
