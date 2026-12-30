#include <freertos/FreeRTOS.h>

#include "config_test_helpers.h"

#include "unity.h"

#include <esp_partition.h>
#include <nvs_flash.h>

#include <cstring>
#include <string>
#include <utility>

using namespace OpenShock;

static ConfigTest::NvsFaults* s_faults = nullptr;

// Linked in place of the NVS functions (--wrap in CMakeLists.txt)
extern "C" {
esp_err_t __real_nvs_flash_init_partition(const char* label);
esp_err_t __real_nvs_flash_erase_partition(const char* label);
esp_err_t __real_nvs_set_str(nvs_handle_t handle, const char* key, const char* value);
esp_err_t __real_nvs_erase_key(nvs_handle_t handle, const char* key);
esp_err_t __real_nvs_open_from_partition(const char* partition, const char* ns, nvs_open_mode_t mode, nvs_handle_t* out);

esp_err_t __wrap_nvs_flash_init_partition(const char* label)
{
  if (s_faults != nullptr && s_faults->initCfg != ESP_OK && std::strcmp(label, "cfg") == 0) {
    return s_faults->initCfg;
  }
  return __real_nvs_flash_init_partition(label);
}

esp_err_t __wrap_nvs_flash_erase_partition(const char* label)
{
  if (s_faults != nullptr && s_faults->eraseCfg != ESP_OK && std::strcmp(label, "cfg") == 0) {
    return s_faults->eraseCfg;
  }
  return __real_nvs_flash_erase_partition(label);
}

esp_err_t __wrap_nvs_open_from_partition(const char* partition, const char* ns, nvs_open_mode_t mode, nvs_handle_t* out)
{
  if (s_faults != nullptr && std::strcmp(partition, s_faults->partition) == 0) {
    const char* failing = mode == NVS_READONLY ? s_faults->readNs : s_faults->writeNs;
    if (failing != nullptr && std::strcmp(ns, failing) == 0) {
      return ESP_FAIL;
    }
  }
  return __real_nvs_open_from_partition(partition, ns, mode, out);
}

static bool takeKeyWrite()
{
  if (s_faults == nullptr || s_faults->keyWritesLeft < 0) {
    return true;
  }
  if (s_faults->keyWritesLeft == 0) {
    return false;
  }
  --s_faults->keyWritesLeft;
  return true;
}

esp_err_t __wrap_nvs_set_str(nvs_handle_t handle, const char* key, const char* value)
{
  return takeKeyWrite() ? __real_nvs_set_str(handle, key, value) : ESP_FAIL;
}

esp_err_t __wrap_nvs_erase_key(nvs_handle_t handle, const char* key)
{
  return takeKeyWrite() ? __real_nvs_erase_key(handle, key) : ESP_FAIL;
}
}

namespace ConfigTest {
  NvsFaults::NvsFaults()
  {
    s_faults = this;
  }

  NvsFaults::~NvsFaults()
  {
    s_faults = nullptr;
  }

  bool Full::SaveNvs(const char* partition) const
  {
    return rf.SaveNvs(partition, nullptr) && wifi.SaveNvs(partition, nullptr) && captivePortal.SaveNvs(partition, nullptr) && backend.SaveNvs(partition, nullptr) && serialInput.SaveNvs(partition, nullptr) && otaUpdate.SaveNvs(partition, nullptr)
        && estop.SaveNvs(partition, nullptr) && led.SaveNvs(partition, nullptr);
  }

  Full MakeSampleConfig()
  {
    Full config;

    config.rf = Config::RFConfig(GPIO_NUM_25, false);

    Config::WiFiCredentials home(1, "HomeNet", "hunter22", WIFI_AUTH_WPA2_PSK);
    home.bssid = {0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc};
    Config::WiFiCredentials guest(2, "Guest", "", WIFI_AUTH_OPEN);
    Config::WiFiCredentials office(7, "Office \"5G\"", "p@ss w0rd/\\", WIFI_AUTH_WPA3_PSK);
    config.wifi = Config::WiFiConfig("MyHubAP", "ap-s3cret!", "my-hub", {home, guest, office});

    config.captivePortal = Config::CaptivePortalConfig(true);
    config.backend       = Config::BackendConfig("api.example.org", "tok_0123456789abcdef");
    config.serialInput   = Config::SerialInputConfig(false);
    config.otaUpdate     = Config::OtaUpdateConfig(false, "fw.example.org", OtaUpdateChannel::Develop, true, true, 120, false, true, 4242, OtaUpdateStep::Validating);
    config.estop         = Config::EStopConfig(true, GPIO_NUM_13, true);
    config.led           = Config::LedConfig(LedMode::CriticalOnly, 40000, 0, 5140, 300);

    return config;
  }

  void WipeStore()
  {
    for (const char* label : {Keys::kPartitionCfg, Keys::kPartitionShared}) {
      nvs_flash_deinit_partition(label);  // ESP_ERR_NVS_NOT_INITIALIZED when it is not up, which is fine
      TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_erase_partition(label));
      // Back up right away, so a test can write straight into the store; Config::Init's own init is then a no-op.
      // app_main brings up the shared one before Config::Init.
      TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_init_partition(label));
    }
  }

  bool RawFlashContains(const char* partition, const std::string& text)
  {
    const esp_partition_t* found = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, partition);
    TEST_ASSERT_NOT_NULL(found);
    std::string raw(found->size, '\0');
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(found, 0, raw.data(), raw.size()));
    return raw.find(text) != std::string::npos;
  }

  void InitDefault()
  {
    WipeStore();
    Config::Init();
  }

  void Reload()
  {
    Config::Init();
  }

  void InitWith(const Full& config)
  {
    WipeStore();
    TEST_ASSERT_TRUE(config.SaveNvs(Keys::kPartitionCfg));
    Reload();
  }

  std::size_t UsedEntries()
  {
    nvs_stats_t stats {};
    TEST_ASSERT_EQUAL(ESP_OK, nvs_get_stats(Keys::kPartitionCfg, &stats));
    return stats.used_entries;
  }

  bool NamespaceExists(const char* partition, const char* ns)
  {
    auto handle = OpenShock::Config::Nvs::Handle::OpenForLoad(partition, ns);
    return handle && handle->Exists();
  }

  Full Snapshot()
  {
    Full config;
    config.rf            = Config::GetRFConfig();
    config.wifi          = Config::GetWiFiConfig();
    config.captivePortal = Config::GetCaptivePortalConfig();
    config.backend       = Config::GetBackendConfig();
    config.serialInput   = Config::GetSerialInputConfig();
    config.otaUpdate     = Config::GetOtaUpdateConfig();
    config.estop         = Config::GetEStopConfig();
    config.led           = Config::GetLedConfig();
    return config;
  }

  void AssertCredentialsEqual(const Config::WiFiCredentials& expected, const Config::WiFiCredentials& actual, bool withSensitiveData)
  {
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(expected.id, actual.id, "wifi credentials id");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected.ssid.c_str(), actual.ssid.c_str(), "wifi credentials ssid");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(withSensitiveData ? expected.password.c_str() : "", actual.password.c_str(), "wifi credentials password");
    TEST_ASSERT_EQUAL_INT_MESSAGE(expected.authMode, actual.authMode, "wifi credentials authMode");
    TEST_ASSERT_EQUAL_UINT8_ARRAY_MESSAGE(expected.bssid.data(), actual.bssid.data(), 6, "wifi credentials bssid");
  }

  void AssertConfigEqual(const Full& expected, const Full& actual, bool withSensitiveData)
  {
    TEST_ASSERT_EQUAL_INT_MESSAGE(expected.rf.txPin, actual.rf.txPin, "rf.txPin");
    TEST_ASSERT_EQUAL_MESSAGE(expected.rf.keepAliveEnabled, actual.rf.keepAliveEnabled, "rf.keepAliveEnabled");

    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected.wifi.accessPointSSID.c_str(), actual.wifi.accessPointSSID.c_str(), "wifi.accessPointSSID");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(withSensitiveData ? expected.wifi.accessPointPassword.c_str() : "", actual.wifi.accessPointPassword.c_str(), "wifi.accessPointPassword");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected.wifi.hostname.c_str(), actual.wifi.hostname.c_str(), "wifi.hostname");
    TEST_ASSERT_EQUAL_size_t_MESSAGE(expected.wifi.credentialsList.size(), actual.wifi.credentialsList.size(), "wifi.credentialsList size");
    for (std::size_t i = 0; i < expected.wifi.credentialsList.size() && i < actual.wifi.credentialsList.size(); ++i) {
      AssertCredentialsEqual(expected.wifi.credentialsList[i], actual.wifi.credentialsList[i], withSensitiveData);
    }

    TEST_ASSERT_EQUAL_MESSAGE(expected.captivePortal.alwaysEnabled, actual.captivePortal.alwaysEnabled, "captivePortal.alwaysEnabled");

    TEST_ASSERT_EQUAL_STRING_MESSAGE(expected.backend.domain.c_str(), actual.backend.domain.c_str(), "backend.domain");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(withSensitiveData ? expected.backend.authToken.c_str() : "", actual.backend.authToken.c_str(), "backend.authToken");

    TEST_ASSERT_EQUAL_MESSAGE(expected.serialInput.echoEnabled, actual.serialInput.echoEnabled, "serialInput.echoEnabled");

    const auto& eo = expected.otaUpdate;
    const auto& ao = actual.otaUpdate;
    TEST_ASSERT_EQUAL_MESSAGE(eo.isEnabled, ao.isEnabled, "otaUpdate.isEnabled");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(eo.cdnDomain.c_str(), ao.cdnDomain.c_str(), "otaUpdate.cdnDomain");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(std::to_underlying(eo.updateChannel), std::to_underlying(ao.updateChannel), "otaUpdate.updateChannel");
    TEST_ASSERT_EQUAL_MESSAGE(eo.checkOnStartup, ao.checkOnStartup, "otaUpdate.checkOnStartup");
    TEST_ASSERT_EQUAL_MESSAGE(eo.checkPeriodically, ao.checkPeriodically, "otaUpdate.checkPeriodically");
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(eo.checkInterval, ao.checkInterval, "otaUpdate.checkInterval");
    TEST_ASSERT_EQUAL_MESSAGE(eo.allowBackendManagement, ao.allowBackendManagement, "otaUpdate.allowBackendManagement");
    TEST_ASSERT_EQUAL_MESSAGE(eo.requireManualApproval, ao.requireManualApproval, "otaUpdate.requireManualApproval");
    TEST_ASSERT_EQUAL_INT32_MESSAGE(eo.updateId, ao.updateId, "otaUpdate.updateId");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(std::to_underlying(eo.updateStep), std::to_underlying(ao.updateStep), "otaUpdate.updateStep");

    TEST_ASSERT_EQUAL_MESSAGE(expected.estop.enabled, actual.estop.enabled, "estop.enabled");
    TEST_ASSERT_EQUAL_INT_MESSAGE(expected.estop.gpioPin, actual.estop.gpioPin, "estop.gpioPin");
    TEST_ASSERT_EQUAL_MESSAGE(expected.estop.latching, actual.estop.latching, "estop.latching");

    TEST_ASSERT_EQUAL_INT_MESSAGE(static_cast<int>(expected.led.mode), static_cast<int>(actual.led.mode), "led.mode");
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(expected.led.monoCriticalBrightness, actual.led.monoCriticalBrightness, "led.monoCriticalBrightness");
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(expected.led.monoNormalBrightness, actual.led.monoNormalBrightness, "led.monoNormalBrightness");
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(expected.led.rgbCriticalBrightness, actual.led.rgbCriticalBrightness, "led.rgbCriticalBrightness");
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(expected.led.rgbNormalBrightness, actual.led.rgbNormalBrightness, "led.rgbNormalBrightness");
  }
}  // namespace ConfigTest
