# Hardware

## Parts
- One ESP32 DevKit (ESP32-WROOM-32) per node, plus one as the gateway
- Raspberry Pi 5
- Per node: MQ-4 (methane), MQ-7 (CO), MQ-135 (air quality), analog water level sensor,
  DHT22, MPU6050, push button, buzzer, LED, Li-ion cell with protection and regulator

## Wiring

| Part | ESP32 pin | Note |
|---|---|---|
| MQ-4 AO | 34 | through a voltage divider |
| MQ-7 AO | 35 | through a voltage divider |
| MQ-135 AO | 32 | through a voltage divider |
| Water sensor AO | 33 | power it from 3.3 V |
| Battery | 36 | 100k / 100k divider |
| DHT22 data | 4 | 10k pull-up to 3.3 V |
| MPU6050 SDA / SCL | 21 / 22 | 3.3 V |
| SOS button | 27 | other side to GND |
| Buzzer | 25 | via a transistor |
| LED | 2 | |

**MQ modules run on 5 V and can output up to 5 V, which damages an ESP32.**
Use a divider (for example 10k from AO to the pin, 20k from the pin to GND).
MQ heaters draw a lot of current; size the power supply for it.

## Upload
1. Install Arduino IDE, the **esp32** board package 3.x, and "DHT sensor library" by Adafruit.
2. Open `firmware/mars_node/mars_node.ino`.
3. In `config.h`, set `NODE_ID` (0 for the gateway, 1 to 6 for nodes) and upload to each board.

## Calibrate the gas sensors
1. Let new MQ sensors burn in (check each datasheet; often 24 hours or more).
2. In known clean air, warm up, then measure the voltage **at the ESP32 pin** with a multimeter.
3. Enter it in millivolts as `MQ4_BASELINE_MV` (and the others) and upload again.

The MQ-7 datasheet specifies a heating cycle that switches between two voltages. Common modules
heat it constantly, so treat CO readings as indicative only.

## Bench test
1. Flash the gateway and one node; run the server with `--serial`.
2. Check the zone appears, press SOS (hold 3 s to clear), and unplug the node: it must turn UNKNOWN.
3. Add a second node and move the first out of gateway range to test relaying.

Never test with real explosive or toxic gas outside a properly supervised lab.
These sensors and boards are not intrinsically safe and must not be taken into a gassy mine.
