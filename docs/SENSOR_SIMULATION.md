# Which sensors can the Smart Thermo Control simulate?

**Method.** `tools/sensor_sweep.cpp` compiles the firmware's own `thermistor.ino`
and `transistor.ino` unchanged on the host and sweeps every sensor type. It uses
the firmware's sensor model (β / linear-coefficient) and its resistor-ladder
controller (`control_ntc`, `control_ptc`). Reproduce with:

    g++ -std=c++17 -O1 -o sensor_sweep tools/sensor_sweep.cpp -lm && ./sensor_sweep

**What "simulate" means here.** The controller reads the real outdoor sensor,
shifts the temperature (`controlFunc`), and presents the resistance of the
*same sensor type* at the shifted temperature to the boiler. It does this by
PWM-ing three transistors across a fixed resistor network and so averaging the
conductance. The window is limited by the network, not by the sensor.

## Hardware windows (ideal resistors)

| | Window |
|---|---|
| NTC ladder (`a=1.5k b=2.2k c=22k d=220k e=150 Ω`) | **1004 Ω … 220 kΩ** |
| PTC ladder (7-resistor network) | **88.3 Ω … 1194 Ω** |

Measurable window per jumper setting (input side, nominal ADC calibration):

| Jumper | Rref | Window |
|---|---|---|
| P1 | 330 Ω | 1 … 141 Ω |
| P5 | 1.5 kΩ | 141 … 643 Ω |
| P10 | 3.3 kΩ | 643 … 1416 Ω |
| N2 | 22 kΩ | 1.4 k … 9.5 kΩ |
| N10 | 150 kΩ | 9.5 k … 68.7 kΩ |
| N20 | 470 kΩ | > 68.8 kΩ |

## Result per sensor

"Window" is the contiguous temperature range for which the ladder can present
the sensor's resistance. "Outdoor use" means it covers the whole −30 … +40 °C
range a boiler outdoor sensor sees.

| Sensor | R @ −30 °C | R @ 0 °C | R @ 40 °C | Simulatable window | Outdoor use | Step @ 0 °C |
|---|---:|---:|---:|---|:---:|---:|
| NTC1K | 14.6 k | 2961 | 567 | −68 … **+24.9 °C** | **no** (top end) | 0.005 K |
| NTC2K | 25.9 k | 5641 | 1162 | −62 … +44.3 °C | yes | 0.010 K |
| NTC5K | 93.1 k | 16.3 k | 2692 | −42.5 … +67 °C | yes | 0.027 K |
| NTC10K | 186 k | 32.7 k | 5383 | −32.5 … +89 °C | yes (little margin) | 0.006 K |
| NTC20K | 445 k | 70.2 k | 10.4 k | **−19.3** … +108 °C | **no** (cold end) | 0.012 K |
| PT100 | 88.3 | 100 | 115.6 | **−30.1** … +200 °C | yes (no margin) | 0.011 K |
| PT500 | 441 | 500 | 578 | −80 … +200 °C | yes | 0.081 K |
| PT1000 | 883 | 1000 | 1156 | −80 … +49.7 °C | yes | 0.015 K |
| NI100 | 83.3 | 100 | 122 | **−21.1** … +200 °C | **no** (cold end) | 0.008 K |
| NI500 | 417 | 500 | 611 | −80 … +200 °C | yes | 0.057 K |
| NI1000 | 833 | 1000 | 1222 | −80 … **+34.8 °C** | **no** (top end) | 0.011 K |
| NI1000TK5000 | 866 | 1000 | 1179 | −80 … +43.2 °C | yes | 0.013 K |
| KTY1K | 608 | 822 | 1107 | −80 … +52.2 °C | yes | 0.060 K |
| KTY2K | 1248 | 1658 | 2205 | −47.8 … +200 °C | yes | 0.021 K |
| QAC31 | 667 | 622 | 523 | −80 … +200 °C | yes | 0.114 K |

**Summary:** 11 of 15 types cover −30 … +40 °C. The four that do not are
NTC1K (stops at +25 °C), NTC20K (stops at −19 °C), NI100 (stops at −21 °C) and
NI1000 (stops at +35 °C).

What happens at the edge: the ladder stays at its last value. The box
gives up only when both the measured and the shifted temperature lie outside the
window on the same side, because then it can no longer express the difference
(`coreGPIO()`). It also gives up when the sensor is missing or implausible. After 5 s
`loopGPIO()` then releases the relay and tries again every hour. That gives the
real sensor back to the boiler only if the de-energised relay wires it through.
Confirm that on the schematic.

Resolution is not the limiting factor: one PWM duty LSB (5000 ticks) is
≤ 0.11 K for every type.

## Closing the four gaps (hardware)

Targets only. Component values need a schematic review, and the three PWM
channels limit how many switched branches there can be.

* NTC1K: NTC ladder floor from 1004 Ω to ≤ 500 Ω (smaller `a` and `e`).
* NTC20K: NTC ladder ceiling from 220 kΩ to ≥ 450 kΩ (larger `d`).
* NI100: PTC ladder floor from 88 Ω to ≤ 80 Ω.
* NI1000: PTC ladder ceiling from 1.19 kΩ to ≥ 1.3 kΩ (PT1000 would then reach
  about +55 °C as well).

## Caveats — not verified here

* Ideal resistor values. Transistor Rds(on), resistor tolerance and the real
  duty linearity are not modelled; measure the real board with a decade box.
* The PWM period is 5000 × 200 ns = **1 ms (1 kHz)**. The boiler's input must
  low-pass this. If it samples with a short ADC window and no capacitor, it will
  see ripple instead of the mean. Check on the real boiler models.
* The sensor curves are the firmware's β / linear models (`eichSensor`), not
  the manufacturers' tables. PT/NI/KTY non-linearity over −30 … +40 °C is
  small (≲ 0.2 K for Pt, more for KTY and NI); NTC β drifts with temperature.
