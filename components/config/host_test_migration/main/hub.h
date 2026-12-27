#pragma once

// A hub on the emulated flash (flash.h): what 1.x firmware leaves on it, this firmware's boots, and its migration step.

#include "config_values.h"
#include "flash.h"

#include <cstdint>
#include <span>
#include <vector>

namespace Hub {
  using File = std::vector<uint8_t>;

  /// @brief A blank 1.x hub: the 1.x table, both partitions erased.
  void Erase();

  /// @brief Runs 1.x firmware that saves `file`: it formats a partition that does not mount, and rewrites /config in
  ///        place ("wb"). Every save before the last one stays in littlefs' log, as on a hub. False when it does not fit.
  bool SaveOn1x(std::span<const uint8_t> file);
  /// @brief The file as 1.x would read it; empty when there is none.
  File FileOn1x();
  /// @brief What ESP-IDF and the Arduino core keep in the shared nvs of a 1.x hub: the PHY calibration, and the WiFi
  ///        driver's store with the password in it.
  void FillSharedNvsOn1x();
  inline constexpr const char* kDriverSecret = "driver-stored-psk";

  /// @brief Restarts the hub, with the power back on: closes NVS and boots.
  void Boot();
  /// @brief Closes NVS as a restart does, for tests that go on to edit flash.
  void PowerDown();

  /// @brief The config step of the storage migration task, with its try counted. True when it restarted the hub.
  bool MigrateTable();

  /// @brief Boots, and migrates, until the config is in `cfg` for good. Checks on every boot that the hub runs
  ///        `expected`; only one on which a write failed may run on the defaults instead, and then without a store to
  ///        save them to. Power that is off comes back with the next boot.
  void FinishMigration(const ConfigTest::Full& expected, const char* context);

  /// @brief The config as one string, for telling whole configs apart.
  std::string Running();
  std::string Decoded(const File& file);  // what this firmware makes of a 1.x file
}  // namespace Hub
