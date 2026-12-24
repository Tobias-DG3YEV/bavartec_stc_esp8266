// Host-side sweep of the firmware's own sensor model and resistor-ladder
// control (thermistor.ino, transistor.ino). Answers: for each sensor type,
// over which temperature range can the controller present that sensor's
// resistance to the boiler, and how fine is the step?
//
// Build:  g++ -std=c++17 -O1 -o sensor_sweep tools/sensor_sweep.cpp -lm
// Run:    ./sensor_sweep            (human-readable table)
//         ./sensor_sweep --csv      (machine-readable)
//
// No firmware code is copied: the .ino files are #included unchanged, with
// the Arduino pieces they touch shimmed below.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using std::isfinite;
typedef bool boolean;
typedef const char __FlashStringHelper;
#define F(x) (x)
#define PSTR(x) (x)
#define strcmp_P strcmp
static size_t strlcpy_(char *d, const char *s, size_t n) { if (n) { strncpy(d, s, n - 1); d[n - 1] = 0; } return strlen(s); }
#define strlcpy strlcpy_
struct String {
  std::string s;
  String(const char *c = "") : s(c) {}
  const char *c_str() const { return s.c_str(); }
  int toInt() const { return atoi(s.c_str()); }
};

constexpr double KELVIN = 273.15;

#include "../types.h"

Config config;  // thermistor.ino::configInput() reads config.adccal

// The Arduino builder generates prototypes; on the host we spell out the ones needed.
const double inputReference(const INPUT_TYPE type);
double ptc_function_int_slow(const int x, const int y, const int z);
CONTROL_STATUS control_ntc(const double r, double &freq1, double &freq2, double &freq3);
CONTROL_STATUS control_ptc(const double r, double &freq1, double &freq2, double &freq3);

#include "../thermistor.ino"
#include "../transistor.ino"

static const SENSOR ALL[] = {
  SENSOR::NTC1K, SENSOR::NTC2K, SENSOR::NTC5K, SENSOR::NTC10K, SENSOR::NTC20K,
  SENSOR::PT100, SENSOR::PT500, SENSOR::PT1000,
  SENSOR::NI100, SENSOR::NI500, SENSOR::NI1000, SENSOR::NI1000TK5000,
  SENSOR::KTY1K, SENSOR::KTY2K, SENSOR::QAC31,
};

// PWM_PERIOD = 5000 ticks in the firmware (gpio.ino): duty resolution.
constexpr double PWM_TICKS = 5000;

static bool feasible(SENSOR s, double tC, double &r, double &f1, double &f2, double &f3) {
  const Eich e = eichSensor(s);
  r = toResistance(s, e, tC + KELVIN);
  if (!(r > 0) || std::isnan(r)) return false;
  return control(r, f1, f2, f3, s) == CONTROL_STATUS::GOOD;
}

int main(int argc, char **argv) {
  const bool csv = argc > 1 && !strcmp(argv[1], "--csv");
  if (csv) printf("sensor,r_at_-30C,r_at_0C,r_at_20C,r_at_40C,tmin_C,tmax_C,covers_-30_40,ohm_per_lsb_at_0C,degC_per_lsb_at_0C\n");
  else printf("%-13s %9s %9s %9s %9s | %-18s %-6s | %s\n", "sensor", "R@-30C", "R@0C", "R@20C", "R@40C",
              "simulatable [C]", "-30..40", "step @0C (duty LSB)");

  for (SENSOR s : ALL) {
    double r, a, b, c;
    double rm30 = toResistance(s, eichSensor(s), -30 + KELVIN);
    double r0 = toResistance(s, eichSensor(s), 0 + KELVIN);
    double r20 = toResistance(s, eichSensor(s), 20 + KELVIN);
    double r40 = toResistance(s, eichSensor(s), 40 + KELVIN);

    // contiguous GOOD window around 0 C, 0.1 K resolution, -80..+200 C
    double tmin = NAN, tmax = NAN;
    for (double t = -80; t <= 200; t += 0.1) {
      if (feasible(s, t, r, a, b, c)) { if (std::isnan(tmin)) tmin = t; tmax = t; }
    }
    bool covers = true;
    for (double t = -30; t <= 40; t += 0.1) { if (!feasible(s, t, r, a, b, c)) { covers = false; break; } }

    // Local resolution at 0 C: the duty of the modulated channel(s) is a
    // function of R; one duty LSB (1/PWM_TICKS) therefore corresponds to
    //   dR = (1/PWM_TICKS) / |d duty / dR|
    double ohm = NAN, dC = NAN;
    if (feasible(s, 0, r, a, b, c)) {
      const double h = r * 1e-4;
      double a1, b1, c1, a2, b2, c2;
      control(r - h, a1, b1, c1, s);
      control(r + h, a2, b2, c2, s);
      const double slope = std::fmax(std::fabs(a2 - a1), std::fmax(std::fabs(b2 - b1), std::fabs(c2 - c1))) / (2 * h);
      if (slope > 0) {
        ohm = (1.0 / PWM_TICKS) / slope;
        const Eich e = eichSensor(s);
        dC = std::fabs(toTemperature(s, e, r + ohm) - toTemperature(s, e, r));
      }
    }

    if (csv) printf("%s,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%d,%.4f,%.5f\n", sensorName(s), rm30, r0, r20, r40, tmin, tmax, covers, ohm, dC);
    else printf("%-13s %9.1f %9.1f %9.1f %9.1f | %6.1f .. %-8.1f %-6s | %.3f ohm = %.4f K\n", sensorName(s),
                rm30, r0, r20, r40, tmin, tmax, covers ? "YES" : "no", ohm, dC);
  }

  // ---- absolute windows ---------------------------------------------------
  // Output side: resistance range each ladder can present (status GOOD).
  struct { const char *name; SENSOR probe; } ladders[] = {{"NTC ladder", SENSOR::NTC10K}, {"PTC ladder", SENSOR::PT100}};
  for (auto &l : ladders) {
    double lo = NAN, hi = NAN, f1, f2, f3;
    for (double r = 10; r < 1e6; r *= 1.0005) {
      if (control(r, f1, f2, f3, l.probe) == CONTROL_STATUS::GOOD) { if (std::isnan(lo)) lo = r; hi = r; }
    }
    if (csv) printf("ladder,%s,%.1f,%.1f\n", l.name, lo, hi);
    else printf("\n%s presents %.1f .. %.1f ohm\n", l.name, lo, hi);
  }

  // Input side: resistance window per jumper setting, from the thresholds
  // configInput() uses (ADC full scale ~1 V of a 3.3 V divider; nominal
  // calibration slope = 1, offset = 0 as in load()).
  config.adccal = AdcCal(1.0, 0.0);
  if (!csv) printf("\nMeasurable window per jumper setting (nominal ADC calibration):\n");
  for (uint8_t i = 0; i <= lastInputType; i++) {
    const INPUT_TYPE t = static_cast<INPUT_TYPE>(i);
    double lo = 0, hi = INFINITY;
    for (double r = 1; r < 1e7; r *= 1.001) {
      const INPUT_TYPE n = configInput(t, r);
      if (n == t) { if (lo == 0) lo = r; hi = r; }
    }
    if (csv) printf("input,%s,%.1f,%.1f\n", inputTypeName(t), lo, hi);
    else printf("  %-4s (Rref %7.0f ohm): %9.1f .. %9.1f ohm\n", inputTypeName(t), inputReference(t), lo, hi);
  }
  return 0;
}
