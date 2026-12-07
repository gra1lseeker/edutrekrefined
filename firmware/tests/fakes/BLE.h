#pragma once
#include <string>
struct BLEAdvertisedDevice {
  std::string name;
  int rssi;
  bool haveName() const { return !name.empty(); }
  const std::string &getName() const { return name; }
  int getRSSI() const { return rssi; }
};
struct BLEScan {
  using Callback = void (*)(const BLEAdvertisedDevice &);
  Callback callback{};
  bool scanning{};
  void setActiveScan(bool) {}
  void setInterval(unsigned) {}
  void setWindow(unsigned) {}
  void setFilterDuplicates(bool) {}
  void onResult(Callback handler) { callback = handler; }
  bool isScanning() const { return scanning; }
  void clearResults() {}
  bool start(unsigned) { scanning = true; return true; }
};
struct FakeBLE {
  bool begin(const char *) { return true; }
  BLEScan getScan() const { return {}; }
};
inline FakeBLE BLE;
