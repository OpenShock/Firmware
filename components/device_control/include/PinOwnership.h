#pragma once

#include "SimpleMutex.h"

#include <hal/gpio_types.h>

#include <cstdint>
#include <vector>

namespace OpenShock::PinOwnership {
  enum class Role : uint8_t {
    RfTx,
    EStop,
    MonoLed,
    RgbLed
  };
  enum class Status : uint8_t {
    Available,
    Invalid,
    NoPullUp,
    MonoLed,
    RgbLed,
    RfTx,
    EStop
  };

  // Saved pins are reserved for the next boot, even for a disabled E-Stop. A failed
  // rollback or a pending restart can leave different pins in use right now.
  struct Snapshot {
    gpio_num_t savedRf;
    gpio_num_t savedEStop;
    gpio_num_t liveRf;
    gpio_num_t liveEStop;

    [[nodiscard]] Status Check(Role role, gpio_num_t pin) const;
    // A legacy saved RF conflict must not prevent the safety input starting first.
    [[nodiscard]] Status CheckEStopAtBoot() const;
    [[nodiscard]] std::vector<int8_t> AvailablePins(Role role) const;
  };

  // Read() is for displaying choices. Writers must recheck under Lock() and hold
  // it through hardware setup, persistence and rollback. Take it before driver locks.
  [[nodiscard]] Snapshot Read();
  SimpleMutex& Lock();
  [[nodiscard]] Snapshot ReadLocked();
}  // namespace OpenShock::PinOwnership
