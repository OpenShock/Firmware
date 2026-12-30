#pragma once

// The flash under the store. Every write and erase NVS makes is counted, and one of them can be the last before the
// power goes, or can fail. The linker wraps the ESP-IDF calls (CMakeLists.txt). Nothing happens until one is armed.

#include <cstdint>
#include <vector>

namespace Flash {
  // How far the operation gets during which the power goes
  enum class Tear : uint8_t {
    None,  // not started
    Half,  // the first half of its bytes; an erase leaves the second half of its last sector
    Done,  // through, but nothing after it
  };
  inline constexpr Tear kTears[] = {Tear::None, Tear::Half, Tear::Done};

  /// @brief Cuts the power in the `operation`th (from 1) write or erase from now. Until PowerOn() the flash then keeps
  ///        what it has: every later write and erase fails. The code under test runs on, to no effect.
  void CutPowerAt(int operation, Tear tear);
  /// @brief Makes `count` operations from the `operation`th on fail without touching flash; the ones after them work.
  void FailAt(int operation, int count = 1);
  /// @brief Disarms both.
  void PowerOn();

  [[nodiscard]] bool PowerIsOff();
  [[nodiscard]] bool WasHit();  // whether the armed cut or failure happened, since it was armed

  // Both NVS partitions as they are on flash. Writing them back needs NVS to be closed.
  struct State {
    std::vector<uint8_t> shared, cfg;
  };
  State Save();
  void Restore(const State& state);
}  // namespace Flash
