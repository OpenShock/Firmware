#pragma once

// The flash under the store. Every write and erase that NVS, littlefs or the store itself makes is counted, and one of
// them can be the last before the power goes, or can fail. The linker wraps the ESP-IDF calls (CMakeLists.txt).

#include <esp_partition.h>

#include <cstdint>
#include <string>
#include <vector>

namespace Flash {
  // How far the operation gets during which the power goes
  enum class Tear : uint8_t {
    None,  // not started
    Half,  // the first half of its bytes; an erase leaves the second half of its last sector
    Done,  // through, but nothing after it
  };

  /// @brief Cuts the power in the `operation`th (from 1) write or erase from now. Until PowerOn() the flash then keeps
  ///        what it has: every later write and erase fails. The code under test runs on, to no effect.
  void CutPowerAt(int operation, Tear tear);
  /// @brief Makes `count` operations from the `operation`th on fail without touching flash; the ones after them work.
  void FailAt(int operation, int count = 1);
  /// @brief Disarms both, and counts from zero.
  void PowerOn();

  [[nodiscard]] bool PowerIsOff();
  [[nodiscard]] bool WasHit();      // whether an armed cut or failure happened, since it was armed
  [[nodiscard]] bool TakeFailed();  // whether an operation failed since the last call, for whatever reason

  /// @brief The partition table: whether `config` has been retyped as `cfg`, in place.
  extern bool retyped;

  const esp_partition_t* Shared();  // `nvs`
  const esp_partition_t* Config();  // `config`, or `cfg` once retyped: the same 12 KiB

  using Image = std::vector<uint8_t>;
  // Both partitions and the table, as they are on flash. Writing one back needs NVS to be closed.
  struct State {
    Image shared, config;
    bool retyped;
  };
  State Save();
  void Restore(const State& state);

  Image Read(const esp_partition_t* partition);
  void Write(const esp_partition_t* partition, const Image& image);
  [[nodiscard]] bool Holds(const esp_partition_t* partition, const std::string& text);

  // What esp_restart() throws
  struct Restarted { };
}  // namespace Flash
