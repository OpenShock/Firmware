// Defaults: no stored config, a store missing namespaces or keys, must give usable defaults rather than a failed
// load, and a key this firmware does not know must be ignored.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "config_test_helpers.h"

#include "BoardDescriptor.h"
#include "wifi/AccessPoint.h"

#include <nvs_flash.h>

#include <string>
#include <utility>

using namespace OpenShock;
using namespace ConfigTest;
namespace Keys = ConfigTest::Keys;
namespace Nvs  = OpenShock::Config::Nvs;

namespace {
  // Writes a few keys straight into the store, as a different firmware version might have.
  Nvs::Handle Open(const char* ns)
  {
    auto handle = Nvs::Handle::OpenForWrite(Keys::kPartitionCfg, ns);
    TEST_ASSERT_TRUE(handle.has_value());
    return std::move(*handle);
  }
}  // namespace

TEST_CASE("Default values come from Kconfig and the board descriptor", "[config][defaults]")
{
  // The host-test descriptor is compiled from openshock_board.h, so the macros are what Board::Get() serves.
  TEST_ASSERT_TRUE(OpenShock::Board::IsStamped());
  TEST_ASSERT_EQUAL_STRING(OPENSHOCK_FW_BOARD, OpenShock::Board::Get().board);
  TEST_ASSERT_EQUAL_INT(OPENSHOCK_RF_TX_GPIO, OpenShock::Board::Get().rfTxGpio);

  const Full config;

  TEST_ASSERT_EQUAL_INT(OPENSHOCK_RF_TX_GPIO, config.rf.txPin);
  TEST_ASSERT_TRUE(config.rf.keepAliveEnabled);
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PREFIX, config.wifi.accessPointSSID.c_str());
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PASSWORD, config.wifi.accessPointPassword.c_str());
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_HOSTNAME, config.wifi.hostname.c_str());
  TEST_ASSERT_TRUE(config.wifi.credentialsList.empty());
  TEST_ASSERT_FALSE(config.captivePortal.alwaysEnabled);
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_API_DOMAIN, config.backend.domain.c_str());
  TEST_ASSERT_TRUE(config.backend.authToken.empty());
  TEST_ASSERT_TRUE(config.serialInput.echoEnabled);
  TEST_ASSERT_TRUE(config.otaUpdate.isEnabled);
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_CDN_DOMAIN, config.otaUpdate.cdnDomain.c_str());
  TEST_ASSERT_EQUAL_UINT8(std::to_underlying(OtaUpdateChannel::Stable), std::to_underlying(config.otaUpdate.updateChannel));
  TEST_ASSERT_EQUAL_UINT16(30, config.otaUpdate.checkInterval);
  TEST_ASSERT_TRUE(config.otaUpdate.allowBackendManagement);
  TEST_ASSERT_EQUAL_INT32(0, config.otaUpdate.updateId);
  TEST_ASSERT_EQUAL_UINT8(std::to_underlying(OtaUpdateStep::None), std::to_underlying(config.otaUpdate.updateStep));
  // The host-test board has no E-Stop pin, so E-Stop defaults to off.
  TEST_ASSERT_EQUAL_INT(OPENSHOCK_ESTOP_PIN, config.estop.gpioPin);
  TEST_ASSERT_FALSE(config.estop.enabled);
  TEST_ASSERT_FALSE(config.estop.latching);  // OPENSHOCK_ESTOP_LATCHING is 0 on the host-test board
}

TEST_CASE("An empty store reads as the defaults and Init writes nothing", "[config][defaults]")
{
  WipeStore();
  const std::size_t before = UsedEntries();
  Config::Init();
  TEST_ASSERT_EQUAL_STRING("cfg", Config::StorageLabel());
  AssertConfigEqual(Full(), Snapshot());
  TEST_ASSERT_EQUAL_size_t(before, UsedEntries());

  Reload();
  AssertConfigEqual(Full(), Snapshot());
}

TEST_CASE("Every section is saved under its own namespaces", "[config][defaults]")
{
  InitWith(MakeSampleConfig());
  for (const char* ns : Keys::Ns::kAll) {
    TEST_ASSERT_TRUE_MESSAGE(NamespaceExists(Keys::kPartitionCfg, ns), ns);
  }
}

TEST_CASE("Missing sections default while present ones are kept", "[config][defaults]")
{
  WipeStore();
  {
    auto backend = Open(Keys::Ns::kBackend);
    TEST_ASSERT_TRUE(backend.SetStr(Keys::Backend::kDomain, "api.example.org"));
    TEST_ASSERT_TRUE(backend.SetStr(Keys::Backend::kToken, "tok"));
    TEST_ASSERT_TRUE(backend.Commit());
    auto estop = Open(Keys::Ns::kEstop);
    TEST_ASSERT_TRUE(estop.SetBool(Keys::Estop::kEnabled, true));
    TEST_ASSERT_TRUE(estop.SetI8(Keys::Estop::kGpio, 13));
    TEST_ASSERT_TRUE(estop.Commit());
  }
  Reload();

  Full expected;
  expected.backend = Config::BackendConfig("api.example.org", "tok");
  expected.estop   = Config::EStopConfig(true, GPIO_NUM_13);
  AssertConfigEqual(expected, Snapshot());
}

TEST_CASE("Missing keys inside a section take their defaults", "[config][defaults]")
{
  WipeStore();
  {
    auto rf = Open(Keys::Ns::kRf);
    TEST_ASSERT_TRUE(rf.SetI8(Keys::Rf::kTxPin, 13));  // keepalive absent
    TEST_ASSERT_TRUE(rf.Commit());
    auto wifi = Open(Keys::Ns::kWifiCfg);
    TEST_ASSERT_TRUE(wifi.SetStr(Keys::WifiCfg::kHostname, "my-hub"));  // no AP SSID, no credentials namespace at all
    TEST_ASSERT_TRUE(wifi.Commit());
    auto backend = Open(Keys::Ns::kBackend);
    TEST_ASSERT_TRUE(backend.SetStr(Keys::Backend::kDomain, "api.example.org"));  // no auth token
    TEST_ASSERT_TRUE(backend.Commit());
    auto ota = Open(Keys::Ns::kOta);
    TEST_ASSERT_TRUE(ota.SetI32(Keys::Ota::kUpdateId, 77));  // the rest at their defaults
    TEST_ASSERT_TRUE(ota.Commit());
  }
  Reload();
  const Full loaded = Snapshot();

  TEST_ASSERT_EQUAL_INT(GPIO_NUM_13, loaded.rf.txPin);
  TEST_ASSERT_TRUE(loaded.rf.keepAliveEnabled);
  TEST_ASSERT_EQUAL_INT(0, loaded.rf.skewUs);
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PREFIX, loaded.wifi.accessPointSSID.c_str());
  TEST_ASSERT_EQUAL_STRING("my-hub", loaded.wifi.hostname.c_str());
  TEST_ASSERT_TRUE(loaded.wifi.credentialsList.empty());
  TEST_ASSERT_EQUAL_STRING("api.example.org", loaded.backend.domain.c_str());
  TEST_ASSERT_TRUE(loaded.backend.authToken.empty());
  TEST_ASSERT_TRUE(loaded.otaUpdate.isEnabled);
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_CDN_DOMAIN, loaded.otaUpdate.cdnDomain.c_str());
  TEST_ASSERT_TRUE(loaded.otaUpdate.allowBackendManagement);
  TEST_ASSERT_EQUAL_INT32(77, loaded.otaUpdate.updateId);
}

TEST_CASE("Keys this firmware does not know are ignored and kept", "[config][defaults]")
{
  InitWith(MakeSampleConfig());
  {
    auto rf = Open(Keys::Ns::kRf);
    TEST_ASSERT_TRUE(rf.SetU16("future_fld", 1234));  // from a newer firmware
    TEST_ASSERT_TRUE(rf.Commit());
  }
  Reload();
  AssertConfigEqual(MakeSampleConfig(), Snapshot());
  TEST_ASSERT_TRUE(Config::SetRFConfigKeepAliveEnabled(false));  // a save of the section leaves it alone

  auto rf        = Open(Keys::Ns::kRf);
  uint16_t value = 0;
  TEST_ASSERT_EQUAL(Nvs::Result::Found, rf.GetU16("future_fld", value));
  TEST_ASSERT_EQUAL_UINT16(1234, value);
}

TEST_CASE("Malformed credential blobs are dropped, the rest kept", "[config][defaults]")
{
  Full config;
  config.wifi.credentialsList = {Config::WiFiCredentials(1, "HomeNet", "hunter22"), Config::WiFiCredentials(4, "Office", "")};
  InitWith(config);
  {
    auto wifi            = Open(Keys::Ns::kWifi);
    const uint8_t junk[] = {0x09, 0x02, 0x00};
    TEST_ASSERT_TRUE(wifi.SetBlob("2", junk));                        // unknown blob version
    TEST_ASSERT_TRUE(wifi.SetBlob("3", std::span<const uint8_t>()));  // empty
    TEST_ASSERT_TRUE(wifi.SetStr("notanid", "x"));                    // not a credential at all
    TEST_ASSERT_TRUE(wifi.Commit());
  }
  Reload();

  auto loaded = Config::GetWiFiCredentials();
  TEST_ASSERT_EQUAL_size_t(2, loaded.size());
  AssertCredentialsEqual(Config::WiFiCredentials(1, "HomeNet", "hunter22"), loaded[0]);
  AssertCredentialsEqual(Config::WiFiCredentials(4, "Office", ""), loaded[1]);
}

TEST_CASE("Invalid stored GPIO pins fall back safely", "[config][defaults]")
{
  WipeStore();
  {
    auto rf = Open(Keys::Ns::kRf);
    TEST_ASSERT_TRUE(rf.SetI8(Keys::Rf::kTxPin, 24));  // GPIO24 does not exist on ESP32
    TEST_ASSERT_TRUE(rf.Commit());
    auto estop = Open(Keys::Ns::kEstop);
    TEST_ASSERT_TRUE(estop.SetBool(Keys::Estop::kEnabled, true));
    TEST_ASSERT_TRUE(estop.SetI8(Keys::Estop::kGpio, 0));  // strapping pin: not a valid E-Stop input
    TEST_ASSERT_TRUE(estop.SetBool(Keys::Estop::kLatching, true));
    TEST_ASSERT_TRUE(estop.Commit());
  }
  Reload();

  TEST_ASSERT_EQUAL_INT(OPENSHOCK_RF_TX_GPIO, Config::GetRFConfigTxPin());
  TEST_ASSERT_FALSE(Config::GetEStopEnabled());
  TEST_ASSERT_TRUE(Config::GetEStopLatching());  // Disabling the E-Stop keeps its switch type

  // Negative pin (the old "invalid" marker) also falls back.
  WipeStore();
  {
    auto rf = Open(Keys::Ns::kRf);
    TEST_ASSERT_TRUE(rf.SetI8(Keys::Rf::kTxPin, -1));
    TEST_ASSERT_TRUE(rf.Commit());
  }
  Reload();
  TEST_ASSERT_EQUAL_INT(OPENSHOCK_RF_TX_GPIO, Config::GetRFConfigTxPin());
}

TEST_CASE("jsonconfig set with an empty object resets to defaults", "[config][defaults][json]")
{
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::SaveFromJSON("{}"));
  AssertConfigEqual(Full(), Snapshot());

  Reload();
  AssertConfigEqual(Full(), Snapshot());
}

TEST_CASE("jsonconfig set with partial sections fills in defaults", "[config][defaults][json]")
{
  InitDefault();
  TEST_ASSERT_TRUE(Config::SaveFromJSON(R"({"rf":{"txPin":13},"wifi":{"hostname":"my-hub","credentials":[]},"backend":{"domain":"api.example.org"},"otaUpdate":{"updateChannel":"develop"}})"));

  Full expected;
  expected.rf.txPin                = GPIO_NUM_13;
  expected.wifi.hostname           = "my-hub";
  expected.backend.domain          = "api.example.org";
  expected.otaUpdate.updateChannel = OtaUpdateChannel::Develop;
  AssertConfigEqual(expected, Snapshot());
}

TEST_CASE("The 1.x CDN domains already in NVS move to the repository server; a custom one stays", "[config][defaults]")
{
  InitWith(MakeSampleConfig());
  for (const char* legacy : {"firmware.openshock.org", "fw.openshock.org"}) {
    {
      auto ota = Open(Keys::Ns::kOta);
      TEST_ASSERT_TRUE(ota.SetStr("domain", legacy));
      TEST_ASSERT_TRUE(ota.Commit());
    }
    Reload();
    TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_CDN_DOMAIN, Snapshot().otaUpdate.cdnDomain.c_str());
  }

  {
    auto ota = Open(Keys::Ns::kOta);
    TEST_ASSERT_TRUE(ota.SetStr("domain", "fw.example.org"));
    TEST_ASSERT_TRUE(ota.Commit());
  }
  Reload();
  TEST_ASSERT_EQUAL_STRING("fw.example.org", Snapshot().otaUpdate.cdnDomain.c_str());
}

TEST_CASE("jsonconfig set requires the wifi credentials array when wifi is given", "[config][defaults][json]")
{
  // A wifi object without "credentials" is rejected.
  InitDefault();
  const std::size_t before = UsedEntries();
  TEST_ASSERT_FALSE(Config::SaveFromJSON(R"({"wifi":{"hostname":"my-hub"}})"));
  TEST_ASSERT_FALSE(Config::SaveFromJSON(R"({"wifi":{"hostname":"my-hub","credentials":{}}})"));
  TEST_ASSERT_EQUAL_size_t(before, UsedEntries());
}

TEST_CASE("A stored access point password WPA2 can't use falls back to the default", "[config][defaults]")
{
  WipeStore();
  {
    auto wifi = Open(Keys::Ns::kWifiCfg);
    TEST_ASSERT_TRUE(wifi.SetStr("ap_ssid", "MyHubAP"));
    TEST_ASSERT_TRUE(wifi.SetStr("ap_pass", "short"));  // under WPA2's 8 characters
    TEST_ASSERT_TRUE(wifi.Commit());
  }
  Reload();

  TEST_ASSERT_EQUAL_STRING("MyHubAP", Config::GetWiFiAccessPointSSID().c_str());
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PASSWORD, Config::GetWiFiAccessPointPassword().c_str());
}

TEST_CASE("An open access point stays open across a reload", "[config][defaults]")
{
  WipeStore();
  {
    auto wifi = Open(Keys::Ns::kWifiCfg);
    TEST_ASSERT_TRUE(wifi.SetStr("ap_pass", ""));  // stored empty, not missing
    TEST_ASSERT_TRUE(wifi.Commit());
  }
  Reload();

  TEST_ASSERT_TRUE(Config::GetWiFiAccessPointPassword().empty());
}

TEST_CASE("A stored access point password that is not printable ASCII falls back to the default", "[config][defaults]")
{
  // The driver reads the password as a C string, so a NUL would cut it short.
  WipeStore();
  {
    auto wifi = Open(Keys::Ns::kWifiCfg);
    TEST_ASSERT_TRUE(wifi.SetStr("ap_pass", "pass\tword"));
    TEST_ASSERT_TRUE(wifi.Commit());
  }
  Reload();

  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PASSWORD, Config::GetWiFiAccessPointPassword().c_str());
  TEST_ASSERT_FALSE(AccessPoint::IsValidPassword(std::string("abc\0defgh", 9)));
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPointPassword("caf\xC3\xA9-latte"));
  TEST_ASSERT_TRUE(Config::SetWiFiAccessPointPassword("correct horse battery"));
}

TEST_CASE("A stored access point SSID with '|' falls back to the default", "[config][defaults]")
{
  // `ap` prints the SSID as a '|'-separated field.
  WipeStore();
  {
    auto wifi = Open(Keys::Ns::kWifiCfg);
    TEST_ASSERT_TRUE(wifi.SetStr("ap_ssid", "My|Hub"));
    TEST_ASSERT_TRUE(wifi.Commit());
  }
  Reload();

  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PREFIX, Config::GetWiFiAccessPointSSID().c_str());
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPointSSID("My|Hub"));
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPointSSID("My\r\nHub"));
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPointSSID("My\tHub"));
  TEST_ASSERT_TRUE(AccessPoint::IsValidSSID("Caf\xC3\xA9 Hub"));
}

TEST_CASE("JSON validates both pin assignments before saving any section", "[config]")
{
  TEST_ASSERT_TRUE(Config::SaveFromJSON(R"({"rf":{"txPin":4},"estop":{"gpioPin":13}})"));
  TEST_ASSERT_FALSE(Config::SaveFromJSON(R"({"rf":{"txPin":14},"estop":{"gpioPin":14,"enabled":false}})"));
  TEST_ASSERT_EQUAL_INT(4, Config::GetRFConfigTxPin());
  TEST_ASSERT_EQUAL_INT(13, Config::GetEStopGpioPin());
  TEST_ASSERT_TRUE(Config::SaveFromJSON(R"({"rf":{"txPin":13},"estop":{"gpioPin":4}})"));
  TEST_ASSERT_EQUAL_INT(13, Config::GetRFConfigTxPin());
  TEST_ASSERT_EQUAL_INT(4, Config::GetEStopGpioPin());
}

TEST_CASE("JSON restores existing input-only E-Stop wiring with an external pull-up", "[config]")
{
  TEST_ASSERT_TRUE(Config::SetEStopConfig(Config::EStopConfig(true, GPIO_NUM_34)));
  TEST_ASSERT_EQUAL(34, Config::GetEStopGpioPin());
  TEST_ASSERT_TRUE(Config::GetEStopEnabled());
  TEST_ASSERT_TRUE(Config::SaveFromJSON(Config::GetAsJSON(true)));
  TEST_ASSERT_EQUAL(34, Config::GetEStopGpioPin());
  TEST_ASSERT_TRUE(Config::GetEStopEnabled());
}
