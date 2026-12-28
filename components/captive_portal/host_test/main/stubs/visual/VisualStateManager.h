#pragma once

#include "fake_httpd.h"

#include <cstdint>

namespace OpenShock::VisualStateManager {
  inline void ReleaseLedOverrides(uint8_t owner)
  {
    FakeHttpd::Released.push_back(owner);
  }
}  // namespace OpenShock::VisualStateManager
