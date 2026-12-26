#pragma once

// Fault injection for the store tests: the linker wraps the ESP-IDF calls below (--wrap, see CMakeLists.txt), and each
// one goes through to the real function unless a test armed it here.

#include <esp_err.h>

#include <cstdint>
#include <string>

namespace Faults {
  // The next `count` calls (kAlways: every one) that match fail.
  inline constexpr int kAlways = -1;

  struct Fault {
    std::string where;  // the partition, or the key for a write or read; empty matches any
    int count = 0;
    int skip  = 0;  // let this many matching calls through first
    esp_err_t error = ESP_FAIL;

    bool hit(const char* name)
    {
      if (count == 0 || (!where.empty() && where != name)) return false;
      if (skip > 0) {
        --skip;
        return false;
      }
      if (count > 0) --count;
      return true;
    }
  };

  extern std::string hiddenPartition;  // not in the partition table; "cfg" makes a 1.x layout of the test table
  extern Fault nvsInit;                // nvs_flash_init_partition, by partition
  extern Fault nvsOpen;                // nvs_open_from_partition, by partition
  extern Fault nvsSet;                 // nvs_set_u8 / _blob / _str, by key
  extern Fault nvsGet;                 // nvs_get_str, by key
  extern Fault erase;                  // esp_partition_erase_range, by partition
  extern Fault read;                   // esp_partition_read, by partition
  extern uint32_t uptimeSeconds;       // added to the tick count

  void reset();

  // What esp_restart() throws instead of ending the test run
  struct Restarted { };
}  // namespace Faults
