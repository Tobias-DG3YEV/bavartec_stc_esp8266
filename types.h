enum class SENSOR : uint8_t {
  UNKNOWN = 0xFF,
  NTC1K = 0, NTC2K, NTC5K, NTC10K, NTC20K,
  PT100, PT500, PT1000,
  NI100, NI500, NI1000, NI1000TK5000,
  KTY1K, KTY2K,
  QAC31,
};
const uint8_t lastSensor = static_cast<uint8_t>(SENSOR::QAC31);

enum class SENSOR_TYPE : uint8_t {
  UNKNOWN = 0xFF,
  NTC = 0, PTC,
};

enum class INPUT_TYPE : uint8_t {
  UNKNOWN = 0xFF,
  P1 = 0, P5, P10, N2, N10, N20,
};
const uint8_t lastInputType = static_cast<uint8_t>(INPUT_TYPE::N20);

enum class OUTPUT_TYPE : uint8_t {
  UNKNOWN = 0xFF,
  NTC = 0, PTC,
};

enum class CONTROL_STATUS : uint8_t {
  ERROR, IS_HIGH, GOOD, IS_LOW,
};

void save(char key[], const int keySize, const String &value) {
  strlcpy(key, value.c_str(), keySize);
}

struct WifiConfig {
  char ssid[32];
  char pass[64];

  WifiConfig() {}

  WifiConfig(const String &ssid, const String &pass) {
    save(this->ssid, sizeof(this->ssid), ssid);
    save(this->pass, sizeof(this->pass), pass);
  }
};

struct AdcCal {
  double slope;
  double offset;

  AdcCal() {}

  AdcCal(const double slope, const double offset) {
    this->slope = slope;
    this->offset = offset;
  }
};

struct Eich {
  double beta;
  double r0;
  double t0;

  Eich() {}

  Eich(const double beta, const double r0, const double t0) {
    this->beta = beta;
    this->r0 = r0;
    this->t0 = t0;
  }
};

struct Linearizer {
  double rp;
  double rs;

  Linearizer() {}

  Linearizer(const double rp, const double rs) {
    this->rp = rp;
    this->rs = rs;
  }
};

struct MQTTConfig {
  char server[256];
  uint16_t port;

  char user[32];
  char pass[64];

  MQTTConfig() {}

  MQTTConfig(const String &server, const String &port, const String &user, const String &pass) {
    save(this->server, sizeof(this->server), server);
    this->port = port.toInt();

    save(this->user, sizeof(this->user), user);
    save(this->pass, sizeof(this->pass), pass);
  }
};

// Everything from here on was appended to the layout of the 2019 firmware. Fields
// may only be added at the end of Config, or stored settings shift.

struct AuthConfig {
  uint8_t magic; // AUTH_MAGIC if valid; erased flash reads 0xFF
  uint8_t used;  // bit per slot
  uint8_t next;  // slot the next pairing takes when all are used
  uint8_t reserved;
  uint8_t key[4][32]; // plain in flash, the ESP8266 cannot encrypt it: docs/SECURITY.md
  uint32_t check;     // CRC-32 of the fields above; a mismatch means "not paired"
};

// Security-relevant events, readable in the app (EN 18031-2 LGM).
enum class EVENT : uint8_t {
  FACTORY_RESET = 1, SETUP_OPENED, PAIRED, UNPAIRED, LOCKOUT,
  WIFI_CHANGED, MQTT_CHANGED, SENSOR_CHANGED,
  UPDATE_INSTALLED, UPDATE_REJECTED,
};

struct LogEntry {
  uint32_t time; // seconds since 1970, 0 if the clock was not set
  uint16_t number;
  EVENT event;
  uint8_t detail;
};

struct EventLog {
  uint8_t magic;
  uint8_t reserved;
  uint16_t total; // number of the latest entry
  LogEntry entries[32];
};

struct Config {
  WifiConfig wifi;

  AdcCal adccal;
  SENSOR sensor;
  Eich eich;
  unsigned char enabled; // boolean

  double noControlValue;
  double controlValue;
  double nightValue;
  double slope;

  unsigned char weekly[168]; // boolean, starting Monday 00:00 local time
  unsigned char nightly[168]; // boolean

  MQTTConfig mqtt;

  AuthConfig auth;
  char tz[48]; // POSIX time zone of the schedule
  EventLog log;
};

#ifdef __XTENSA__
static_assert(offsetof(Config, sensor) == 112 && offsetof(Config, weekly) == 184 && offsetof(Config, mqtt) == 520 && offsetof(Config, auth) >= 874,
              "stored settings of devices in the field would shift");
#endif
static_assert(sizeof(Config) <= 4096, "one flash sector");
