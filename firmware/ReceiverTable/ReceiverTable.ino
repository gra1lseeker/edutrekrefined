// EduTrek Receiver Table — приёмник-стол. Определяет ID метки и ближайшую метку.
// ESP32-C3/S3. Выводит в USB Serial:
//     OBS,<RECEIVER_ID>,<TAG>,<millis>,<rssi>     — каждый пакет метки
//     NEAREST,<TAG>,<rssi>,<distance_m>           — раз в секунду: ближайшая метка
//     NEAREST,NONE                                — если меток не слышно
//
// RECEIVER_ID: "R01" для стола 1, "R02" для стола 2.
// Расстояние — грубая оценка по RSSI (лог-дистанционная модель), не точные метры.

#include <Arduino.h>
#include <BLE.h>
#include <atomic>
#include <math.h>

static const char *RECEIVER_ID = "R01";

static constexpr int RSSI_AT_1M = -60;        // RSSI метки на 1 м (калибруется на месте)
static constexpr float PATH_LOSS_N = 2.0f;    // показатель затухания (2.0 = свободное пространство)
static constexpr uint32_t NEAREST_PERIOD_MS = 1000;
static constexpr uint32_t TAG_FRESH_MS = 3000;
static constexpr uint8_t MAX_TAGS = 8;

struct Reading {
  char tag[4];
  int8_t rssi;
  uint32_t receivedAt;
};

struct TagLast {
  char tag[4];
  int rssi;
  uint32_t at;
  bool used;
};

QueueHandle_t readings;
std::atomic<unsigned> droppedPackets{0};
BLEScan scanner;
uint32_t lastScanAttempt;
uint32_t lastNearestAt = 0;
TagLast tags[MAX_TAGS];

void onAdvertisement(const BLEAdvertisedDevice &device) {
  if (!device.haveName()) return;
  const auto advertisedName = device.getName();
  const char *name = advertisedName.c_str();
  // Имя тега: EDU2_T01_XXXXXXXX_XXXX_X — берём "T01" как ID метки.
  if (strncmp(name, "EDU2_", 5) != 0) return;
  Reading sample;
  strncpy(sample.tag, name + 5, 3);
  sample.tag[3] = '\0';
  sample.rssi = (int8_t)device.getRSSI();
  sample.receivedAt = millis();
  if (xQueueSend(readings, &sample, 0) != pdTRUE) {
    droppedPackets.fetch_add(1, std::memory_order_relaxed);
  }
}

void remember(const char *tag, int rssi, uint32_t now) {
  for (uint8_t i = 0; i < MAX_TAGS; ++i) {
    if (tags[i].used && strcmp(tags[i].tag, tag) == 0) {
      tags[i].rssi = rssi;
      tags[i].at = now;
      return;
    }
  }
  for (uint8_t i = 0; i < MAX_TAGS; ++i) {
    if (!tags[i].used) {
      strncpy(tags[i].tag, tag, 4);
      tags[i].rssi = rssi;
      tags[i].at = now;
      tags[i].used = true;
      return;
    }
  }
}

void printNearest(uint32_t now) {
  int best = -1000;
  const char *bestTag = nullptr;
  for (uint8_t i = 0; i < MAX_TAGS; ++i) {
    if (!tags[i].used) continue;
    if (now - tags[i].at > TAG_FRESH_MS) continue;
    if (tags[i].rssi > best) {
      best = tags[i].rssi;
      bestTag = tags[i].tag;
    }
  }
  if (!bestTag) {
    Serial.println("NEAREST,NONE");
    return;
  }
  float distance = powf(10.0f, (RSSI_AT_1M - (float)best) / (10.0f * PATH_LOSS_N));
  if (distance < 0.1f) distance = 0.1f;
  if (distance > 30.0f) distance = 30.0f;
  Serial.printf("NEAREST,%s,%d,%.1f\n", bestTag, best, distance);
}

void setup() {
  Serial.begin(115200);
  readings = xQueueCreate(32, sizeof(Reading));
  if (!readings || !BLE.begin("EDU_TABLE")) {
    Serial.println("ERROR,INIT");
    while (true) delay(1000);
  }
  scanner = BLE.getScan();
  scanner.setActiveScan(false);
  scanner.setInterval(100);
  scanner.setWindow(100);
  scanner.setFilterDuplicates(false);
  scanner.onResult(onAdvertisement);
  lastScanAttempt = millis() - 1000;
  Serial.printf("BOOT,%s\n", RECEIVER_ID);
  Serial.printf("READY,SCAN,%s\n", RECEIVER_ID);
}

void loop() {
  if (!scanner.isScanning() && millis() - lastScanAttempt >= 1000) {
    lastScanAttempt = millis();
    scanner.clearResults();
    if (scanner.start(60000)) {
      Serial.printf("READY,SCAN,%s\n", RECEIVER_ID);
    } else {
      Serial.println("ERROR,SCAN_START");
    }
  }

  const unsigned dropped = droppedPackets.exchange(0, std::memory_order_relaxed);
  if (dropped) Serial.printf("WARN,QUEUE_DROPPED,%u\n", dropped);

  Reading reading;
  if (xQueueReceive(readings, &reading, pdMS_TO_TICKS(20)) == pdTRUE) {
    Serial.printf("OBS,%s,%s,%lu,%d\n", RECEIVER_ID, reading.tag,
                  (unsigned long)reading.receivedAt, (int)reading.rssi);
    remember(reading.tag, reading.rssi, reading.receivedAt);
  }

  const uint32_t now = millis();
  if (now - lastNearestAt >= NEAREST_PERIOD_MS) {
    lastNearestAt = now;
    printNearest(now);
  }
}
