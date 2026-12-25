// Hardware stand-ins for running the unmodified sketch on a PC with the host
// emulator of the ESP8266 Arduino core. tools/emulator/build.sh puts this file next
// to the sketch; it is never part of the firmware. The strong symbols below replace
// the core's own mocks (linked with --allow-multiple-definition).
//
// The outside world is a set of files in the working directory:
//   button    "1" while the button is held
//   adc       ADC reading 0..1023
//   networks  one Wi-Fi network per line: SSID <tab> password <tab> dBm
//   relay, duty, ap   written by the emulator

#ifndef HOST_MOCK
  #error "host only"
#endif

#include <stdio.h>
#include <string>
#include <string.h>
#include <thread>

extern "C" {
#include <user_interface.h>
} // extern "C"

namespace emu {
// RANDOM_REG32 of the host core is random(), which starts the same way every time
const bool seeded = (srandom(time(nullptr) ^ (getpid() << 16)), true);


int readInt(const char* file, const int fallback) {
  FILE* f = fopen(file, "r");
  int value = fallback;

  if (f) {
    if (fscanf(f, "%d", &value) != 1) value = fallback;
    fclose(f);
  }

  return value;
}

void writeText(const char* file, const char* text) {
  FILE* f = fopen(file, "w");

  if (f) {
    fputs(text, f);
    fclose(f);
  }
}

struct Net {
  char ssid[33];
  char pass[65];
  int rssi;
};

int readNets(Net* nets, const int max) {
  FILE* f = fopen("networks", "r");
  char line[160];
  int n = 0;

  while (f && n < max && fgets(line, sizeof(line), f)) {
    nets[n] = Net();

    if (sscanf(line, "%32[^\t]\t%64[^\t]\t%d", nets[n].ssid, nets[n].pass, &nets[n].rssi) == 3) n++;
  }

  if (f) fclose(f);
  return n;
}

station_config station;
station_status_t status = STATION_IDLE;
unsigned long connectAt = 0;
scan_done_cb_t scanDone = nullptr;
unsigned long scanAt = 0;
uint8 opmode = STATION_MODE;

void tick() {
  const unsigned long now = millis();

  if (scanDone && now >= scanAt) {
    static Net nets[8];
    static bss_info infos[8];
    const int n = readNets(nets, 8);

    for (int i = 0; i < n; i++) {
      memset(static_cast<void*>(&infos[i]), 0, sizeof(infos[i]));
      infos[i].ssid_len = strlen(nets[i].ssid);
      memcpy(infos[i].ssid, nets[i].ssid, infos[i].ssid_len);
      infos[i].rssi = nets[i].rssi;
      infos[i].authmode = strcmp(nets[i].pass, "-") == 0 ? AUTH_OPEN : AUTH_WPA2_PSK;
      STAILQ_NEXT(&infos[i], next) = i + 1 < n ? &infos[i + 1] : nullptr;
    }

    const scan_done_cb_t done = scanDone;
    scanDone = nullptr;
    done(n ? &infos[0] : nullptr, OK);
  }

  if (status == STATION_CONNECTING && now >= connectAt) {
    Net nets[8];
    const int n = readNets(nets, 8);
    status = STATION_NO_AP_FOUND;

    for (int i = 0; i < n; i++) {
      if (strncmp(nets[i].ssid, reinterpret_cast<const char*>(station.ssid), 32) == 0) {
        const bool open = strcmp(nets[i].pass, "-") == 0;
        const bool match = strncmp(open ? "" : nets[i].pass, reinterpret_cast<const char*>(station.password), 64) == 0;
        status = match ? STATION_GOT_IP : STATION_WRONG_PASSWORD;
      }
    }
  }
}

} // namespace emu

// ---- missing in the core's mocks ----------------------------------------------

// STC_EMU_SPEED=4 lets the device's clock run four times as fast, for the tests.
uint64_t micros64() {
  static const char* env = getenv("STC_EMU_SPEED");
  static const int speed = env ? atoi(env) : 1;
  static uint64_t start = 0;

  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  const uint64_t now = static_cast<uint64_t>(t.tv_sec) * 1000000 + t.tv_nsec / 1000;

  if (start == 0) start = now;

  return (now - start) * speed;
}

extern "C" {

unsigned long millis() { return static_cast<uint32_t>(micros64() / 1000); }
unsigned long micros() { return static_cast<uint32_t>(micros64()); }

} // extern "C"

#define digitalPinToInterrupt(pin) (pin)

bool EspClass::eraseConfig() {
  return true;
}

String EspClass::getSketchMD5() {
  return "00000000000000000000000000000000";
}

// ---- update signatures --------------------------------------------------------

// STC_EMU_VERIFY=FILE judges an image with the firmware's own hash and verifier, in the
// order in which Updater::end() does it, and exits. (The flash itself is not emulated.)
void emuVerify() {
  const char* file = getenv("STC_EMU_VERIFY");

  if (!file) return;

  bool good = false;

#if __has_include("ota_public_key.h")
  extern BearSSL::HashSHA256 otaHash;
  extern BearSSL::SigningVerifier otaVerifier;
  FILE* f = fopen(file, "rb");
  std::string image;
  char buf[4096];

  for (size_t n; f && (n = fread(buf, 1, sizeof(buf), f)) > 0;) image.append(buf, n);

  uint32_t length = 0;
  memcpy(&length, image.data() + image.size() - 4, 4);

  if (length == otaVerifier.length()) {
    otaHash.begin();
    otaHash.add(image.data(), image.size() - 4 - length);
    otaHash.end();
    good = otaVerifier.verify(&otaHash, image.data() + image.size() - 4 - length, length);
  }
#endif

  printf("signature: %s\n", good ? "good" : "bad");
  exit(0);
}

// ---- pins --------------------------------------------------------------------

void pinMode(uint8_t, uint8_t) {}

void digitalWrite(uint8_t pin, uint8_t val) {
  static int relay = -1;

  if (pin == 16) emu::tick(); // the status LED is written once per loop()

  if (pin == 5 && relay != val) {
    relay = val;
    emu::writeText("relay", val ? "1" : "0");
  }
}

int digitalRead(uint8_t pin) {
  return pin == 4 ? emu::readInt("button", 0) : 0;
}

int analogRead(uint8_t) {
  return emu::readInt("adc", 512);
}

// The button interrupt really does interrupt: it runs on a thread of its own.
void attachInterrupt(uint8_t pin, void (*isr)(void), int) {
  emuVerify(); // first call of setup()

  std::thread([pin, isr]() {
    for (int last = 0;; usleep(1000)) {
      const int level = emu::readInt("button", 0);

      if (level != last) {
        last = level;
        isr();
      }
    }
  }).detach();
}

void analogWrite(uint8_t, int) {}
void analogWriteRange(uint32_t) {}

// ---- pwm.c -------------------------------------------------------------------

extern "C" {

uint32 emuDuty[3];

void pwm_init(uint32, uint32*, uint32, uint32 (*)[3]) {}
void pwm_set_duty(uint32 duty, uint8 channel) { emuDuty[channel] = duty; }

void pwm_start(void) {
  static uint32 last[3] = {~0u, ~0u, ~0u};

  if (memcmp(last, emuDuty, sizeof(last)) != 0) {
    memcpy(last, emuDuty, sizeof(last));
    char text[40];
    snprintf(text, sizeof(text), "%u %u %u", emuDuty[0], emuDuty[1], emuDuty[2]);
    emu::writeText("duty", text);
  }
}

// ---- Wi-Fi SDK ---------------------------------------------------------------

uint8 wifi_get_opmode(void) { return emu::opmode; }
uint8 wifi_get_opmode_default(void) { return emu::opmode; }

bool wifi_set_opmode_current(uint8 mode) {
  emu::opmode = mode;

  if (!(mode & SOFTAP_MODE)) emu::writeText("ap", "");
  if (!(mode & STATION_MODE)) emu::status = STATION_IDLE;

  return true;
}

bool wifi_set_opmode(uint8 mode) { return wifi_set_opmode_current(mode); }

station_status_t wifi_station_get_connect_status(void) { return emu::status; }

bool wifi_station_get_config(struct station_config* config) {
  *config = emu::station;
  return true;
}

bool wifi_station_set_config_current(struct station_config* config) {
  emu::station = *config;
  return true;
}

bool wifi_station_set_config(struct station_config* config) { return wifi_station_set_config_current(config); }

bool wifi_station_connect(void) {
  emu::status = STATION_CONNECTING;
  emu::connectAt = millis() + 300;
  return true;
}

bool wifi_station_disconnect(void) {
  emu::status = STATION_IDLE;
  return true;
}

bool wifi_station_scan(struct scan_config*, scan_done_cb_t cb) {
  emu::scanDone = cb;
  emu::scanAt = millis() + 300;
  return true;
}

softap_config emuAP;

bool wifi_softap_get_config(struct softap_config* config) {
  *config = emuAP;
  return true;
}

bool wifi_softap_set_config_current(struct softap_config* config) {
  emuAP = *config;
  char text[80];
  snprintf(text, sizeof(text), "%.32s auth=%d", reinterpret_cast<const char*>(config->ssid), config->authmode);
  emu::writeText("ap", text);
  return true;
}

bool wifi_softap_set_config(struct softap_config* config) { return wifi_softap_set_config_current(config); }

} // extern "C"
