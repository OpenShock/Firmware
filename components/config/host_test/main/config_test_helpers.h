#pragma once

// Shared helpers for the config host tests. The suite runs the config framework (components/config) together with
// every module's section (device_control's rf and estop, core's wifi, backend and otaUpdate, captive_portal's
// captivePortal, serial_console's serialInput), so it checks the store as the firmware assembles it: over ESP-IDF's
// real NVS on the linux flash emulation, with the 1.x littlefs file faked by stubs/fs/LfsPartition.h.
#include "config_values.h"

#include "fs/LfsPartition.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ConfigTest {
  // Erases the `cfg` and shared `nvs` partitions and the fake 1.x file, and disarms every fault: a hub with nothing
  // stored.
  void WipeStore();

  // WipeStore + Config::Init: a hub booting on the defaults, which Init writes to the store.
  void InitDefault();

  // Boots as a 1.x hub would after installing this firmware: nothing in NVS, `data` as its config file
  // (nullptr = no file). Returns whether Init imported the file (as opposed to falling back to defaults).
  bool InitFromLegacy(const uint8_t* data, std::size_t size);
  inline bool InitFromLegacy(const std::vector<uint8_t>& data)
  {
    return InitFromLegacy(data.data(), data.size());
  }

  // A reboot: Config::Init again on whatever the store holds.
  void Reload();

  // Writes `config` to the store as the firmware leaves it, then Reload()s: a hub running it.
  void InitWith(const Full& config);

  // The number of entries the `cfg` partition has in use: unchanged across a save that changes nothing.
  std::size_t UsedEntries();

  // Whether `ns` exists in `partition`: it was created by a write once, and stays even when every key of it has since
  // been erased.
  bool NamespaceExists(const char* partition, const char* ns);

  // The number of keys in `ns` of `partition`; 0 for a namespace that does not exist.
  std::size_t KeyCount(const char* partition, const char* ns);
}  // namespace ConfigTest
