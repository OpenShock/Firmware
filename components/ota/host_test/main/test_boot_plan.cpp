// What Init makes of a boot, for every way an install can have ended.
#include "unity.h"

#include "BootPlan.h"

using namespace OpenShock;
using namespace OpenShock::OtaUpdateManager;

static void ExpectPlan(const BootFacts& facts, const BootPlan& expected)
{
  const BootPlan plan = PlanBoot(facts);
  TEST_ASSERT_EQUAL(static_cast<int>(expected.bootType), static_cast<int>(plan.bootType));
  TEST_ASSERT_EQUAL(static_cast<int>(expected.step), static_cast<int>(plan.step));
  TEST_ASSERT_EQUAL(expected.validate, plan.validate);
  TEST_ASSERT_EQUAL(expected.installFailed, plan.installFailed);
}

TEST_CASE("Without an install in flight the boot is normal", "[ota][boot]")
{
  for (OtaUpdateStep step : {OtaUpdateStep::None, OtaUpdateStep::Updating}) {
    ExpectPlan({step, SlotState::Valid, true, true, true}, {FirmwareBootType::Normal, step, false, false});
    ExpectPlan({step, SlotState::Unknown, false, false, false}, {FirmwareBootType::Normal, step, false, false});
  }
  // Nothing on record, yet the image never validated: it is still on trial
  ExpectPlan({OtaUpdateStep::None, SlotState::PendingVerify, false, false, false}, {FirmwareBootType::Normal, OtaUpdateStep::None, true, false});
}

TEST_CASE("New firmware is put on trial, whatever the bootloader supports", "[ota][boot]")
{
  for (SlotState state : {SlotState::PendingVerify, SlotState::New, SlotState::Unknown}) {
    ExpectPlan({OtaUpdateStep::Updated, state, true, true, true}, {FirmwareBootType::NewFirmware, OtaUpdateStep::Validating, true, false});
    ExpectPlan({OtaUpdateStep::Updated, state, false, false, false}, {FirmwareBootType::NewFirmware, OtaUpdateStep::Validating, true, false});  // by a firmware that records no slot
    // Restarted before it was done, under a bootloader that doesn't roll back
    ExpectPlan({OtaUpdateStep::Validating, state, true, true, true}, {FirmwareBootType::NewFirmware, OtaUpdateStep::Validating, true, false});
  }
}

TEST_CASE("An image that validated itself stays new firmware until that was reported", "[ota][boot]")
{
  ExpectPlan({OtaUpdateStep::Validated, SlotState::Valid, true, true, true}, {FirmwareBootType::NewFirmware, OtaUpdateStep::Validated, false, false});
  // Marked valid, but the step was not saved
  ExpectPlan({OtaUpdateStep::Validating, SlotState::Valid, true, true, true}, {FirmwareBootType::NewFirmware, OtaUpdateStep::Validated, false, false});
}

TEST_CASE("The previous firmware running again is a rollback", "[ota][boot]")
{
  for (OtaUpdateStep step : {OtaUpdateStep::Updated, OtaUpdateStep::Validating, OtaUpdateStep::RollingBack}) {
    ExpectPlan({step, SlotState::Valid, true, false, true}, {FirmwareBootType::Rollback, step, false, true});
    // Never on trial itself: what it would roll back to is the image that failed
    ExpectPlan({step, SlotState::New, true, false, true}, {FirmwareBootType::Rollback, step, false, true});
  }
  ExpectPlan({OtaUpdateStep::RollingBack, SlotState::Valid, false, false, false}, {FirmwareBootType::Rollback, OtaUpdateStep::RollingBack, false, false});
}

TEST_CASE("A slot that was never selected is an interrupted install, not a rollback", "[ota][boot]")
{
  ExpectPlan({OtaUpdateStep::Updated, SlotState::Valid, true, false, false}, {FirmwareBootType::Normal, OtaUpdateStep::None, false, false});
}
