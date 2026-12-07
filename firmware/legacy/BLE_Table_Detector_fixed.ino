// EduTrek BLE Table Detector - quick prototype for ESP32-C3 OLED 72x40
// Arduino ESP32 Core 4.0.0, U8g2 installed. Receiver only.
// The TX board keeps advertising EDU_TAG_001 unchanged.
#include <Arduino.h>
#include <U8g2lib.h>
#include <BLE.h>

static const char* TAG = "EDU_TAG_001";
static constexpr uint32_t WINDOW_MS = 2000;
static constexpr uint32_t LOST_MS = 4000;
static constexpr int NEAR_LIMIT = -82;  // median >= -82 => NEAR
static constexpr int FAR_LIMIT = -90;   // median <= -90 => FAR
static constexpr int CONFIRM_WINDOWS = 2;

U8G2_SSD1306_72X40_ER_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE, 6, 5);
BLEScan scanner;

struct Reading { uint32_t t; int8_t rssi; };
QueueHandle_t queueRSSI = nullptr;
bool running = false;

int8_t samples[64];
size_t sampleCount = 0;
uint32_t windowAt = 0;
uint32_t lastSeenAt = 0;
bool seen = false;
int lastMedian = -127;
int lastCount = 0;

enum State : uint8_t { SEARCHING, NEAR, MAYBE, FAR, LOST };
State state = SEARCHING;
State candidate = SEARCHING;
int consecutive = 0;

const char* stateText(State s) {
  switch (s) {
    case NEAR: return "NEAR";
    case MAYBE: return "MIDDLE";
    case FAR: return "FAR";
    case LOST: return "NO SIGNAL";
    default: return "SCANNING";
  }
}

void showScreen() {
  oled.clearBuffer();
  oled.setFont(u8g2_font_5x7_tf);
  oled.drawStr(0, 8, "EDUTREK RX");
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(0, 22, stateText(state));
  char bottom[24];
  if (lastMedian == -127) snprintf(bottom, sizeof(bottom), "RSSI --");
  else snprintf(bottom, sizeof(bottom), "%d dBm", lastMedian);
  oled.setFont(u8g2_font_5x7_tf);
  oled.drawStr(0, 36, bottom);
  oled.sendBuffer();
}

void updateState(State next, uint32_t now) {
  if (next == candidate) ++consecutive;
  else { candidate = next; consecutive = 1; }
  if (consecutive >= CONFIRM_WINDOWS && next != state) {
    state = next;
    Serial.printf("STATE,%lu,%s,%d\n", (unsigned long)now, stateText(state), lastMedian);
    showScreen();
  }
}

void onAdvertisement(const BLEAdvertisedDevice& dev) {
  if (queueRSSI == nullptr || !dev.haveName() || dev.getName() != TAG) return;
  Reading x{millis(), (int8_t)dev.getRSSI()};
  xQueueSend(queueRSSI, &x, 0);
}

void finishWindow(uint32_t now) {
  lastCount = (int)sampleCount;
  if (sampleCount) {
    // Sort small buffer to obtain robust median.
    for (size_t i = 1; i < sampleCount; ++i) {
      int8_t value = samples[i];
      size_t j = i;
      while (j > 0 && samples[j - 1] > value) {
        samples[j] = samples[j - 1]; --j;
      }
      samples[j] = value;
    }
    if (sampleCount % 2) lastMedian = samples[sampleCount / 2];
    else lastMedian = ((int)samples[sampleCount/2 - 1] + (int)samples[sampleCount/2]) / 2;
    State next = lastMedian >= NEAR_LIMIT ? NEAR : (lastMedian <= FAR_LIMIT ? FAR : MAYBE);
    updateState(next, now);
  } else if (!seen || now - lastSeenAt >= LOST_MS) {
    lastMedian = -127;
    updateState(LOST, now);
  }
  Serial.printf("WINDOW,%lu,%d,%d,%s\n", (unsigned long)now, lastMedian, lastCount, stateText(state));
  sampleCount = 0;
  windowAt = now;
  showScreen();
}

void setup() {
  Serial.begin(115200);
  oled.begin();
  showScreen();
  queueRSSI = xQueueCreate(128, sizeof(Reading));
  if (!queueRSSI) { Serial.println("ERROR,QUEUE"); return; }
  if (!BLE.begin("EDU_RECEIVER")) { Serial.println("ERROR,BLE_INIT"); return; }
  scanner = BLE.getScan();
  scanner.setActiveScan(false);
  scanner.setInterval(100);
  scanner.setWindow(100);
  scanner.setFilterDuplicates(false);
  scanner.onResult(onAdvertisement);
  Serial.println("type,time_ms,rssi_or_state,count,level");
  windowAt = millis();
  running = static_cast<bool>(scanner.start(60000));
  if (!running) Serial.println("ERROR,SCAN_START");
}

void loop() {
  if (!running) { delay(100); return; }
  Reading r;
  while (xQueueReceive(queueRSSI, &r, 0) == pdTRUE) {
    seen = true;
    lastSeenAt = r.t;
    if (sampleCount < 64) samples[sampleCount++] = r.rssi;
  }
  uint32_t now = millis();
  if (now - windowAt >= WINDOW_MS) finishWindow(now);
  if (!scanner.isScanning()) {
    scanner.clearResults();
    if (!static_cast<bool>(scanner.start(60000))) Serial.println("ERROR,SCAN_RESTART");
  }
  delay(10);
}
