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

boolean mqttProbed = false;

PubSubClient mqttClient;

void resetMQTT() {
  mqttRetryCount = 0;
  mqttRetryWait = 0;
  mqttProbed = false;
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

  const String prefix = mqttTopic("");

  const String topic = String(topicRaw);

  if (!topic.startsWith(prefix)) {
    return;
  }

  const String key = topic.substring(prefix.length());

  char valueRaw[257];
  memcpy(valueRaw, payload, length);
  valueRaw[length] = '\0';

  if (reconfig(key, String(valueRaw))) {
    checkSoon = true;
    save();
  }
}

void setupMQTT() {
  initMQTT();
}

void initMQTT() {
  static WiFiClient plain;

  // PubSubClient compiles separately and ignores #defines made here. Its default of
  // 256 bytes is too small for a schedule with a long user name.
  mqttClient.setBufferSize(512);
  mqttClient.setKeepAlive(60);
  mqttClient.setSocketTimeout(5); // loop() stands still meanwhile

  mqttClient.setClient(mqttTLS() ? static_cast<WiFiClient&>(wifiClientSecure) : plain);
  mqttClient.setServer(config.mqtt.server, config.mqtt.port);
  mqttClient.setCallback(mqttCallback);
}

boolean mqttTLS() {
  return config.mqtt.port == 8883 || config.mqtt.port == 443;
}

String mqttTopic(const char* leaf) {
  String topic = "user/";
  topic += config.mqtt.user;
  topic += "/device/";
  topic += WiFi.macAddress();
  topic += "/";
  topic += leaf;
  return topic;
}

void loopMQTT() {
  if (!wifiAsUsual()) {
    return;
  }

  loopMQTT_STA();

  if (!mqttClient.loop()) {
    return;
  }

  static unsigned long lastPublish = 0;
  const unsigned long time = millis();

  if (time - lastPublish < 60 * 1000) {
    return;
  }

  lastPublish = time;

  // while control is off nothing is measured and the last value is stale
  if (controlActive && isfinite(sensorTemperature)) {
    mqttClient.publish(mqttTopic("sensorTemperature").c_str(), to_string(sensorTemperature, "%.2f").c_str());
  }
}

void loopMQTT_STA() {
  static int lastState = MQTT_DISCONNECTED;
  static unsigned long lastConnect = 0;

  const int state = mqttClient.state();

  if (lastState != state) {
    Serial.println(stateName(state));
    lastState = state;
  }

  if (state == MQTT_CONNECTED && millis() - lastConnect > 60 * 1000) {
    mqttRetryCount = 0;
  }

  if (config.mqtt.user[0] == '\0' || state == MQTT_CONNECTED || (mqttRetryWait && millis() - lastConnect < mqttRetryWait)) {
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

  // certificates cannot be checked without the time
  if (mqttTLS() && !clockSet) {
    return;
  }

  Serial.println(F("Connecting to MQTT"));

  // costs a connection of its own, so ask each server only once
  if (mqttTLS() && !mqttProbed) {
    mqttProbed = true;

    if (wifiClientSecure.probeMaxFragmentLength(config.mqtt.server, config.mqtt.port, 1024)) {
      wifiClientSecure.setBufferSizes(1024, 1024);
    }
  }

  // Brokers drop an older connection with the same client id, whoever's it is. With a
  // random one, nobody who knows the MAC address can throw this box out.
  static const String clientId = "stc" + String(RANDOM_REG32, HEX) + String(RANDOM_REG32, HEX);

  if (mqttClient.connect(clientId.c_str(), config.mqtt.user, config.mqtt.pass)) {
    // once per connection: every new subscription makes the broker resend retained messages
    mqttClient.subscribe(mqttTopic("#").c_str());
  }

  // Randomized truncated binary exponential backoff. Also after a success: a server that
  // hangs up right after the login must not be called again without a pause.
  lastConnect = millis();
  mqttRetryWait = 1 << (10 + min(mqttRetryCount, 5));
  mqttRetryWait += RANDOM_REG32 % mqttRetryWait;
  mqttRetryCount++;
}
