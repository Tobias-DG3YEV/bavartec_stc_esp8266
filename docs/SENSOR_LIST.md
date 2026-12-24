# Supported sensor types, DIP settings and coefficients

Source: `eichSensor()`, `typeInput()`, `typeOutput()`, `inputReference()` in
`thermistor.ino`. Resistance values at −30/0/25/40 °C are computed from those
coefficients (not measured, not manufacturer tables).

## Models used by the firmware

| Class | Model | Coefficient `beta` | Reference |
|---|---|---|---|
| NTC | `R(T) = R0 · exp(β · (1/T − 1/T0))`, T in kelvin | β in **K** | R0 at T0 = 25 °C |
| PTC (Pt, Ni, KTY) | `R(T) = R0 + β · (T − T0)` (linear) | β in **Ω/K** | R0 at T0 = 0 °C (Pt, Ni) or 25 °C (KTY) |

Both are two-parameter models. Real Pt/Ni/KTY sensors curve slightly; the
firmware can re-fit the curve to measured points (parameter `eich`, see
[PROTOCOL.md](PROTOCOL.md)). The app does not offer this yet.

## DIP switch (input) positions

The switch selects the reference resistor of the voltage divider that measures
the real outdoor sensor.

| DIP | Rref | Measures (nominal) | Intended for |
|---|---|---|---|
| P1 | 330 Ω | 1 … 141 Ω | Pt100, Ni100 |
| P5 | 1.5 kΩ | 141 … 643 Ω | Pt500, Ni500, QAC31 |
| P10 | 3.3 kΩ | 643 … 1416 Ω | Pt1000, Ni1000, Ni1000 TK5000, KTY1K |
| N2 | 22 kΩ | 1.4 k … 9.5 kΩ | NTC1K, NTC2K, KTY2K |
| N10 | 150 kΩ | 9.5 k … 68.7 kΩ | NTC5K, NTC10K |
| N20 | 470 kΩ | > 68.8 kΩ | NTC20K |

## Sensor list

| Sensor | Class | R0 | T0 | beta | DIP | Output ladder | R @ −30 °C | R @ 0 °C | R @ 25 °C | R @ 40 °C | Slope @ 0 °C |
|---|---|---:|---:|---:|:---:|:---:|---:|---:|---:|---:|---:|
| NTC1K | NTC | 1 kΩ | 25 °C | 3536 K | N2 | NTC | 14 624 | 2 961 | 1 000 | 567 | −4.7 %/K |
| NTC2K | NTC | 2 kΩ | 25 °C | 3378 K | N2 | NTC | 25 944 | 5 641 | 2 000 | 1 162 | −4.5 %/K |
| NTC5K | NTC | 5 kΩ | 25 °C | 3855 K | N10 | NTC | 93 141 | 16 327 | 5 000 | 2 692 | −5.2 %/K |
| NTC10K | NTC | 10 kΩ | 25 °C | 3855 K | N10 | NTC | 186 282 | 32 654 | 10 000 | 5 383 | −5.2 %/K |
| NTC20K | NTC | 20 kΩ | 25 °C | 4090 K | N20 | NTC | 445 277 | 70 194 | 20 000 | 10 367 | −5.5 %/K |
| PT100 | PTC | 100 Ω | 0 °C | 0.39 Ω/K | P1 | PTC | 88.3 | 100 | 109.8 | 115.6 | +0.39 %/K |
| PT500 | PTC | 500 Ω | 0 °C | 1.95 Ω/K | P5 | PTC | 441.5 | 500 | 548.8 | 578.0 | +0.39 %/K |
| PT1000 | PTC | 1 kΩ | 0 °C | 3.9 Ω/K | P10 | PTC | 883.0 | 1 000 | 1 097.5 | 1 156.0 | +0.39 %/K |
| NI100 | PTC | 100 Ω | 0 °C | 0.556 Ω/K | P1 | PTC | 83.3 | 100 | 113.9 | 122.2 | +0.56 %/K |
| NI500 | PTC | 500 Ω | 0 °C | 2.78 Ω/K | P5 | PTC | 416.6 | 500 | 569.5 | 611.2 | +0.56 %/K |
| NI1000 | PTC | 1 kΩ | 0 °C | 5.56 Ω/K | P10 | PTC | 833.2 | 1 000 | 1 139.0 | 1 222.4 | +0.56 %/K |
| NI1000TK5000 | PTC | 1 kΩ | 0 °C | 4.483 Ω/K | P10 | PTC | 865.5 | 1 000 | 1 112.1 | 1 179.3 | +0.45 %/K |
| KTY1K | PTC | 1 kΩ | 25 °C | 7.12 Ω/K | P10 | PTC | 608.4 | 822.0 | 1 000 | 1 106.8 | +0.87 %/K |
| KTY2K | PTC | 2 kΩ | 25 °C | 13.68 Ω/K | N2 | **NTC** | 1 247.6 | 1 658.0 | 2 000 | 2 205.2 | +0.83 %/K |
| QAC31 | NTC + network | 330 Ω | 25 °C | 3450 K | P5 | PTC | 666.5 | 622.1 | 560.3 | 523.1 | −0.35 %/K |

Resistances in Ω. Slope is the relative change per kelvin.

## Special cases

* **QAC31** is an NTC (330 Ω, β 3450 K at 25 °C) with a linearising network:
  270 Ω in parallel, then 700 Ω ∥ 1000 Ω (= 411.8 Ω) in series. The boiler and
  the DIP switch see the network total, which is why it lands on P5 and the PTC
  ladder although the resistance falls with temperature.
* **KTY2K** is a positive-slope silicon sensor but is simulated on the **NTC**
  ladder, because its 1.2 … 2.2 kΩ range lies in that ladder's window. Its DIP
  position is N2.
* **NTC5K and NTC10K share β = 3855 K**; only R0 differs, so they are
  distinguished by the DIP/ADC reading alone (both N10).
* **NTC1K** (and Pt100/Ni100) sit at the edge of their DIP window; check the
  reading before relying on the auto-detected position.

## Which ones the controller can reproduce toward the boiler

The controller presents the shifted resistance through a resistor ladder
(NTC ladder 1004 Ω … 220 kΩ, PTC ladder 88.3 Ω … 1194 Ω). 11 of 15 types cover
−30 … +40 °C; NTC1K (stops at +24.9 °C), NTC20K (starts at −19.3 °C), NI100
(starts at −21.1 °C) and NI1000 (stops at +34.8 °C) do not. See
`SENSOR_SIMULATION.md` for the per-sensor windows.

## Not verified

The coefficients are read straight from the code. Whether they match the
manufacturers' datasheets (Pt/Ni per IEC 60751/DIN 43760, KTY81/82 tables, the
NTC vendors' β values) was not checked, so compare them against the datasheets
of the sensors you actually ship. The KTY values in particular are a linear
fit around 25 °C, not the real curve.
