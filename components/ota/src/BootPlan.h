#pragma once

// What a boot is, worked out from what the last install recorded and what the bootloader did with it. Pure, so the
// host tests cover it; OtaUpdateManager::Init gathers the facts and acts on the plan.

#include "enums/FirmwareBootType.h"
#include "enums/OtaUpdateStep.h"

#include <cstdint>

namespace OpenShock::OtaUpdateManager {
  // The otadata state of the running slot, reduced to what matters here
  enum class SlotState : uint8_t {
    Unknown,        // no state recorded: flashed over USB, or selected by a build without rollback support
    New,            // installed but never validated, and the bootloader has no rollback support to say more
    PendingVerify,  // first boot, the bootloader rolls back unless the app validates itself
    Valid,
  };

  struct BootFacts {
    OtaUpdateStep step;
    SlotState running;
    bool targetKnown;     // the slot the update went to is on record
    bool runningTarget;   // ... and it is the running one
    bool targetSelected;  // ... and it was made the boot slot: otadata has an entry for it
  };

  struct BootPlan {
    FirmwareBootType bootType;
    OtaUpdateStep step;  // the step to record
    bool validate;       // run setup as a trial: mark the image valid on success, roll back on failure
    bool installFailed;  // the recorded version was installed, but is not what runs now
  };

  [[nodiscard]] constexpr BootPlan PlanBoot(const BootFacts& facts)
  {
    const bool unvalidated = facts.running == SlotState::New || facts.running == SlotState::PendingVerify;
    const bool installed   = facts.step == OtaUpdateStep::Updated || facts.step == OtaUpdateStep::Validating || facts.step == OtaUpdateStep::RollingBack;

    if (installed && facts.targetKnown && !facts.runningTarget) {
      if (facts.step == OtaUpdateStep::Updated && !facts.targetSelected) {
        // Cut off between recording the update and selecting its slot: the new image never ran
        return {FirmwareBootType::Normal, OtaUpdateStep::None, unvalidated, false};
      }
      // Never on trial: the only other image is the one that just failed. The step stays, so a restart before the
      // boot status is sent reports the same thing.
      return {FirmwareBootType::Rollback, facts.step, false, true};
    }

    // Without a target on record only Updated says that the new image is running
    if (installed && (facts.targetKnown || facts.step == OtaUpdateStep::Updated)) {
      if (facts.running == SlotState::Valid) {
        return {FirmwareBootType::NewFirmware, OtaUpdateStep::Validated, false, false};  // only the step was not saved
      }
      return {FirmwareBootType::NewFirmware, OtaUpdateStep::Validating, true, false};
    }

    return {InferFirmwareBootType(facts.step), facts.step, unvalidated, false};
  }
}  // namespace OpenShock::OtaUpdateManager
