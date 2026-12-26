// Whole updates: from the trigger to the boot after, with something going wrong at every stage.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "fakes.h"
#include "OtaUpdateConfig.h"
#include "OtaUpdateManager.h"
#include "OtaUpdateTask.h"

#include <nvs_flash.h>

#include <string>

using namespace OpenShock;
using Fake::state;

namespace {
  constexpr uint8_t kSlot0 = ESP_PARTITION_SUBTYPE_APP_OTA_0;
  constexpr uint8_t kSlot1 = ESP_PARTITION_SUBTYPE_APP_OTA_1;

  void CheckOnStartup()
  {
    TEST_ASSERT_TRUE(Config::UpdateOtaUpdateConfig([](Config::OtaUpdateConfig& ota) {
      ota.checkOnStartup = true;
      return true;
    }));
  }

  // One pass of the task. True when it wants to restart into new firmware.
  bool Run(bool checkRequested = false)
  {
    return OtaUpdateManager::Task::Run(false, checkRequested, true);
  }

  // Passes until there is a restart or an hour went by
  bool RunForAnHour()
  {
    for (int64_t end = state.now + 60 * 60'000; state.now < end; state.now += 5000) {
      if (Run()) return true;
    }
    return false;
  }

  void ExpectBoot(uint8_t slot, FirmwareBootType type)
  {
    TEST_ASSERT_EQUAL_UINT8(slot, state.running);
    TEST_ASSERT_EQUAL(static_cast<int>(type), static_cast<int>(OtaUpdateManager::GetFirmwareBootType()));
  }

  const Fake::Bytes& NewWww()
  {
    static const Fake::Bytes www = Fake::MakeWww(1);
    return www;
  }
  const Fake::Bytes& OldWww()
  {
    static const Fake::Bytes www = Fake::MakeWww(0);
    return www;
  }

  void PublishNew()
  {
    Fake::Publish("2.1.0", Fake::MakeApp(), NewWww());
  }
}  // namespace

TEST_CASE("An update installs, validates and is reported until the gateway heard of it", "[ota][update]")
{
  Fake::Reset();
  CheckOnStartup();
  PublishNew();

  TEST_ASSERT_TRUE(Run());
  TEST_ASSERT_TRUE(state.portalClosed);  // until the restart
  TEST_ASSERT_TRUE(Fake::WwwIs(NewWww()));

  Fake::Boot();
  ExpectBoot(kSlot1, FirmwareBootType::NewFirmware);
  TEST_ASSERT_TRUE(OtaUpdateManager::IsValidatingApp());
  TEST_ASSERT_FALSE(Run());  // nothing may overwrite the image to roll back to
  OtaUpdateManager::ValidateApp();
  TEST_ASSERT_FALSE(OtaUpdateManager::IsValidatingApp());
  TEST_ASSERT_FALSE(Config::GetOtaUpdateConfig().wwwRepair);

  // Restarted before the boot status was sent
  Fake::BootAndSetUp();
  ExpectBoot(kSlot1, FirmwareBootType::NewFirmware);
  TEST_ASSERT_FALSE(RunForAnHour());
  TEST_ASSERT_EQUAL(1, Fake::CountRequests(Fake::AppUrl("2.1.0")));
}

TEST_CASE("An update works without a gateway connection", "[ota][update]")
{
  Fake::Reset();
  state.gatewayUp = false;
  PublishNew();
  TEST_ASSERT_TRUE(Run(true));
}

TEST_CASE("A startup check that fails at first still installs", "[ota][update]")
{
  Fake::Reset();
  CheckOnStartup();
  PublishNew();

  state.serverDown = true;
  TEST_ASSERT_FALSE(Run());
  state.serverDown = false;
  TEST_ASSERT_FALSE(Run());
  TEST_ASSERT_TRUE(RunForAnHour());
}

TEST_CASE("A rolled back version is not installed again unless asked for, a newer one is", "[ota][update]")
{
  for (bool bootloaderRollback : {true, false}) {
    Fake::Reset();
    state.bootloaderRollback = bootloaderRollback;
    CheckOnStartup();
    PublishNew();
    TEST_ASSERT_TRUE(Run());

    Fake::BootAndSetUp(false);
    Fake::BootAndSetUp();
    ExpectBoot(kSlot0, FirmwareBootType::Rollback);
    TEST_ASSERT_EQUAL_STRING("2.1.0", Config::GetOtaUpdateConfig().failedVersion.c_str());

    state.requests.clear();
    TEST_ASSERT_FALSE(RunForAnHour());
    TEST_ASSERT_EQUAL(0, Fake::CountRequests(Fake::ReleaseUrl("2.1.0")));

    // The portal went back to the firmware that runs
    TEST_ASSERT_TRUE(Fake::WwwIs(OldWww()));
    TEST_ASSERT_FALSE(Config::GetOtaUpdateConfig().wwwRepair);
    TEST_ASSERT_FALSE(state.portalClosed);

    TEST_ASSERT_TRUE(Run(true));  // the user insists, and this time it works
    Fake::BootAndSetUp();
    ExpectBoot(kSlot1, FirmwareBootType::NewFirmware);
    TEST_ASSERT_EQUAL_STRING("", Config::GetOtaUpdateConfig().failedVersion.c_str());

    Fake::Publish("2.2.0", Fake::MakeApp(), NewWww());
    TEST_ASSERT_TRUE(Run());
  }
}

TEST_CASE("A new image that crashes before it gets to record anything counts as failed", "[ota][update]")
{
  Fake::Reset();
  CheckOnStartup();
  PublishNew();
  TEST_ASSERT_TRUE(Run());

  state.otadata[kSlot1] = ESP_OTA_IMG_PENDING_VERIFY;  // booted once, never reached Init
  Fake::BootAndSetUp();
  ExpectBoot(kSlot0, FirmwareBootType::Rollback);
  TEST_ASSERT_EQUAL_STRING("2.1.0", Config::GetOtaUpdateConfig().failedVersion.c_str());

  // Still so after a restart before the boot status was sent
  Fake::BootAndSetUp();
  ExpectBoot(kSlot0, FirmwareBootType::Rollback);
}

TEST_CASE("Power lost before the slot is selected leaves an interrupted update that can be installed", "[ota][update]")
{
  Fake::Reset();
  CheckOnStartup();
  PublishNew();
  // Left over from an earlier failure: must not be read as this install's
  state.otadata[kSlot1] = ESP_OTA_IMG_ABORTED;

  state.onSetBoot = []() -> esp_err_t {
    throw Fake::PowerCut();
  };
  try {
    Run();
    TEST_FAIL_MESSAGE("expected the power to go");
  }
  catch (const Fake::PowerCut&) {
  }
  state.onSetBoot = nullptr;

  Fake::BootAndSetUp();
  ExpectBoot(kSlot0, FirmwareBootType::Normal);
  TEST_ASSERT_EQUAL_STRING("", Config::GetOtaUpdateConfig().failedVersion.c_str());
  TEST_ASSERT_TRUE(Config::GetOtaUpdateConfig().wwwRepair);  // the portal is the new version's
  TEST_ASSERT_TRUE(Run());
}

TEST_CASE("Failing to select the slot leaves the running firmware in place", "[ota][update]")
{
  Fake::Reset();
  PublishNew();
  state.onSetBoot = [] {
    return ESP_FAIL;
  };
  TEST_ASSERT_FALSE(Run(true));
  TEST_ASSERT_TRUE(Config::GetOtaUpdateStep() == OtaUpdateStep::None);
  TEST_ASSERT_FALSE(state.portalClosed);
  Fake::BootAndSetUp();
  ExpectBoot(kSlot0, FirmwareBootType::Normal);
}

TEST_CASE("A failed app download leaves the portal alone", "[ota][update]")
{
  Fake::Reset();
  PublishNew();
  state.replies[Fake::AppUrl("2.1.0")].cutAfter = 5000;
  TEST_ASSERT_FALSE(Run(true));
  TEST_ASSERT_TRUE(Fake::WwwIs(OldWww()));
  TEST_ASSERT_FALSE(Config::GetOtaUpdateConfig().wwwRepair);
  TEST_ASSERT_EQUAL(0, Fake::CountRequests(Fake::WwwUrl("2.1.0")));
  TEST_ASSERT_FALSE(state.portalClosed);

  // Tried again, and it works once the server does
  state.replies[Fake::AppUrl("2.1.0")].cutAfter.reset();
  TEST_ASSERT_TRUE(RunForAnHour());
}

TEST_CASE("A portal lost halfway is restored without a new update, also after a restart", "[ota][update]")
{
  for (bool restart : {false, true}) {
    Fake::Reset();
    PublishNew();
    state.replies[Fake::WwwUrl("2.1.0")].cutAfter = 3000;
    TEST_ASSERT_FALSE(Run(true));
    TEST_ASSERT_FALSE(Fake::WwwIs(OldWww()));
    TEST_ASSERT_TRUE(Config::GetOtaUpdateConfig().wwwRepair);

    if (restart) Fake::BootAndSetUp();
    TEST_ASSERT_FALSE(Run());
    TEST_ASSERT_TRUE(Fake::WwwIs(OldWww()));
    TEST_ASSERT_FALSE(Config::GetOtaUpdateConfig().wwwRepair);
    TEST_ASSERT_FALSE(state.portalClosed);
  }
}

TEST_CASE("Portal repair keeps trying, and also covers an invalid image nobody recorded", "[ota][update]")
{
  Fake::Reset();
  const esp_partition_t* www = esp_partition_find_first(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, "www");
  TEST_ASSERT_EQUAL(ESP_OK, esp_partition_erase_range(www, 0, www->size));
  state.serverDown = true;
  TEST_ASSERT_FALSE(Run());
  TEST_ASSERT_FALSE(Fake::WwwIs(OldWww()));
  state.serverDown = false;
  TEST_ASSERT_FALSE(RunForAnHour());
  TEST_ASSERT_TRUE(Fake::WwwIs(OldWww()));
}

TEST_CASE("Paused or disabled updates touch neither the network nor the flash", "[ota][update]")
{
  for (bool paused : {false, true}) {
    Fake::Reset();
    CheckOnStartup();
    PublishNew();
    TEST_ASSERT_TRUE(Config::UpdateOtaUpdateConfig([paused](Config::OtaUpdateConfig& ota) {
      ota.isEnabled             = paused;
      ota.requireManualApproval = paused;
      ota.wwwRepair             = true;
      return true;
    }));
    TEST_ASSERT_FALSE(Run(true));
    TEST_ASSERT_FALSE(RunForAnHour());
    TEST_ASSERT_EQUAL(0, state.requests.size());
  }
}

TEST_CASE("A www image in another format is refused before the portal is erased, in any chunking", "[ota][update]")
{
  for (std::size_t chunk : {std::size_t(1), std::size_t(63), std::size_t(1024)}) {
    Fake::Reset();
    CheckOnStartup();
    Fake::Bytes www = NewWww();
    www[4]          = 2;  // a version this firmware doesn't know
    Fake::Publish("2.1.0", Fake::MakeApp(), www);
    state.replies[Fake::WwwUrl("2.1.0")].chunk = chunk;

    TEST_ASSERT_FALSE(RunForAnHour());
    TEST_ASSERT_TRUE(Fake::WwwIs(OldWww()));
    TEST_ASSERT_FALSE(Config::GetOtaUpdateConfig().wwwRepair);
    TEST_ASSERT_EQUAL(1, Fake::CountRequests(Fake::WwwUrl("2.1.0")));  // not tried again

    Fake::BootAndSetUp();                                              // nor after a restart
    ExpectBoot(kSlot0, FirmwareBootType::Normal);
    TEST_ASSERT_FALSE(RunForAnHour());
    TEST_ASSERT_EQUAL(1, Fake::CountRequests(Fake::WwwUrl("2.1.0")));
  }

  // Shorter than a header
  Fake::Reset();
  Fake::Publish("2.1.0", Fake::MakeApp(), Fake::Bytes(NewWww().begin(), NewWww().begin() + 40));
  TEST_ASSERT_FALSE(Run(true));
  TEST_ASSERT_TRUE(Fake::WwwIs(OldWww()));
}

TEST_CASE("Small chunks still write the whole www image", "[ota][update]")
{
  Fake::Reset();
  PublishNew();
  state.replies[Fake::WwwUrl("2.1.0")].chunk = 7;
  TEST_ASSERT_TRUE(Run(true));
  TEST_ASSERT_TRUE(Fake::WwwIs(NewWww()));
}

TEST_CASE("Firmware for another board is refused for good", "[ota][update]")
{
  Fake::Reset();
  CheckOnStartup();
  Fake::Publish("2.1.0", Fake::MakeApp("OtherBoard"), NewWww());
  TEST_ASSERT_FALSE(RunForAnHour());
  TEST_ASSERT_EQUAL_UINT8(kSlot0, state.selected);
  TEST_ASSERT_TRUE(Fake::WwwIs(OldWww()));
  TEST_ASSERT_EQUAL(1, Fake::CountRequests(Fake::AppUrl("2.1.0")));
  TEST_ASSERT_EQUAL_STRING("2.1.0", Config::GetOtaUpdateConfig().failedVersion.c_str());
}

TEST_CASE("Without a usable config store nothing is installed", "[ota][update]")
{
  Fake::Reset();
  PublishNew();
  state.storeUsable = false;
  TEST_ASSERT_FALSE(Run(true));
  TEST_ASSERT_EQUAL(0, Fake::CountRequests(Fake::AppUrl("2.1.0")));

  // It opens, but takes no writes
  Fake::Reset();
  PublishNew();
  nvs_flash_deinit_partition("cfg");
  TEST_ASSERT_FALSE(Run(true));
  TEST_ASSERT_EQUAL(0, Fake::CountRequests(Fake::AppUrl("2.1.0")));
  TEST_ASSERT_EQUAL_UINT8(kSlot0, state.selected);
}

TEST_CASE("An install by firmware that records no slot is recognized", "[ota][update]")
{
  Fake::Reset();
  state.versions[kSlot1] = SemVer(2, 1, 0);
  state.selected         = kSlot1;
  state.otadata[kSlot1]  = ESP_OTA_IMG_NEW;
  TEST_ASSERT_TRUE(Config::UpdateOtaUpdateConfig([](Config::OtaUpdateConfig& ota) {
    // A leftover of an earlier install, under another update id
    ota.targetSlot     = kSlot0;
    ota.targetUpdateId = 1;
    ota.targetVersion  = "1.9.0";
    ota.updateId       = 2;
    ota.updateStep     = OtaUpdateStep::Updated;
    return true;
  }));

  Fake::BootAndSetUp(false);
  ExpectBoot(kSlot1, FirmwareBootType::NewFirmware);
  Fake::BootAndSetUp();
  ExpectBoot(kSlot0, FirmwareBootType::Rollback);
  TEST_ASSERT_EQUAL_STRING("2.1.0", Config::GetOtaUpdateConfig().failedVersion.c_str());
}

TEST_CASE("Importing or resetting the settings keeps what is known about the flash", "[ota][config]")
{
  Fake::Reset();
  TEST_ASSERT_TRUE(Config::UpdateOtaUpdateConfig([](Config::OtaUpdateConfig& ota) {
    ota.failedVersion = "2.1.0";
    ota.wwwRepair     = true;
    return true;
  }));
  for (const char* json : {R"({})", R"({"otaUpdate":{"checkInterval":5}})"}) {
    TEST_ASSERT_TRUE(Config::SaveFromJSON(json));
    TEST_ASSERT_EQUAL_STRING("2.1.0", Config::GetOtaUpdateConfig().failedVersion.c_str());
    TEST_ASSERT_TRUE(Config::GetOtaUpdateConfig().wwwRepair);
  }
}
