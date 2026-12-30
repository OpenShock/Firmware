#pragma once

#include "fake_httpd.h"

#include <cstdint>

namespace OpenShock::VisualStateManager {
  inline uint64_t lastNoticeId = 0;
  inline uint64_t LastLedNoticeId()
  {
    return lastNoticeId;
  }

  inline void ReleaseLedOverrides(uint8_t owner)
  {
    FakeHttpd::Released.push_back(owner);
  }
}  // namespace OpenShock::VisualStateManager
