#pragma once

// The real EStopManager, for its own tests. The rest of the suite uses the fake OpenShock::EStopManager in host_fakes.cpp
// (HostFake::EStopped), so this one is compiled under another name.
#define EStopManager RealEStopManager
#include "estop/EStopManager.h"

namespace OpenShock::RealEStopManager {
  /// @brief Back to how it is before Init(), as after a restart: everything but the config store is forgotten.
  void SimulateRestart();
}  // namespace OpenShock::RealEStopManager
