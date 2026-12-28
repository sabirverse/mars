// Change these for each board before uploading.
#pragma once

#define NODE_ID 1          // 0 = gateway (plugged into the Raspberry Pi), 1..6 = mine nodes
#define RADIO_CHANNEL 1    // every board must use the same Wi-Fi channel

// Which sensors are wired to this board (1 = yes). Unfitted sensors are not reported.
#define HAS_MQ4 1
#define HAS_MQ7 1
#define HAS_MQ135 1
#define HAS_WATER 1
#define HAS_DHT22 1
#define HAS_MPU6050 1

// Clean-air voltage in millivolts AT THE ESP32 PIN, measured after warm-up (see docs/hardware.md).
// 0 means "not calibrated": the sensor is then reported as FAULT, never as safe.
#define MQ4_BASELINE_MV 0
#define MQ7_BASELINE_MV 0
#define MQ135_BASELINE_MV 0
#define MQ_WARMUP_MS 180000UL

// Sensor outputs must use ADC1 pins (GPIO 32-39); ADC2 does not work while the radio is on.
#define PIN_MQ4 34
#define PIN_MQ7 35
#define PIN_MQ135 32
#define PIN_WATER 33
#define PIN_BATTERY 36     // battery through a 100k/100k divider
#define PIN_DHT 4
#define PIN_SOS 27         // push button to GND
#define PIN_BUZZER 25
#define PIN_LED 2
