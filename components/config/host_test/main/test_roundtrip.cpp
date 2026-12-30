// Round trips: a config written by this firmware must read back unchanged after a reboot, through the NVS store
// and through the jsonconfig (GetAsJSON / SaveFromJSON) path.
#include <freertos/FreeRTOS.h>
#include <nvs_flash.h>
#include <utility>

#include "unity.h"

#include "config_test_helpers.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace OpenShock;
using namespace ConfigTest;

TEST_CASE("A stored config is loaded unchanged by Config::Init", "[config][roundtrip]")
{
  const Full sample = MakeSampleConfig();
  InitWith(sample);
  AssertConfigEqual(sample, Snapshot());
}

TEST_CASE("Values set through the Config API survive a reload", "[config][roundtrip]")
{
  InitDefault();

  TEST_ASSERT_TRUE(Config::SetRFConfigTxPin(GPIO_NUM_25));
  TEST_ASSERT_TRUE(Config::SetRFConfigKeepAliveEnabled(false));
  TEST_ASSERT_EQUAL_UINT8(1, Config::AddWiFiCredentials("HomeNet", "hunter22", WIFI_AUTH_WPA2_PSK));
  TEST_ASSERT_EQUAL_UINT8(2, Config::AddWiFiCredentials("Guest", "", WIFI_AUTH_OPEN));
  const uint8_t bssid[6] = {0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc};
  TEST_ASSERT_TRUE(Config::PinWiFiCredentialsBSSID(1, bssid));
  TEST_ASSERT_TRUE(Config::SetWiFiHostname("my-hub"));
  TEST_ASSERT_TRUE(Config::SetWiFiAccessPointSSID("MyHubAP"));
  TEST_ASSERT_TRUE(Config::SetWiFiAccessPointPassword("ap-s3cret!"));
  TEST_ASSERT_TRUE(Config::SetCaptivePortalConfig(Config::CaptivePortalConfig(true)));
  TEST_ASSERT_TRUE(Config::SetBackendDomain("api.example.org"));
  TEST_ASSERT_TRUE(Config::SetBackendAuthToken("tok_0123456789abcdef"));
  TEST_ASSERT_TRUE(Config::SetSerialInputConfigEchoEnabled(false));
  TEST_ASSERT_TRUE(Config::SetOtaUpdateId(4242));
  TEST_ASSERT_TRUE(Config::SetOtaUpdateStep(OtaUpdateStep::Updated));
  TEST_ASSERT_TRUE(Config::SetEStopGpioPin(GPIO_NUM_13));
  TEST_ASSERT_TRUE(Config::SetEStopEnabled(true));
  TEST_ASSERT_TRUE(Config::UpdateLedConfig([](Config::LedConfig& led) {
    led.mode                = LedMode::Off;
    led.rgbNormalBrightness = 60000;  // Above 255: survives only as a u16
    return true;
  }));

  const Full before = Snapshot();
  TEST_ASSERT_EQUAL_UINT16(60000, before.led.rgbNormalBrightness);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(bssid, before.wifi.credentialsList[0].bssid.data(), 6);

  Reload();
  AssertConfigEqual(before, Snapshot());

  TEST_ASSERT_EQUAL_STRING("MyHubAP", Config::GetWiFiAccessPointSSID().c_str());
  TEST_ASSERT_EQUAL_STRING("ap-s3cret!", Config::GetWiFiAccessPointPassword().c_str());
  TEST_ASSERT_TRUE(Config::HasBackendAuthToken());
  TEST_ASSERT_EQUAL_STRING("tok_0123456789abcdef", Config::GetBackendAuthToken().c_str());

  TEST_ASSERT_EQUAL_UINT8(2, Config::GetWiFiCredentialsIDbySSID("Guest"));
  TEST_ASSERT_EQUAL_UINT8(0, Config::GetWiFiCredentialsIDbySSID("Gues"));

  std::vector<std::string> ssids;
  Config::ForEachWiFiSsid([&](std::string_view ssid) { ssids.emplace_back(ssid); });
  TEST_ASSERT_EQUAL_size_t(before.wifi.credentialsList.size(), ssids.size());
  for (size_t i = 0; i < ssids.size(); ++i) {
    TEST_ASSERT_EQUAL_STRING(before.wifi.credentialsList[i].ssid.c_str(), ssids[i].c_str());
  }
}

TEST_CASE("Whole-section setters round trip through the store", "[config][roundtrip]")
{
  const Full sample = MakeSampleConfig();
  InitDefault();

  TEST_ASSERT_TRUE(Config::SetRFConfig(sample.rf));
  TEST_ASSERT_TRUE(Config::SetWiFiConfig(sample.wifi));
  TEST_ASSERT_TRUE(Config::SetCaptivePortalConfig(sample.captivePortal));
  TEST_ASSERT_TRUE(Config::SetBackendConfig(sample.backend));
  TEST_ASSERT_TRUE(Config::SetSerialInputConfig(sample.serialInput));
  TEST_ASSERT_TRUE(Config::SetOtaUpdateConfig(sample.otaUpdate));
  TEST_ASSERT_TRUE(Config::SetEStopConfig(sample.estop));
  TEST_ASSERT_TRUE(Config::SetLedConfig(sample.led));
  AssertConfigEqual(sample, Snapshot());

  Reload();
  AssertConfigEqual(sample, Snapshot());
}

TEST_CASE("LED JSON preserves 16-bit limits and defaults omitted fields after a restart", "[config][roundtrip][json]")
{
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::SaveFromJSON(R"({"led":{"mode":"off","monoNormalBrightness":65535,"rgbCriticalBrightness":0}})"));
  const std::string json = Config::GetAsJSON(true);
  TEST_ASSERT_NOT_EQUAL(std::string::npos, json.find(R"("led":)"));

  // Drop the NVS cache before reinitializing the registry from emulated flash.
  TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_deinit_partition(Keys::kPartitionCfg));
  Reload();
  const auto led = Config::GetLedConfig();
  TEST_ASSERT_EQUAL_INT(static_cast<int>(LedMode::Off), static_cast<int>(led.mode));
  TEST_ASSERT_EQUAL_UINT16(65535, led.monoNormalBrightness);
  TEST_ASSERT_EQUAL_UINT16(0, led.rgbCriticalBrightness);
  TEST_ASSERT_EQUAL_UINT16(CONFIG_OPENSHOCK_LED_MONO_CRITICAL_BRIGHTNESS, led.monoCriticalBrightness);
  TEST_ASSERT_EQUAL_UINT16(CONFIG_OPENSHOCK_LED_RGB_NORMAL_BRIGHTNESS, led.rgbNormalBrightness);
  TEST_ASSERT_EQUAL_STRING(json.c_str(), Config::GetAsJSON(true).c_str());
}

TEST_CASE("An unknown LED mode from a caller is reset to the default", "[config][roundtrip]")
{
  InitDefault();

  // Not one of the LedMode values: a caller can hand the section anything
  Config::LedConfig led = Config::GetLedConfig();
  led.mode              = static_cast<LedMode>(7);
  TEST_ASSERT_TRUE(Config::SetLedConfig(led));
  TEST_ASSERT_EQUAL_UINT8(std::to_underlying(LedMode::All), std::to_underlying(Config::GetLedConfig().mode));

  TEST_ASSERT_TRUE(Config::UpdateLedConfig([](Config::LedConfig& l) {
    l.mode = static_cast<LedMode>(200);
    return true;
  }));
  TEST_ASSERT_EQUAL_UINT8(std::to_underlying(LedMode::All), std::to_underlying(Config::GetLedConfig().mode));
}

TEST_CASE("An unknown OTA update channel from a caller is reset to stable", "[config][roundtrip]")
{
  InitDefault();

  Config::OtaUpdateConfig ota = Config::GetOtaUpdateConfig();
  ota.updateChannel           = static_cast<OtaUpdateChannel>(9);
  TEST_ASSERT_TRUE(Config::SetOtaUpdateConfig(ota));
  TEST_ASSERT_EQUAL_UINT8(std::to_underlying(OtaUpdateChannel::Stable), std::to_underlying(Config::GetOtaUpdateConfig().updateChannel));
}

TEST_CASE("Removed credentials are gone after a reload and their ids can be reused", "[config][roundtrip]")
{
  InitDefault();
  TEST_ASSERT_EQUAL_UINT8(1, Config::AddWiFiCredentials("A", "pa", WIFI_AUTH_WPA2_PSK));
  TEST_ASSERT_EQUAL_UINT8(2, Config::AddWiFiCredentials("B", "pb", WIFI_AUTH_WPA2_PSK));
  TEST_ASSERT_EQUAL_UINT8(3, Config::AddWiFiCredentials("C", "pc", WIFI_AUTH_WPA2_PSK));
  TEST_ASSERT_TRUE(Config::RemoveWiFiCredentials(2));

  Reload();
  auto creds = Config::GetWiFiCredentials();
  TEST_ASSERT_EQUAL_size_t(2, creds.size());
  TEST_ASSERT_EQUAL_UINT8(1, creds[0].id);
  TEST_ASSERT_EQUAL_UINT8(3, creds[1].id);
  TEST_ASSERT_FALSE(Config::TryGetWiFiCredentialsByID(2).has_value());

  // The freed id is handed out again, and the list order is by id, not by insertion
  TEST_ASSERT_EQUAL_UINT8(2, Config::AddWiFiCredentials("D", "pd", WIFI_AUTH_WPA2_PSK));
  Reload();
  creds = Config::GetWiFiCredentials();
  TEST_ASSERT_EQUAL_size_t(3, creds.size());
  TEST_ASSERT_EQUAL_STRING("D", creds[1].ssid.c_str());

  TEST_ASSERT_TRUE(Config::ClearWiFiCredentials());
  Reload();
  TEST_ASSERT_TRUE(Config::GetWiFiCredentials().empty());
  TEST_ASSERT_FALSE(Config::HasWiFiCredentials());
}

TEST_CASE("Credentials are enumerated from their keys, never counted", "[config][roundtrip]")
{
  // Ids with gaps and out of order, as a list that has been edited over time looks: everything comes back.
  Full config;
  config.wifi.credentialsList = {Config::WiFiCredentials(200, "High", "p1"), Config::WiFiCredentials(3, "Low", "p2"), Config::WiFiCredentials(255, "Max", "p3")};
  InitWith(config);

  auto creds = Config::GetWiFiCredentials();
  TEST_ASSERT_EQUAL_size_t(3, creds.size());
  TEST_ASSERT_EQUAL_UINT8(3, creds[0].id);
  TEST_ASSERT_EQUAL_UINT8(200, creds[1].id);
  TEST_ASSERT_EQUAL_UINT8(255, creds[2].id);
  TEST_ASSERT_EQUAL_STRING("Max", creds[2].ssid.c_str());
}

TEST_CASE("One credential that does not read is dropped; the others load and survive the next save", "[config][roundtrip]")
{
  // A credential blob NVS hands back unreadable must not fail the wifi load: a failed load runs the section on an
  // empty list, and the next save sweeps every stored credential that is not in it, so every network would be lost.
  const Full sample = MakeSampleConfig();
  InitWith(sample);
  {
    auto wifi = Config::Nvs::Handle::OpenForWrite(Keys::kPartitionCfg, Keys::Ns::kWifi);
    TEST_ASSERT_TRUE(wifi.has_value());
    const uint8_t garbage[] = {0xFF, 0x02, 0x00};  // unknown blob version, id 2
    TEST_ASSERT_TRUE(wifi->SetBlob("2", garbage));
    TEST_ASSERT_TRUE(wifi->Commit());
  }
  Reload();

  Full expected = sample;
  expected.wifi.credentialsList.erase(expected.wifi.credentialsList.begin() + 1);  // Guest, id 2
  AssertConfigEqual(expected, Snapshot());

  // The section is in sync with flash: a changed-only save adds one key and leaves the readable credentials alone
  TEST_ASSERT_EQUAL_UINT8(2, Config::AddWiFiCredentials("Cafe", "latte123", WIFI_AUTH_WPA2_PSK));
  Reload();
  auto creds = Config::GetWiFiCredentials();
  TEST_ASSERT_EQUAL_size_t(3, creds.size());
  TEST_ASSERT_EQUAL_UINT8(1, creds[0].id);
  TEST_ASSERT_EQUAL_STRING("Cafe", creds[1].ssid.c_str());
  TEST_ASSERT_EQUAL_UINT8(7, creds[2].id);
}

TEST_CASE("A save writes only what changed", "[config][roundtrip]")
{
  const Full sample = MakeSampleConfig();
  InitWith(sample);
  const std::size_t before = UsedEntries();

  // Setting what is already set changes nothing on flash
  TEST_ASSERT_TRUE(Config::SetWiFiConfig(sample.wifi));
  TEST_ASSERT_TRUE(Config::SetBackendConfig(sample.backend));
  TEST_ASSERT_TRUE(Config::SetOtaUpdateConfig(sample.otaUpdate));
  TEST_ASSERT_TRUE(Config::SetWiFiCredentials(sample.wifi.credentialsList));
  TEST_ASSERT_EQUAL_size_t(before, UsedEntries());

  // One scalar: one entry replaced (NVS writes the new one, then frees the old: the count does not grow)
  TEST_ASSERT_TRUE(Config::SetSerialInputConfigEchoEnabled(true));
  TEST_ASSERT_EQUAL_size_t(before, UsedEntries());
  Reload();
  TEST_ASSERT_TRUE(Config::GetSerialInputConfigEchoEnabled());
}

TEST_CASE("Many max-length WiFi credentials survive a reload", "[config][roundtrip]")
{
  InitDefault();
  for (int i = 0; i < 16; ++i) {
    std::string ssid(32, static_cast<char>('A' + i));      // 802.11 SSID maximum
    std::string password(63, static_cast<char>('a' + i));  // WPA2 passphrase maximum
    TEST_ASSERT_EQUAL_UINT8(i + 1, Config::AddWiFiCredentials(ssid, password, WIFI_AUTH_WPA2_PSK));
  }
  const Full before = Snapshot();

  Reload();
  AssertConfigEqual(before, Snapshot());
}

TEST_CASE("The store holds 32 long WiFi credentials", "[config][roundtrip]")
{
  // cfg is 12 KiB of NVS (three pages, one of them always kept free for compaction): 32 credentials with long names and
  // passphrases fit with room for the rest of the config. The store fills up at about 36.
  InitDefault();
  for (int i = 0; i < 32; ++i) {
    std::string ssid = "Network-" + std::to_string(i) + std::string(20, 'x');
    TEST_ASSERT_NOT_EQUAL_MESSAGE(0, Config::AddWiFiCredentials(ssid, std::string(63, 'p'), WIFI_AUTH_WPA2_PSK), ssid.c_str());
  }
  const Full before = Snapshot();
  TEST_ASSERT_EQUAL_size_t(32, before.wifi.credentialsList.size());
  Reload();
  AssertConfigEqual(before, Snapshot());
}

TEST_CASE("jsonconfig get/set round trip keeps every section", "[config][roundtrip][json]")
{
  Full sample = MakeSampleConfig();
  // Strings that need JSON escaping are covered separately below.
  sample.wifi.credentialsList[2] = Config::WiFiCredentials(7, "Office", "s3cret!", WIFI_AUTH_WPA3_PSK);
  InitWith(sample);
  const std::string json = Config::GetAsJSON(true);
  TEST_ASSERT_FALSE(json.empty());

  InitDefault();
  TEST_ASSERT_TRUE(Config::SaveFromJSON(json));
  AssertConfigEqual(sample, Snapshot());

  // SaveFromJSON persists: the store reloads to the same config.
  Reload();
  AssertConfigEqual(sample, Snapshot());

  // And exporting again yields identical JSON.
  TEST_ASSERT_EQUAL_STRING(json.c_str(), Config::GetAsJSON(true).c_str());
}

TEST_CASE("jsonconfig round trip keeps strings that need escaping", "[config][roundtrip][json]")
{
  Full sample = MakeSampleConfig();
  InitWith(sample);
  const std::string json = Config::GetAsJSON(true);

  InitDefault();
  TEST_ASSERT_TRUE(Config::SaveFromJSON(json));

  // Escaped exactly once on the way out (not double-escaped), decoded on the way in.
  TEST_ASSERT_NOT_EQUAL(std::string::npos, json.find(R"("Office \"5G\"")"));
  TEST_ASSERT_NOT_EQUAL(std::string::npos, json.find(R"("p@ss w0rd/\\")"));

  auto office = Config::TryGetWiFiCredentialsByID(7);
  TEST_ASSERT_TRUE(office.has_value());
  TEST_ASSERT_EQUAL_STRING("Office \"5G\"", office->ssid.c_str());
  TEST_ASSERT_EQUAL_STRING("p@ss w0rd/\\", office->password.c_str());

  // Repeated get/set cycles are stable.
  TEST_ASSERT_TRUE(Config::SaveFromJSON(Config::GetAsJSON(true)));
  TEST_ASSERT_EQUAL_STRING(json.c_str(), Config::GetAsJSON(true).c_str());
}

TEST_CASE("jsonconfig set decodes \\u escapes", "[config][roundtrip][json]")
{
  InitDefault();
  // Escaped on purpose (a BMP code point, a surrogate pair, an escaped ASCII hyphen): the decoder is what is under test
  TEST_ASSERT_TRUE(Config::SaveFromJSON(R"({"wifi":{"hostname":"hub\u002d1","credentials":[{"id":1,"ssid":"Caf\u00e9 \ud83d\ude00","password":"a\tb"}]}})"));

  Reload();  // UTF-8 and control characters survive the store too
  auto wifi = Config::GetWiFiConfig();
  TEST_ASSERT_EQUAL_STRING("hub-1", wifi.hostname.c_str());
  TEST_ASSERT_EQUAL_size_t(1, wifi.credentialsList.size());
  TEST_ASSERT_EQUAL_STRING("Caf\xc3\xa9 \xf0\x9f\x98\x80", wifi.credentialsList[0].ssid.c_str());
  TEST_ASSERT_EQUAL_STRING("a\tb", wifi.credentialsList[0].password.c_str());
}

TEST_CASE("GetAsJSON without sensitive data omits secrets", "[config][roundtrip][json]")
{
  InitWith(MakeSampleConfig());

  const std::string full     = Config::GetAsJSON(true);
  const std::string redacted = Config::GetAsJSON(false);

  TEST_ASSERT_NOT_EQUAL(std::string::npos, full.find("hunter22"));
  TEST_ASSERT_NOT_EQUAL(std::string::npos, full.find("tok_0123456789abcdef"));
  TEST_ASSERT_NOT_EQUAL(std::string::npos, full.find("ap-s3cret!"));
  TEST_ASSERT_EQUAL(std::string::npos, redacted.find("hunter22"));
  TEST_ASSERT_EQUAL(std::string::npos, redacted.find("password"));
  TEST_ASSERT_EQUAL(std::string::npos, redacted.find("authToken"));
  TEST_ASSERT_EQUAL(std::string::npos, redacted.find("accessPointPassword"));
  TEST_ASSERT_EQUAL(std::string::npos, redacted.find("ap-s3cret!"));
  TEST_ASSERT_NOT_EQUAL(std::string::npos, redacted.find("\"HomeNet\""));
  TEST_ASSERT_NOT_EQUAL(std::string::npos, redacted.find("\"api.example.org\""));
}

TEST_CASE("UpdateOtaUpdateConfig edits only what the update touches and saves only on change", "[config][roundtrip]")
{
  const Full sample = MakeSampleConfig();
  InitWith(sample);

  const std::size_t before = UsedEntries();
  TEST_ASSERT_TRUE(Config::UpdateOtaUpdateConfig([](Config::OtaUpdateConfig&) { return false; }));
  TEST_ASSERT_EQUAL_size_t(before, UsedEntries());

  const uint16_t interval = static_cast<uint16_t>(sample.otaUpdate.checkInterval + 7);
  TEST_ASSERT_TRUE(Config::UpdateOtaUpdateConfig([&](Config::OtaUpdateConfig& cfg) {
    cfg.checkInterval = interval;
    return true;
  }));

  Full expected                    = sample;
  expected.otaUpdate.checkInterval = interval;
  AssertConfigEqual(expected, Snapshot());

  Reload();
  AssertConfigEqual(expected, Snapshot());
}

TEST_CASE("CompareExchangeOtaUpdateStep only replaces the expected step", "[config][roundtrip]")
{
  InitDefault();
  TEST_ASSERT_TRUE(Config::SetOtaUpdateStep(OtaUpdateStep::Updated));

  TEST_ASSERT_FALSE(Config::CompareExchangeOtaUpdateStep(OtaUpdateStep::Validated, OtaUpdateStep::None));
  TEST_ASSERT_TRUE(Config::GetOtaUpdateStep() == OtaUpdateStep::Updated);

  TEST_ASSERT_TRUE(Config::CompareExchangeOtaUpdateStep(OtaUpdateStep::Updated, OtaUpdateStep::None));
  TEST_ASSERT_TRUE(Config::GetOtaUpdateStep() == OtaUpdateStep::None);

  Reload();
  TEST_ASSERT_TRUE(Config::GetOtaUpdateStep() == OtaUpdateStep::None);
}

TEST_CASE("Factory reset wipes every setting and survives a reload", "[config][roundtrip]")
{
  InitWith(MakeSampleConfig());
  TEST_ASSERT_TRUE(Config::FactoryReset());
  AssertConfigEqual(Full(), Snapshot());
  Reload();
  AssertConfigEqual(Full(), Snapshot());
}

TEST_CASE("Access point setters refuse what WPA2 can't use", "[config][roundtrip]")
{
  InitDefault();

  TEST_ASSERT_FALSE(Config::SetWiFiAccessPointSSID(""));
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPointSSID(std::string(33, 'a')));
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPointPassword("1234567"));
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPointPassword(std::string(64, 'a')));
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PREFIX, Config::GetWiFiAccessPointSSID().c_str());
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PASSWORD, Config::GetWiFiAccessPointPassword().c_str());

  TEST_ASSERT_TRUE(Config::SetWiFiAccessPointPassword("12345678"));
  TEST_ASSERT_EQUAL_STRING("12345678", Config::GetWiFiAccessPointPassword().c_str());
  TEST_ASSERT_TRUE(Config::SetWiFiAccessPointPassword(""));  // back to an open access point
  Reload();
  TEST_ASSERT_TRUE(Config::GetWiFiAccessPointPassword().empty());
}

TEST_CASE("Access point resets restore the build defaults", "[config][roundtrip]")
{
  InitDefault();

  TEST_ASSERT_TRUE(Config::SetWiFiAccessPointSSID("MyHubAP"));
  TEST_ASSERT_TRUE(Config::SetWiFiAccessPointPassword("ap-s3cret!"));
  TEST_ASSERT_TRUE(Config::ResetWiFiAccessPointSSID());
  TEST_ASSERT_TRUE(Config::ResetWiFiAccessPointPassword());
  Reload();
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PREFIX, Config::GetWiFiAccessPointSSID().c_str());
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_AP_PASSWORD, Config::GetWiFiAccessPointPassword().c_str());
}

TEST_CASE("The access point's name and password are saved together or not at all", "[config][roundtrip]")
{
  InitDefault();
  TEST_ASSERT_TRUE(Config::SetWiFiAccessPoint("MyHubAP", "ap-s3cret!"));
  Reload();
  TEST_ASSERT_EQUAL_STRING("MyHubAP", Config::GetWiFiAccessPointSSID().c_str());
  TEST_ASSERT_EQUAL_STRING("ap-s3cret!", Config::GetWiFiAccessPointPassword().c_str());

  // One refused value refuses both
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPoint("Other", "short"));
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPoint("", "ap-s3cret2"));

  // A store that can't be written
  TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_deinit_partition("cfg"));
  TEST_ASSERT_FALSE(Config::SetWiFiAccessPoint("Other", "ap-s3cret2"));
  TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_init_partition("cfg"));
  TEST_ASSERT_EQUAL_STRING("MyHubAP", Config::GetWiFiAccessPointSSID().c_str());
  TEST_ASSERT_EQUAL_STRING("ap-s3cret!", Config::GetWiFiAccessPointPassword().c_str());
  Reload();
  TEST_ASSERT_EQUAL_STRING("MyHubAP", Config::GetWiFiAccessPointSSID().c_str());
  TEST_ASSERT_EQUAL_STRING("ap-s3cret!", Config::GetWiFiAccessPointPassword().c_str());

  // Either alone
  TEST_ASSERT_TRUE(Config::SetWiFiAccessPoint(std::nullopt, ""));
  TEST_ASSERT_EQUAL_STRING("MyHubAP", Config::GetWiFiAccessPointSSID().c_str());
  TEST_ASSERT_TRUE(Config::GetWiFiAccessPointPassword().empty());
}
