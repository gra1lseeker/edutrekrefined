#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

constexpr int NEAR_RSSI = -78;
constexpr uint32_t PRESENCE_MS = 4000;

struct BadgePacket {
  unsigned index;
  unsigned epoch;
  unsigned click;
  bool active;
};

inline bool parseBadge(const char *name, BadgePacket &packet) {
  if (std::strlen(name) != 24 || std::strncmp(name, "EDU2_T0", 7) != 0 ||
      (name[7] != '1' && name[7] != '2') || name[8] != '_' ||
      name[17] != '_' || name[22] != '_') return false;
  constexpr char hex[] = "0123456789ABCDEFabcdef";
  if (std::strspn(name + 9, hex) != 8 || std::strspn(name + 18, hex) != 4) return false;
  unsigned id = 0, epoch = 0, click = 0;
  char active = 0;
  int end = 0;
  if (std::sscanf(name, "EDU2_T%2u_%8x_%4x_%c%n", &id, &epoch, &click, &active, &end) != 4 ||
      end != 24 || name[end] != '\0' || id < 1 || id > 2 || (active != '0' && active != '1')) {
    return false;
  }
  packet = {id - 1, epoch, click, active == '1'};
  return true;
}

class BadgeEvents {
 public:
  enum Event { Enter = 1, Click = 2, Exchange = 4 };

  bool expire(unsigned index, uint32_t now) {
    auto &tag = tags[index];
    if (!tag.near || now - tag.nearAt < PRESENCE_MS) return false;
    tag.near = false;
    return true;
  }

  unsigned observe(const BadgePacket &packet, int rssi, uint32_t now) {
    if (rssi < -127 || rssi > 20) return 0;
    auto &tag = tags[packet.index];
    unsigned events = 0;

    if (rssi >= NEAR_RSSI) {
      if (!tag.near) events |= Enter;
      tag.near = true;
      tag.nearAt = now;
    }

    if (!tag.initialized || tag.epoch != packet.epoch) {
      tag.initialized = true;
      tag.epoch = packet.epoch;
      tag.click = packet.click;
      return events;
    }

    const auto advance = static_cast<uint16_t>(packet.click - tag.click);
    if (advance == 0 || advance >= 0x8000) return events;
    tag.click = packet.click;
    if (!packet.active) return events;

    events |= Click;
    const auto &other = tags[1 - packet.index];
    const bool selfNear = tag.near && now - tag.nearAt < PRESENCE_MS;
    const bool otherNear = other.near && now - other.nearAt < PRESENCE_MS;
    if (selfNear && otherNear) events |= Exchange;
    return events;
  }

  bool isNear(unsigned index, uint32_t now) const {
    const auto &tag = tags[index];
    return tag.near && now - tag.nearAt < PRESENCE_MS;
  }

 private:
  struct TagState {
    bool near = false;
    uint32_t nearAt = 0;
    bool initialized = false;
    unsigned epoch = 0;
    unsigned click = 0;
  } tags[2];
};