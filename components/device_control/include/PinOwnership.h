#pragma once

#include "PinPolicy.h"
#include "SimpleMutex.h"

namespace OpenShock::PinOwnership {
  // Read() is for displaying choices. Writers must recheck under Lock() and hold
  // it through hardware setup, persistence and rollback. Take it before driver locks.
  [[nodiscard]] Snapshot Read();
  SimpleMutex& Lock();
  [[nodiscard]] Snapshot ReadLocked();
}  // namespace OpenShock::PinOwnership
