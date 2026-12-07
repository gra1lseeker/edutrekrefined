#include <Arduino.h>
#include <BLE.h>
#include <esp_system.h>

// Flash one copy per badge. Set TAG_ID to "T01" or "T02".
static const char *TAG_ID = "T01";
static constexpr uint8_t BUTTON_PIN = 9; // Verify GPIO9 for your SuperMini revision
static constexpr uint32_t DEBOUNCE_MS = 40;
static constexpr uint32_t CLICK_ADVERTISE_MS = 8000;

uint16_t clickNumber = 0;
uint32_t bootId;
bool clickActive = false;
bool advertisementDirty = true;
uint32_t lastAttempt;
uint32_t clickedUntil = 0;
uint32_t lastDebounce = 0;
bool lastButton = HIGH;
bool stableButton = HIGH;
BLEAdvertising advertising;

void publishTagState() {
  char name[25];
  snprintf(name, sizeof(name), "EDU2_%s_%08lX_%04X_%u", TAG_ID,
           (unsigned long)bootId, (unsigned)clickNumber, clickActive ? 1u : 0u);

  BLEAdvertisementData data;
  data.setName(name);
  data.setFlags(BLEAdvFlag::GeneralDisc | BLEAdvFlag::BrEdrNotSupported);
  if (advertising.isAdvertising() && !advertising.stop()) return;
  advertising.setAdvertisementData(data);
  advertisementDirty = !advertising.start();
  if (advertisementDirty) Serial.println("ERROR,ADVERTISING");
}

void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  stableButton = lastButton = digitalRead(BUTTON_PIN);
  if (!BLE.begin("EDU_BADGE")) {
    Serial.println("ERROR,BLE_INIT");
    while (true) delay(1000);
  }
  advertising = BLE.getAdvertising();
  advertising.setInterval(160, 240);
  advertising.setScanResponse(false);
  bootId = esp_random();
  lastAttempt = millis() - 500;
  Serial.printf("READY,TAG,%s\n", TAG_ID);
}

void loop() {
  const uint32_t now = millis();
  const bool button = digitalRead(BUTTON_PIN);
  if (button != lastButton) {
    lastButton = button;
    lastDebounce = now;
  }
  if (now - lastDebounce >= DEBOUNCE_MS && button != stableButton) {
    stableButton = button;
    if (stableButton == LOW) {
      ++clickNumber;
      clickedUntil = now + CLICK_ADVERTISE_MS;
      clickActive = true;
      advertisementDirty = true;
      Serial.printf("CLICK,%s,%u\n", TAG_ID, (unsigned)clickNumber);
    }
  }
  if (clickActive && (int32_t)(now - clickedUntil) >= 0) {
    clickActive = false;
    advertisementDirty = true;
  }
  if (advertisementDirty && now - lastAttempt >= 500) {
    lastAttempt = now;
    publishTagState();
  }
  delay(5);
}
