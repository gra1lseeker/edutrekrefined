#include <Arduino.h>
#include <BLE.h>
#include <atomic>
#include "BadgeEvents.h"

struct Observation {
  BadgePacket packet;
  int rssi;
  uint32_t receivedAt;
};

QueueHandle_t observations;
std::atomic<unsigned> droppedPackets{0};
BLEScan scanner;
BadgeEvents badges;
uint32_t lastScanAttempt;
constexpr char STAND[] = "S01";

void onAdvertisement(const BLEAdvertisedDevice &device) {
  if (!device.haveName()) return;
  auto name = device.getName();
  Observation sample;
  if (!parseBadge(name.c_str(), sample.packet)) return;
  sample.rssi = device.getRSSI();
  sample.receivedAt = millis();
  if (xQueueSend(observations, &sample, 0) != pdTRUE) {
    droppedPackets.fetch_add(1, std::memory_order_relaxed);
  }
}

void expirePresence(uint32_t now) {
  for (unsigned index = 0; index < 2; ++index) {
    if (badges.expire(index, now)) {
      Serial.printf("LEAVE,%s,T%02u,%lu\n", STAND, index + 1, (unsigned long)now);
    }
  }
}

void setup() {
  Serial.begin(115200);
  observations = xQueueCreate(32, sizeof(Observation));
  if (!observations || !BLE.begin("EDU_STATION")) {
    Serial.println("ERROR,INIT");
    while (true) delay(1000);
  }
  scanner = BLE.getScan();
  scanner.setActiveScan(false);
  scanner.setInterval(100);
  scanner.setWindow(100);
  scanner.setFilterDuplicates(false);
  scanner.onResult(onAdvertisement);
  Serial.printf("BOOT,%s\n", STAND);
  lastScanAttempt = millis() - 1000;
}

void loop() {
  if (!scanner.isScanning() && millis() - lastScanAttempt >= 1000) {
    lastScanAttempt = millis();
    scanner.clearResults();
    if (scanner.start(60000)) Serial.printf("READY,SCAN,%s\n", STAND);
    else Serial.println("ERROR,SCAN_START");
  }

  const unsigned dropped = droppedPackets.exchange(0, std::memory_order_relaxed);
  if (dropped) Serial.printf("WARN,QUEUE_DROPPED,%u\n", dropped);

  Observation sample;
  // Expire only up to the start of an empty wait. A packet queued during the
  // wait carries a later capture time; USB output may delay its processing.
  const uint32_t idleAt = millis();
  if (xQueueReceive(observations, &sample, pdMS_TO_TICKS(20)) != pdTRUE) {
    expirePresence(idleAt);
    return;
  }
  if (millis() - sample.receivedAt >= PRESENCE_MS) return;
  const uint32_t now = sample.receivedAt;
  expirePresence(now);
  const unsigned events = badges.observe(sample.packet, sample.rssi, now);
  const unsigned id = sample.packet.index + 1;
  Serial.printf("OBS,%s,T%02u,%lu,%d\n", STAND, id, (unsigned long)now, sample.rssi);
  if (events & BadgeEvents::Enter)
    Serial.printf("ENTER,%s,T%02u,%d,%lu\n", STAND, id, sample.rssi, (unsigned long)now);
  if (events & BadgeEvents::Click)
    Serial.printf("CLICK_SEEN,%s,T%02u,%d,%lu\n", STAND, id, sample.rssi, (unsigned long)now);
  if (events & BadgeEvents::Exchange)
    Serial.printf("CONTACT_EXCHANGE,T01,T02,%lu,%s\n", (unsigned long)now, STAND);
}
