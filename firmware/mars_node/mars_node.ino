// M.A.R.S. ESP32 node and gateway firmware (Arduino-ESP32 core 3.x).
// Libraries: "DHT sensor library" by Adafruit (nodes with HAS_DHT22 only).
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include <Wire.h>
#include "config.h"
#include "mars_core.h"
#if HAS_DHT22
#include <DHT.h>
DHT dht(PIN_DHT, DHT22);
#endif

using namespace mars;

static const uint8_t EVERYONE[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static QueueHandle_t inbox;  // radio callback -> loop()

struct EspRadio : Radio {
  void send(const Packet& p) override { esp_now_send(EVERYONE, (const uint8_t*)&p, sizeof p); }
  void deliver(const Packet& p) override {
    char line[512];
    toJson(p, line, sizeof line);
    Serial.println(line);  // the Raspberry Pi reads this over USB
  }
} radio;

static Node* node;
static Assessor assessor;
static Assessment latest{};

static void onReceive(const esp_now_recv_info_t*, const uint8_t* data, int len) {
  Packet p;
  if (valid(data, (size_t)len, p)) xQueueSend(inbox, &p, 0);
}

static float gasRatio(int pin, int baseline) {
  int mv = analogReadMilliVolts(pin);
  if (baseline <= 0 || millis() < MQ_WARMUP_MS) return NAN;  // unknown, not safe
  if (mv < 50 || mv > 3100) return NAN;                      // open or shorted wire
  return (float)mv / baseline;
}

#if HAS_MPU6050
static float vibration() {
  Wire.beginTransmission(0x68);
  Wire.write(0x3B);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(0x68, 6) != 6) return NAN;
  float sum = 0;
  for (int i = 0; i < 3; i++) {
    int16_t raw = Wire.read() << 8;
    raw |= Wire.read();
    float g = raw / 16384.0f;
    sum += g * g;
  }
  return fabsf(sqrtf(sum) - 1.0f);  // how far from plain gravity
}
#endif

static Sample readSensors() {
  static float temp = NAN, hum = NAN;
  static uint32_t lastDht = 0;
  Sample s{};
  for (int c = 0; c < CHANNELS; c++) s.value[c] = NAN;
#if HAS_MQ4
  s.fitted[CH4] = true; s.value[CH4] = gasRatio(PIN_MQ4, MQ4_BASELINE_MV);
#endif
#if HAS_MQ7
  s.fitted[CO] = true; s.value[CO] = gasRatio(PIN_MQ7, MQ7_BASELINE_MV);
#endif
#if HAS_MQ135
  s.fitted[AIR] = true; s.value[AIR] = gasRatio(PIN_MQ135, MQ135_BASELINE_MV);
#endif
#if HAS_WATER
  s.fitted[WATER] = true;
  { int mv = analogReadMilliVolts(PIN_WATER); if (mv <= 3100) s.value[WATER] = min(100.0f, mv / 30.0f); }
#endif
#if HAS_DHT22
  if (millis() - lastDht >= 2000) {  // the DHT22 cannot be read faster than this
    lastDht = millis(); temp = dht.readTemperature(); hum = dht.readHumidity();
  }
  s.fitted[TEMP] = s.fitted[HUM] = true; s.value[TEMP] = temp; s.value[HUM] = hum;
#endif
#if HAS_MPU6050
  s.fitted[VIB] = true; s.value[VIB] = vibration();
#endif
  // SOS latches until the button is held for three seconds.
  static bool sos = false;
  static uint32_t pressedAt = 0;
  static bool wasDown = false;
  bool down = digitalRead(PIN_SOS) == LOW;
  if (down && !wasDown) pressedAt = millis();
  if (down) sos = millis() - pressedAt < 3000;
  wasDown = down;
  s.sos = sos;
  int pct = (int)((analogReadMilliVolts(PIN_BATTERY) * 2 - 3300) / 9);  // Li-ion 3.3-4.2 V
  s.battery = (uint8_t)constrain(pct, 0, 100);
  return s;
}

void setup() {
  Serial.begin(115200);
  inbox = xQueueCreate(16, sizeof(Packet));
  WiFi.mode(WIFI_STA);
  esp_wifi_set_channel(RADIO_CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) { delay(1000); ESP.restart(); }
  esp_now_peer_info_t peer{};
  memcpy(peer.peer_addr, EVERYONE, 6);
  peer.channel = RADIO_CHANNEL;
  esp_now_add_peer(&peer);
  esp_now_register_recv_cb(onReceive);
  node = new Node(NODE_ID, (uint16_t)esp_random(), radio);
#if NODE_ID != 0
  pinMode(PIN_SOS, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED, OUTPUT);
#if HAS_DHT22
  dht.begin();
#endif
#if HAS_MPU6050
  Wire.begin();
  Wire.beginTransmission(0x68); Wire.write(0x6B); Wire.write(0); Wire.endTransmission();
#endif
#endif
  enableLoopWDT();  // restart the board if loop() ever hangs
}

void loop() {
  Packet p;
  while (xQueueReceive(inbox, &p, 0) == pdTRUE) node->receive(p, millis());
#if NODE_ID != 0
  static uint32_t lastSample = 0;
  if (millis() - lastSample >= 200) {
    lastSample = millis();
    Sample s = readSensors();
    latest = assessor.update(s);
    node->report(latest, s.battery, millis());
  }
  // The local alarm works with or without the network.
  bool beep = latest.level == DANGER && (millis() / 250) % 2;
  digitalWrite(PIN_BUZZER, beep);
  digitalWrite(PIN_LED, latest.level == DANGER ? beep : latest.level == CAUTION ? HIGH : LOW);
#endif
  node->tick(millis());
  delay(5);
}
