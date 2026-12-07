#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <string>
#include <vector>

inline uint32_t testClock = 0;
inline uint32_t millis() { return testClock; }
inline void delay(uint32_t ms) { testClock += ms; }

struct SerialCapture {
  std::string output;
  void begin(int) {}
  void println(const char *s) { output += s; output += '\n'; }
  template <typename... Args>
  void printf(const char *format, Args... args) {
    char line[160];
    int length = std::snprintf(line, sizeof(line), format, args...);
    if (length < 0 || static_cast<size_t>(length) >= sizeof(line))
      throw std::runtime_error("unexpected serial record");
    output.append(line, length);
  }
};
inline SerialCapture Serial;

struct SampleQueue {
  size_t capacity = 0;
  size_t itemSize = 0;
  std::deque<std::vector<unsigned char>> items;
};
using QueueHandle_t = SampleQueue *;
inline SampleQueue testQueue;
constexpr int pdTRUE = 1;
inline unsigned pdMS_TO_TICKS(unsigned ms) { return ms; }
inline QueueHandle_t xQueueCreate(size_t capacity, size_t itemSize) {
  testQueue = {capacity, itemSize, {}};
  return &testQueue;
}
inline int xQueueSend(QueueHandle_t queue, const void *value, unsigned) {
  if (queue->items.size() >= queue->capacity) return 0;
  auto bytes = static_cast<const unsigned char *>(value);
  queue->items.emplace_back(bytes, bytes + queue->itemSize);
  return pdTRUE;
}
inline int xQueueReceive(QueueHandle_t queue, void *target, unsigned timeout) {
  if (queue->items.empty()) { testClock += timeout; return 0; }
  std::memcpy(target, queue->items.front().data(), queue->itemSize);
  queue->items.pop_front();
  return pdTRUE;
}
