// Run the real receiver callback and loop with a virtual clock, BLE and FIFO.
#include "../Receiver/Receiver.ino"
#include <cassert>

static void packet(const char *name, uint32_t arrival, uint32_t processed) {
  assert(processed >= arrival && arrival >= testClock);
  testClock = arrival;
  scanner.callback({name, -60});
  testClock = processed;
  loop();
}

int main() {
  testClock = 0;
  setup();
  loop();
  assert(Serial.output == "READY,SCAN,S01\n");
  const char *idleA = "EDU2_T01_00000001_0000_0";
  const char *idleB = "EDU2_T02_00000001_0000_0";
  const char *clickA = "EDU2_T01_00000001_0001_1";
  const char *clickB = "EDU2_T02_00000001_0001_1";
  packet(idleA, 100, 100);
  packet(idleB, 100, 100);
  Serial.output.clear();

  // Оба тега рядом. Нажатие на T01 фиксирует обмен сразу.
  packet(clickA, 1000, 2500);
  for (uint32_t t : {3000u, 6000u, 9000u}) {
    packet(t < 9000 ? clickA : "EDU2_T01_00000001_0001_0", t, t);
    packet(idleB, t, t);
  }
  // Нажатие на T02 при рядом стоящем T01 — тоже обмен.
  packet(clickB, 11001, 11001);
  assert(Serial.output ==
         "CLICK_SEEN,S01,T01,-60,1000\n"
         "CONTACT_EXCHANGE,T01,T02,1000,S01\n"
         "CLICK_SEEN,S01,T02,-60,11001\n"
         "CONTACT_EXCHANGE,T01,T02,11001,S01\n");

  for (uint32_t t : {14500u, 17500u, 20000u}) {
    packet("EDU2_T01_00000001_0001_0", t, t);
    packet(t < 19001 ? clickB : "EDU2_T02_00000001_0001_0", t, t);
  }
  Serial.output.clear();
  // Новое нажатие T01 при рядом стоящем T02.
  packet("EDU2_T01_00000001_0002_1", 21000, 22700);
  assert(Serial.output ==
         "CLICK_SEEN,S01,T01,-60,21000\n"
         "CONTACT_EXCHANGE,T01,T02,21000,S01\n");
}