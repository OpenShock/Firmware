#pragma once

// The `led` section without its store
#include "enums/StatusLed.h"
#include "util/FunctionRef.h"

#include <cstdint>

namespace OpenShock::Config {
  struct LedConfig {
    LedMode mode           = LedMode::All;
    uint16_t brightness[4] = {1000, 2000, 3000, 4000};

    uint16_t& Brightness(LedType type, LedSignal signal) { return brightness[(type == LedType::Rgb ? 2 : 0) + (signal == LedSignal::Normal ? 1 : 0)]; }
    uint16_t Brightness(LedType type, LedSignal signal) const { return const_cast<LedConfig*>(this)->Brightness(type, signal); }
  };

  extern LedConfig TestLedConfig;
  extern bool FailLedConfigSave;

  inline LedConfig GetLedConfig()
  {
    return TestLedConfig;
  }
  inline bool UpdateLedConfig(Util::FunctionRef<bool(LedConfig&)> update)
  {
    LedConfig copy = TestLedConfig;
    if (!update(copy)) {
      return true;
    }
    if (FailLedConfigSave) {
      return false;
    }
    TestLedConfig = copy;
    return true;
  }
}  // namespace OpenShock::Config
