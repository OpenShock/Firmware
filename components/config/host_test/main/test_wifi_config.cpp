// core's wifi section: what an import accepts, and what survives a store that does not read back whole.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "config_test_helpers.h"

#include <cstdint>
#include <string>

using namespace OpenShock;
using namespace ConfigTest;

static std::string Document(const std::string& credential)
{
  return R"({"wifi":{"accessPointSSID":"ap","hostname":"hub","credentials":[{"id":1,"ssid":"good","password":"password1"},)" + credential + "]}}";
}

TEST_CASE("An import with an invalid credential is refused whole", "[config][wifi]")
{
  const Full before = MakeSampleConfig();
  InitWith(before);

  const std::string bad[] = {
    R"({"id":2,"ssid":"","password":"password1"})",
    R"({"id":2,"password":"password1"})",
    R"({"id":2,"ssid":")" + std::string(33, 's') + R"("})",
    R"({"id":2,"ssid":"net","password":")" + std::string(65, 'p') + R"("})",
    R"({"id":2,"ssid":5})",
    R"({"id":2,"ssid":"net","password":12345678})",
    R"({"id":300,"ssid":"net"})",
    R"({"id":"2","ssid":"net"})",
    R"({"id":2,"ssid":"net","authMode":"open"})",
    R"("net")",
  };
  for (const auto& credential : bad) {
    TEST_ASSERT_FALSE_MESSAGE(Config::SaveFromJSON(Document(credential)), credential.c_str());
    AssertConfigEqual(before, Snapshot());
  }
}

TEST_CASE("An import takes credentials at the length limits", "[config][wifi]")
{
  InitDefault();
  TEST_ASSERT_TRUE(Config::SaveFromJSON(Document(R"({"ssid":")" + std::string(32, 's') + R"(","password":")" + std::string(64, 'p') + R"("})")));
  TEST_ASSERT_EQUAL(2, Config::GetWiFiCredentials().size());
  TEST_ASSERT_TRUE(Config::SaveFromJSON(Document(R"({"ssid":"open"})")));
}

TEST_CASE("A 1.x config with an impossible credential loses only that one", "[config][wifi][legacy]")
{
  Full config         = MakeSampleConfig();
  const auto expected = config;
  config.wifi.credentialsList.emplace_back(200, std::string(40, 's'), "password1", WIFI_AUTH_WPA2_PSK);
  config.wifi.credentialsList.emplace_back(201, "net", std::string(70, 'p'), WIFI_AUTH_WPA2_PSK);
  TEST_ASSERT_TRUE(InitFromLegacy(Serialize(config)));
  AssertConfigEqual(expected, Snapshot());
}

TEST_CASE("An unreadable hostname does not cost the saved networks", "[config][wifi]")
{
  const Full before = MakeSampleConfig();
  InitWith(before);
  const std::size_t count = before.wifi.credentialsList.size();
  TEST_ASSERT_GREATER_THAN(0, count);

  // The same key under another type
  {
    auto handle = Config::Nvs::Handle::Open(Keys::kPartitionCfg, Keys::Ns::kWifiCfg, true);
    TEST_ASSERT_TRUE(handle.has_value());
    TEST_ASSERT_TRUE(handle->Erase(Keys::WifiCfg::kHostname));
    TEST_ASSERT_TRUE(handle->SetU8(Keys::WifiCfg::kHostname, 1));
    TEST_ASSERT_TRUE(handle->Commit());
  }

  Reload();
  TEST_ASSERT_EQUAL(count, Config::GetWiFiCredentials().size());
  TEST_ASSERT_EQUAL_STRING(CONFIG_OPENSHOCK_FW_HOSTNAME, Config::GetWiFiHostname().c_str());
  TEST_ASSERT_EQUAL_STRING(before.wifi.accessPointSSID.c_str(), Config::GetWiFiConfig().accessPointSSID.c_str());

  // And neither does the next save
  TEST_ASSERT_NOT_EQUAL(0, Config::AddWiFiCredentials("another", "password1"));
  Reload();
  TEST_ASSERT_EQUAL(count + 1, Config::GetWiFiCredentials().size());
}
