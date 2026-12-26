#pragma once

#include <cstdint>

namespace OpenShock::VisualStateManager {
  [[nodiscard]] bool Init();

  void SetCriticalError();
  void SetScanningStarted();

  /// Cycles through all LED patterns for visual verification. Blocks for ~20s. An E-Stop or critical error ends it and is
  /// shown at once.
  void RunLedTest();
}  // namespace OpenShock::VisualStateManager
