// EduTrek BLE Analyzer v4 - ESP32-C3 OLED 0.42", Arduino ESP32 Core 4.0.0
// Receiver only. Sender EDU_TAG_001 remains unchanged.
// v4.1 fix: BUTTON_GPIO avoids Arduino Core 4.0 BOOT_PIN collision.
#include <Arduino.h>
#include <U8g2lib.h>
#include <BLE.h>
#include <math.h>

static const char *TARGET_NAME = "EDU_TAG_001";
static constexpr uint8_t BUTTON_GPIO = 9;
static constexpr uint32_t WINDOW_MS = 5000;
static constexpr uint32_t NO_SIGNAL_MS = 2500;
static constexpr uint32_t DEBOUNCE_MS = 35;
static constexpr uint32_t DOUBLE_MS = 380;
static constexpr uint32_t LONG_MS = 1700;
static constexpr float CHANGE_THRESHOLD_DB = 7.0f;
static constexpr uint8_t CHANGE_CONFIRM_WINDOWS = 2;
static constexpr size_t MAX_WINDOW_SAMPLES = 128;

U8G2_SSD1306_72X40_ER_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE, 6, 5);
BLEScan scanner;

struct Measurement {
  uint32_t ms;
  int8_t rssi;
};
QueueHandle_t readings = nullptr;
bool bleReady = false;

uint32_t experimentId = 1;
uint32_t markerId = 0;
uint32_t windowStart = 0;
uint32_t lastSeen = 0;
bool everSeen = false;
bool signalLost = false;
uint32_t lostSince = 0;
uint32_t windowsWithoutSignal = 0;
uint32_t queueDrops = 0;

int8_t values[MAX_WINDOW_SAMPLES];
size_t sampleCount = 0;
uint32_t lastWindowCount = 0;
float lastMedian = NAN;
float lastMean = NAN;
float lastStd = NAN;
int lastRSSI = -127;

bool baselineValid = false;
float baselineMedian = NAN;
uint8_t pendingChange = 0;

uint8_t screenPage = 0;
uint32_t displayRefresh = 0;
uint32_t flashUntil = 0;
char flashText[22] = "";

bool rawState = HIGH;
bool stableState = HIGH;
uint32_t rawChangedAt = 0;
uint32_t downAt = 0;
uint32_t firstClickAt = 0;
bool clickPending = false;

void flash(const char *s) {
  snprintf(flashText, sizeof(flashText), "%s", s);
  flashUntil = millis() + 850;
}

void renderOLED() {
  char a[24], b[24], c[24];
  oled.clearBuffer();
  oled.setFont(u8g2_font_5x7_tf);
  if ((int32_t)(flashUntil - millis()) > 0) {
    oled.drawStr(0, 11, "EVENT");
    oled.setFont(u8g2_font_6x10_tf);
    oled.drawStr(0, 29, flashText);
    oled.sendBuffer();
    return;
  }

  if (screenPage == 0) {
    snprintf(a, sizeof(a), "E%lu RX", (unsigned long)experimentId);
    if (signalLost) snprintf(b, sizeof(b), "NO SIGNAL");
    else if (isnan(lastMedian)) snprintf(b, sizeof(b), "MED: --");
    else snprintf(b, sizeof(b), "MED:%d", (int)roundf(lastMedian));
    snprintf(c, sizeof(c), "PKT:%lu/5s", (unsigned long)lastWindowCount);
  } else {
    snprintf(a, sizeof(a), "E%lu STATS", (unsigned long)experimentId);
    if (isnan(lastStd)) snprintf(b, sizeof(b), "SD: --");
    else snprintf(b, sizeof(b), "SD:%.1f", lastStd);
    if (!everSeen) snprintf(c, sizeof(c), "NO DATA");
    else snprintf(c, sizeof(c), "GAP:%lus", (unsigned long)((millis() - lastSeen)/1000));
  }
  oled.drawStr(0, 9, a);
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(0, 23, b);
  oled.setFont(u8g2_font_5x7_tf);
  oled.drawStr(0, 37, c);
  oled.sendBuffer();
}

// 10 CSV columns: type,time_ms,exp_id,rssi_dbm,count,median_dbm,stddev_db,min_dbm,max_dbm,info
void eventLine(const char *type, uint32_t ms, const char *info) {
  Serial.printf("%s,%lu,%lu,,,,,,,%s\n", type,
    (unsigned long)ms, (unsigned long)experimentId, info);
}

void resetExperiment(uint32_t at) {
  // A new experiment starts with a fresh statistics baseline and a new ID.
  experimentId++;
  markerId = 0;
  windowStart = at;
  sampleCount = 0;
  lastWindowCount = 0;
  lastMedian = NAN;
  lastMean = NAN;
  lastStd = NAN;
  lastRSSI = -127;
  baselineValid = false;
  pendingChange = 0;
  windowsWithoutSignal = 0;
  signalLost = false;
  everSeen = false;
  lastSeen = at;
  // Drain any readings from the previous experiment.
  if (readings) xQueueReset(readings);
  eventLine("EXPERIMENT_START", at, "NEW");
  char msg[20];
  snprintf(msg, sizeof(msg), "EXP %lu", (unsigned long)experimentId);
  flash(msg);
}

void shortClick(uint32_t now) {
  markerId++;
  char info[24];
  snprintf(info, sizeof(info), "M%lu", (unsigned long)markerId);
  eventLine("MARK", now, info);
  flash(info);
}

void onButtonRelease(uint32_t now, uint32_t pressedMs) {
  if (pressedMs >= LONG_MS) {
    clickPending = false;
    screenPage ^= 1;
    eventLine("PAGE", now, screenPage ? "STATS" : "LIVE");
    flash(screenPage ? "STATS" : "LIVE");
    return;
  }
  if (clickPending && (now - firstClickAt <= DOUBLE_MS)) {
    clickPending = false;
    eventLine("EXPERIMENT_END", now, "BUTTON");
    resetExperiment(now);
    return;
  }
  clickPending = true;
  firstClickAt = now;
}

void processButton(uint32_t now) {
  bool r = digitalRead(BUTTON_GPIO);
  if (r != rawState) {
    rawState = r;
    rawChangedAt = now;
  }
  if (now - rawChangedAt >= DEBOUNCE_MS && r != stableState) {
    stableState = r;
    if (r == LOW) downAt = now;
    else onButtonRelease(now, now - downAt);
  }
  if (clickPending && now - firstClickAt > DOUBLE_MS) {
    clickPending = false;
    shortClick(firstClickAt);
  }
}

void onAdvertisement(const BLEAdvertisedDevice &dev) {
  if (!dev.haveName() || dev.getName() != TARGET_NAME || readings == nullptr) return;
  Measurement m{millis(), (int8_t)dev.getRSSI()};
  if (xQueueSend(readings, &m, 0) != pdTRUE) {
    // Note: callback/task may run independently; this is diagnostic only.
    queueDrops++;
  }
}

void consumeReading(const Measurement &m) {
  if (signalLost) {
    char info[24];
    snprintf(info, sizeof(info), "GAP_MS_%lu", (unsigned long)(m.ms-lostSince));
    eventLine("SIGNAL_BACK", m.ms, info);
    signalLost = false;
  }
  everSeen = true;
  lastSeen = m.ms;
  lastRSSI = m.rssi;
  Serial.printf("PKT,%lu,%lu,%d,,,,,,\n", (unsigned long)m.ms,
                (unsigned long)experimentId, (int)m.rssi);
  if (sampleCount < MAX_WINDOW_SAMPLES) values[sampleCount++] = m.rssi;
}

void finishWindow(uint32_t now) {
  size_t n = sampleCount;
  lastWindowCount = (uint32_t)n;
  if (n == 0) {
    windowsWithoutSignal++;
    lastMedian = NAN;
    lastMean = NAN;
    lastStd = NAN;
    Serial.printf("WINDOW,%lu,%lu,,0,,,,,EMPTY\n",
      (unsigned long)now, (unsigned long)experimentId);
    pendingChange = 0;
  } else {
    int8_t sorted[MAX_WINDOW_SAMPLES];
    double sum = 0, sumSq = 0;
    int minV = values[0], maxV = values[0];
    for (size_t i=0; i<n; i++) {
      int v = values[i];
      sorted[i] = values[i];
      sum += v;
      sumSq += (double)v*v;
      if (v < minV) minV = v;
      if (v > maxV) maxV = v;
    }
    // Insertion sort: very small 5-second sample (usually ~16 entries).
    for (size_t i=1; i<n; i++) {
      int8_t x=sorted[i];
      size_t j=i;
      while (j>0 && sorted[j-1]>x) { sorted[j]=sorted[j-1]; j--; }
      sorted[j]=x;
    }
    double mean = sum/n;
    double variance = (sumSq - sum*sum/n)/(n>1 ? n-1 : 1);
    if (variance < 0) variance=0;
    double sd = sqrt(variance);
    double median = (n%2) ? sorted[n/2] : (sorted[n/2-1]+sorted[n/2])/2.0;
    lastMean=(float)mean;
    lastMedian=(float)median;
    lastStd=(float)sd;
    Serial.printf("WINDOW,%lu,%lu,%.2f,%lu,%.2f,%.2f,%d,%d,OK\n",
      (unsigned long)now, (unsigned long)experimentId, mean,
      (unsigned long)n, median, sd, minV, maxV);

    // Require 2 consecutive strong departures from the current stable baseline.
    if (!baselineValid) {
      baselineMedian=(float)median;
      baselineValid=true;
    } else {
      float delta=(float)median-baselineMedian;
      if (fabsf(delta) >= CHANGE_THRESHOLD_DB) {
        if (++pendingChange >= CHANGE_CONFIRM_WINDOWS) {
          char info[32];
          snprintf(info,sizeof(info),"DELTA_%+.1f_DB",delta);
          eventLine("RSSI_CHANGE",now,info);
          flash("RSSI CHANGE");
          baselineMedian=(float)median;
          pendingChange=0;
        }
      } else {
        pendingChange=0;
        // Slowly track natural drift but not single-window spikes.
        baselineMedian=0.9f*baselineMedian+0.1f*(float)median;
      }
    }
  }
  sampleCount=0;
  windowStart=now;
}

void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_GPIO, INPUT_PULLUP);
  oled.begin();
  flash("STARTING");
  renderOLED();
  readings = xQueueCreate(128, sizeof(Measurement));
  if (!readings) { Serial.println("ERROR: queue"); flash("QUEUE ERROR"); return; }
  if (!BLE.begin("EDU_RECEIVER")) { Serial.println("ERROR: BLE init"); flash("BLE ERROR"); return; }
  scanner = BLE.getScan();
  scanner.setActiveScan(false);
  scanner.setInterval(100);
  scanner.setWindow(100);
  scanner.setFilterDuplicates(false);
  scanner.onResult(onAdvertisement);
  Serial.println("type,time_ms,exp_id,rssi_dbm,count,median_dbm,stddev_db,min_dbm,max_dbm,info");
  eventLine("EXPERIMENT_START", millis(), "BOOT");
  windowStart = millis();
  if (!scanner.start(60000)) { Serial.println("ERROR: scan start"); flash("SCAN ERROR"); return; }
  bleReady = true;
}

void loop() {
  uint32_t now=millis();
  processButton(now);
  if (!bleReady) { if (now-displayRefresh>=250) {renderOLED();displayRefresh=now;} delay(10); return; }
  Measurement m;
  while (xQueueReceive(readings,&m,0)==pdTRUE) consumeReading(m);
  now=millis();
  if (everSeen && !signalLost && now-lastSeen>=NO_SIGNAL_MS) {
    signalLost=true;
    lostSince=lastSeen;
    eventLine("NO_SIGNAL",now,"NO_EVENTS_2500MS");
    flash("NO SIGNAL");
  }
  if (now-windowStart>=WINDOW_MS) finishWindow(now);
  if (!scanner.isScanning()) {
    scanner.clearResults();
    if (!scanner.start(60000)) Serial.println("ERROR: scan restart");
  }
  if (now-displayRefresh>=250) {renderOLED();displayRefresh=now;}
  delay(10);
}
