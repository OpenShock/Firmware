#pragma once

// One pass of the update task's loop, apart from the task and its events so the host tests can drive it.

namespace OpenShock::OtaUpdateManager::Task {
  /// @brief Takes in new requests and does whatever is due: an update, a retry, or restoring the portal assets.
  ///        Called by the update task alone. Requests made while there is no connection are kept.
  /// @return True when an update was installed and the hub has to restart into it.
  [[nodiscard]] bool Run(bool updateRequested, bool checkRequested, bool connected);
}  // namespace OpenShock::OtaUpdateManager::Task
