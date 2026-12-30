#pragma once

// The `otaUpdate` config section: update channel, checks and approval, plus the step of an update in flight.
// It lives in core, the lowest component that uses it: the gateway reports the update step, the captive portal edits
// the channel, and the ota component (above both) runs updates. Kept in NVS through the config framework
// (config/Section.h); namespace "ota", keys enabled, domain, channel, chk_boot, chk_period, chk_min, backend_mgmt,
// manual, update_id, tgt_slot, tgt_update, tgt_ver, failed_ver, www_repair, step.

#include "config/Section.h"
#include "enums/FirmwareBootType.h"
#include "enums/OtaUpdateChannel.h"
#include "enums/OtaUpdateStep.h"

#include "util/FunctionRef.h"

#include <cstdint>
#include <optional>
#include <string>

namespace OpenShock::JSON {
  class JsonView;
}

namespace OpenShock::Config {
  struct OtaUpdateConfig {
    OtaUpdateConfig();  // The defaults: the one place they are defined
    OtaUpdateConfig(
      bool isEnabled, std::string cdnDomain, OtaUpdateChannel updateChannel, bool checkOnStartup, bool checkPeriodically, uint16_t checkInterval, bool allowBackendManagement, bool requireManualApproval, int32_t updateId, OtaUpdateStep updateStep
    );

    bool isEnabled;
    std::string cdnDomain;
    OtaUpdateChannel updateChannel;
    bool checkOnStartup;
    bool checkPeriodically;
    uint16_t checkInterval;
    bool allowBackendManagement;
    bool requireManualApproval;
    int32_t updateId;
    OtaUpdateStep updateStep;

    // The rest is the update manager's own record of an install. It describes this hub's flash, not a setting: the JSON
    // document leaves it out, and an import keeps it.

    // App slot (partition subtype) and version of the install `targetUpdateId` identifies; slot 0 is none recorded. A
    // firmware that does not know these keys still draws a new updateId per install, which marks a leftover as stale.
    uint8_t targetSlot     = 0;
    int32_t targetUpdateId = 0;
    std::string targetVersion;
    std::string failedVersion;  // rolled back, or refused as unusable: not installed again automatically
    bool wwwRepair = false;     // the portal assets may be missing or not belong to the running app

    /// @brief Whether targetSlot and targetVersion describe the current update.
    [[nodiscard]] bool HasTarget() const { return targetSlot != 0 && targetUpdateId == updateId; }

    /// @brief The section runs it on every value it takes in: a zero check interval would check on every wake-up
    ///        of the update task, so it becomes the default (the captive portal refuses it, JSON and NVS do not). The
    ///        1.x CDN domains, which serve no repository API, become the default too.
    void Normalize();

    /// @brief Reads this section from `partition`; a missing key is its default, a read error fails.
    bool LoadNvs(const char* partition);
    /// @brief Writes the keys that differ from `previous` (every key when null) to `partition`.
    bool SaveNvs(const char* partition, const OtaUpdateConfig* previous) const;

    bool FromJSON(JSON::JsonView json);
    void ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const;
  };

  [[nodiscard]] OtaUpdateConfig GetOtaUpdateConfig();
  bool SetOtaUpdateConfig(const OtaUpdateConfig& config);
  /// @brief Read-modify-write that no other writer can interleave with. `update` edits the current config in place and
  ///        returns whether it changed anything (nothing is saved otherwise). It runs under the config write lock: keep
  ///        it to plain field updates.
  bool UpdateOtaUpdateConfig(Util::FunctionRef<bool(OtaUpdateConfig&)> update);

  [[nodiscard]] int32_t GetOtaUpdateId();
  bool SetOtaUpdateId(int32_t updateId);
  [[nodiscard]] OtaUpdateStep GetOtaUpdateStep();
  bool SetOtaUpdateStep(OtaUpdateStep updateStep);
  /// @brief Sets the step only if it is still `expected`, so a stale writer can't clobber an update started meanwhile.
  /// @return True if the step was `expected` and is now `desired`
  bool CompareExchangeOtaUpdateStep(OtaUpdateStep expected, OtaUpdateStep desired);
}  // namespace OpenShock::Config
