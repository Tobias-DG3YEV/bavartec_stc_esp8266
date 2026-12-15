// Just enough of the Arduino / ESP8266 core for the host to compile the real
// auth.ino, eeprom.ino, thermistor.ino and web.ino (tools/test_api.cpp).
#ifndef ARDUINO_SHIM_H
#define ARDUINO_SHIM_H

#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

typedef bool boolean;
typedef const char __FlashStringHelper;
#define F(x) (x)
#define PSTR(x) (x)
#define strcmp_P strcmp
using std::isnan;
// strlcpy: provided by glibc >= 2.38, otherwise fall back
#if !defined(__GLIBC__) || __GLIBC__ < 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ < 38)
inline size_t strlcpy(char *d, const char *s, size_t n) { if (n) { strncpy(d, s, n - 1); d[n - 1] = 0; } return strlen(s); }
#endif

class String {
 public:
  std::string s;
  String() {}
  String(const char *c) : s(c ? c : "") {}
  String(const std::string &c) : s(c) {}
  String(char c) : s(1, c) {}
  size_t length() const { return s.size(); }
  char charAt(size_t i) const { return i < s.size() ? s[i] : 0; }
  const char *c_str() const { return s.c_str(); }
  int indexOf(char c, size_t from = 0) const { size_t p = s.find(c, from); return p == std::string::npos ? -1 : (int)p; }
  String substring(size_t from) const { return from > s.size() ? String() : String(s.substr(from)); }
  String substring(size_t from, size_t to) const { return from >= to || from > s.size() ? String() : String(s.substr(from, to - from)); }
  bool equals(const char *o) const { return s == o; }
  bool equals(const String &o) const { return s == o.s; }
  bool startsWith(const String &p) const { return s.compare(0, p.s.size(), p.s) == 0; }
  bool endsWith(const String &p) const { return s.size() >= p.s.size() && s.compare(s.size() - p.s.size(), p.s.size(), p.s) == 0; }
  long toInt() const { return atol(s.c_str()); }
  double toDouble() const { return atof(s.c_str()); }
  String &operator+=(const String &o) { s += o.s; return *this; }
  String &operator+=(const char *o) { s += o; return *this; }
  String &operator+=(char o) { s += o; return *this; }
  String &operator+=(int o) { s += std::to_string(o); return *this; }
  String &operator=(const char *o) { s = o; return *this; }
  void trim() {}
  bool operator==(const String &o) const { return s == o.s; }
  bool operator==(const char *o) const { return s == o; }
};
inline String operator+(const String &a, const String &b) { return String(a.s + b.s); }
inline String operator+(const String &a, const char *b) { return String(a.s + b); }

struct SerialShim {
  std::string log;
  void print(const char *x) { log += x; }
  void print(const String &x) { log += x.s; }
  void print(int x) { log += std::to_string(x); }
  void print(double x) { log += std::to_string(x); }
  void println(const char *x) { log += x; log += "\n"; }
  void println(const String &x) { log += x.s + "\n"; }
  void println(int x) { log += std::to_string(x) + "\n"; }
  void println() { log += "\n"; }
  template <typename... A> void printf_P(const char *f, A... a) { char b[256]; snprintf(b, sizeof b, f, a...); log += b; }
};
extern SerialShim Serial;

// ---- time / randomness ------------------------------------------------------
extern uint32_t shimMillis;
inline uint32_t millis() { return shimMillis; }
inline uint32_t micros() { return shimMillis * 1000u; }
inline void delayMicroseconds(unsigned) {}
inline uint32_t shimRand() { static uint32_t x = 12345; x = x * 1103515245u + 12345u; return x; }
#define RANDOM_REG32 shimRand()
struct EspShim { bool restarted = false; void restart() { restarted = true; } uint32_t getCycleCount() { return shimRand(); } };
extern EspShim ESP;

// ---- EEPROM -----------------------------------------------------------------
struct EepromShim {
  std::vector<uint8_t> flash;
  size_t size = 0;
  void begin(size_t n) { size = n; if (flash.size() < n) flash.resize(n, 0xFF); }
  template <typename T> void get(int a, T &t) { memcpy(&t, flash.data() + a, sizeof(T)); }
  template <typename T> void put(int a, const T &t) { memcpy(flash.data() + a, &t, sizeof(T)); }
  void end() {}
};
extern EepromShim EEPROM;

struct WiFiShim { String macAddress() { return "AA:BB:CC:DD:EE:FF"; } String softAPmacAddress() { return "AA:BB:CC:DD:EE:00"; } };
extern WiFiShim WiFi;

// ---- ESP8266WebServer -------------------------------------------------------
enum HTTPMethod { HTTP_ANY, HTTP_GET, HTTP_POST };
struct ClientShim { void flush() {} };

class ESP8266WebServer {
 public:
  explicit ESP8266WebServer(int) {}
  std::map<std::string, std::function<void()>> routes;
  // current request
  HTTPMethod reqMethod = HTTP_GET; std::string reqUri, reqBody; std::map<std::string, std::string> reqHeaders;
  // last response
  int status = 0; std::string responseBody; std::map<std::string, std::string> responseHeaders; bool responded = false;

  void on(const char *uri, std::function<void()> h) { routes[uri] = h; }
  void collectHeaders(const char **, size_t) {}
  void begin() {}
  void handleClient() {}
  ClientShim &client() { static ClientShim c; return c; }
  String arg(const char *name) { return !strcmp(name, "plain") ? String(reqBody) : String(); }
  String header(const char *name) { auto i = reqHeaders.find(name); return i == reqHeaders.end() ? String() : String(i->second); }
  HTTPMethod method() { return reqMethod; }
  String uri() { return String(reqUri); }
  void sendHeader(const char *k, const char *v) { responseHeaders[k] = v; }
  void send(int code, const char * = "", const char *body = "") { status = code; responseBody = body; responded = true; }

  // test driver: returns the status code, or 404 for an unknown route
  int request(HTTPMethod m, const std::string &uri, const std::string &body = "", const std::string &authorization = "") {
    reqMethod = m; reqUri = uri; reqBody = body; reqHeaders.clear();
    if (!authorization.empty()) reqHeaders["Authorization"] = authorization;
    status = 0; responseBody.clear(); responseHeaders.clear(); responded = false;
    auto r = routes.find(uri);
    if (r == routes.end()) return 404;
    r->second();
    return status;
  }
};

#endif
