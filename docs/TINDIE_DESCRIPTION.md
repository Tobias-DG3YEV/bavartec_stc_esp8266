#### What is it?

**An open source ESP8266-based heating & cooling controller: an IoT remote-control retrofit for your existing HVAC system**

This little box brings your old heating, AC or any other temperature-controlled system into the modern age, without modifying it inside.

You simply place the box between the original outside temperature sensor and the original HVAC controller. The box reads the real outside temperature, shifts it, and presents the shifted value to your controller by simulating the resistance of the original sensor.

That lets you control your HVAC remotely over the Internet. Tell it "it is warm outside" and the system lowers the heating (or starts cooling). Tell it "it is cold outside" and the system heats up the building.

You can also set the device back to pass-through mode to return to the genuine operating mode.

The firmware is open source and a schematic diagram of the circuit is provided. You can modify the firmware and upload your own. An Android and an iOS app are provided, including source code.

**ATTENTION: We are only the reseller and can give only limited support for this open source project. Please check the GitHub pages of the project for further information:**

* Firmware, schematic and documentation: https://github.com/Tobias-DG3YEV/bavartec_stc_esp8266
* Android / iOS app: https://github.com/Tobias-DG3YEV/bavartec_stc_flutter
* Server for remote control over the Internet, to run your own (Debian): https://github.com/Tobias-DG3YEV/stc-server

#### Supported sensors

The box measures the original sensor and simulates the same type toward your HVAC controller. The sensor type is selected with the DIP switches / jumpers on the board and in the app.

| Sensor | Type | R at 0 °C | Coefficient | DIP setting | Simulated range |
|---|---|---:|---|:---:|---|
| NTC 1k | NTC | 2.96 kΩ | β 3536 K (1 kΩ at 25 °C) | N2 | −68 … +25 °C |
| NTC 2k | NTC | 5.64 kΩ | β 3378 K (2 kΩ at 25 °C) | N2 | −62 … +44 °C |
| NTC 5k | NTC | 16.3 kΩ | β 3855 K (5 kΩ at 25 °C) | N10 | −42 … +67 °C |
| NTC 10k | NTC | 32.7 kΩ | β 3855 K (10 kΩ at 25 °C) | N10 | −32 … +89 °C |
| NTC 20k | NTC | 70.2 kΩ | β 4090 K (20 kΩ at 25 °C) | N20 | −19 … +108 °C |
| PT100 | PTC | 100 Ω | 0.39 Ω/K | P1 | −30 … +200 °C |
| PT500 | PTC | 500 Ω | 1.95 Ω/K | P5 | −80 … +200 °C |
| PT1000 | PTC | 1000 Ω | 3.9 Ω/K | P10 | −80 … +49 °C |
| NI100 | PTC | 100 Ω | 0.556 Ω/K | P1 | −21 … +200 °C |
| NI500 | PTC | 500 Ω | 2.78 Ω/K | P5 | −80 … +200 °C |
| NI1000 | PTC | 1000 Ω | 5.56 Ω/K | P10 | −80 … +34 °C |
| NI1000 TK5000 | PTC | 1000 Ω | 4.483 Ω/K | P10 | −80 … +43 °C |
| KTY 1k | PTC | 822 Ω | 7.12 Ω/K (1 kΩ at 25 °C) | P10 | −80 … +52 °C |
| KTY 2k | PTC | 1658 Ω | 13.68 Ω/K (2 kΩ at 25 °C) | N2 | −47 … +200 °C |
| QAC31 | NTC + network | 622 Ω | β 3450 K (330 Ω at 25 °C, with 270 Ω ∥ and 412 Ω series network) | P5 | −80 … +200 °C |

Notes:
* NTC: R = R0 · exp(β · (1/T − 1/T0)), T in kelvin. Pt/Ni/KTY: R = R0 + coefficient · (T − T0), a linear approximation.
* "Simulated range" is the temperature range for which the box can present the sensor's resistance to your controller. Outdoor sensors usually only need −30 … +40 °C. NTC 1k (up to +25 °C), NTC 20k (from −19 °C), NI100 (from −21 °C) and NI1000 (up to +34 °C) do not cover that whole range.
* The values come from the firmware's sensor model, not from manufacturer tables, and assume ideal resistors. Check your sensor's datasheet.

#### Why did you make it?

The initial idea of the author was to find a cheap and easy way to improve heating efficiency, helping owners of old HVAC systems save money and energy.

#### What makes it special?

It is simple to install. You need no changes, updates or modifications on the original HVAC system. The only thing you need is to insert this little box into your sensor wiring. It is open source, so you can modify and adapt any feature you want.

Access is protected: a phone pairs with the box once by a button press. From then on, everything the app and the box exchange in your network is encrypted, and other devices cannot control the box.
