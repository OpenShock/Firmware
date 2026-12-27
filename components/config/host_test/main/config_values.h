#pragma once

// What the config host tests compare, independent of what stands in for the flash: a hub's whole config as one value,
// its 1.x file form and the storage format's names. Shared by this suite and ../../host_test_migration.
#include "config/Nvs.h"
#include "config/Store.h"
#include "config/Wire.h"

#include "BackendConfig.h"
#include "captiveportal/CaptivePortalConfig.h"
#include "estop/EStopConfig.h"
#include "OtaUpdateConfig.h"
#include "radio/RFConfig.h"
#include "serial_console/SerialInputConfig.h"
#include "wifi/WiFiConfig.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ConfigTest {
  // Path the store's 1.x import reads inside the 1.x config partition (the Arduino firmware's "/config").
  constexpr const char* kLegacyPath = "/config";

  // The storage format the tests check against: the store's own names and each module's. Written out here on purpose,
  // so a renamed key or namespace (which would orphan what devices hold) fails a test.
  namespace Keys {
    inline constexpr const char* kPartitionCfg    = "cfg";
    inline constexpr const char* kPartitionShared = "nvs";
    namespace Ns {
      inline constexpr const char* kRoot    = "root";
      inline constexpr const char* kBackend = "backend";
      inline constexpr const char* kWifi    = "wifi";
      inline constexpr const char* kWifiCfg = "wifi.cfg";
      inline constexpr const char* kRf      = "rf";
      inline constexpr const char* kEstop   = "estop";
      inline constexpr const char* kPortal  = "portal";
      inline constexpr const char* kSerial  = "serial";
      inline constexpr const char* kOta     = "ota";
      inline constexpr const char* kAll[]   = {kRoot, kBackend, kWifi, kWifiCfg, kRf, kEstop, kPortal, kSerial, kOta};
    }  // namespace Ns
    namespace Root {
      inline constexpr const char* kSchema = "schema";
      inline constexpr const char* kLegacy = "legacy";
    }
    inline constexpr uint8_t kSchemaVersion = 1;
    namespace Backend {
      inline constexpr const char* kDomain = "domain";
      inline constexpr const char* kToken  = "token";
    }  // namespace Backend
    namespace WifiCfg {
      inline constexpr const char* kApSsid   = "ap_ssid";
      inline constexpr const char* kHostname = "hostname";
    }  // namespace WifiCfg
    namespace Rf {
      inline constexpr const char* kTxPin     = "tx_pin";
      inline constexpr const char* kKeepAlive = "keepalive";
    }  // namespace Rf
    namespace Estop {
      inline constexpr const char* kEnabled = "enabled";
      inline constexpr const char* kGpio    = "gpio";
      inline constexpr const char* kLatched = "latched";
    }  // namespace Estop
    namespace Ota {
      inline constexpr const char* kUpdateId = "update_id";
    }
  }  // namespace Keys

  // Every section's value at once: what a hub's whole config is (the role RootConfig had before the sections moved
  // into their modules). Default-constructed, every member holds its defaults.
  struct Full {
    OpenShock::Config::RFConfig rf;
    OpenShock::Config::WiFiConfig wifi;
    OpenShock::Config::CaptivePortalConfig captivePortal;
    OpenShock::Config::BackendConfig backend;
    OpenShock::Config::SerialInputConfig serialInput;
    OpenShock::Config::OtaUpdateConfig otaUpdate;
    OpenShock::Config::EStopConfig estop;

    // Every section's keys, plus the store's schema marker, so the store loads rather than fills it
    bool SaveNvs(const char* partition) const;
    // As the jsonconfig document renders it
    std::string ToJSON(bool withSensitiveData = true) const;
  };

  // Every field differs from the defaults.
  Full MakeSampleConfig();

  // Serializes as the 1.x firmware stored it (each section's FlatBuffers form in a HubConfig): a 1.x config file.
  std::vector<uint8_t> Serialize(const Full& config, bool withSensitiveData = true);

  // Decodes a HubConfig the way the store imports one (HubConfig -> jsonconfig document -> each section's FromJSON).
  bool Deserialize(const uint8_t* data, std::size_t size, Full& out);

  // Reads back every section through the modules' public accessors.
  Full Snapshot();

  // TEST_ASSERTs that every field of every section matches. When withSensitiveData
  // is false, passwords and the backend auth token are expected to be empty.
  void AssertConfigEqual(const Full& expected, const Full& actual, bool withSensitiveData = true);
  void AssertCredentialsEqual(const OpenShock::Config::WiFiCredentials& expected, const OpenShock::Config::WiFiCredentials& actual, bool withSensitiveData = true);
}  // namespace ConfigTest
