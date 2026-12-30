#pragma once

// The hub around the update manager: a bootloader with its otadata, a repository server, the portal and the gateway.
// Flash and config are ESP-IDF's own linux emulation.

#include "enums/FirmwareBootType.h"
#include "SemVer.h"

#include <esp_ota_ops.h>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace Fake {
  using Bytes = std::vector<uint8_t>;

  struct PowerCut { };  // thrown where the power goes; Boot() brings the hub back up
  struct Restart { };   // thrown where the firmware restarts the hub

  struct Reply {
    int code                            = 200;
    Bytes body                          = {};
    std::optional<std::size_t> cutAfter = {};     // the connection breaks after this many body bytes
    std::size_t chunk                   = 1024;   // body bytes per callback
    bool powerCut                       = false;  // the power goes at cutAfter, rather than the connection
  };

  struct State {
    bool radioStopping;
    bool failValidation;
    int64_t now;  // ms

    // Bootloader
    bool bootloaderRollback;  // whether it supports app rollback
    uint8_t running;
    uint8_t selected;
    std::map<uint8_t, esp_ota_img_states_t> otadata;  // by slot (partition subtype)
    std::map<uint8_t, OpenShock::SemVer> versions;    // of the app in each slot, what it reports about itself
    std::function<esp_err_t()> onSetBoot;             // in front of esp_ota_set_boot_partition
    esp_err_t imageReadError;                         // what esp_image_verify returns instead of looking, unless ESP_OK

    // Server
    std::map<std::string, Reply> replies;  // by URL; anything else is a 404
    std::vector<std::string> requests;
    bool serverDown;

    bool gatewayUp;
    std::vector<std::string> failures;  // failure messages sent to the gateway
    bool portalClosed;
    bool storeUsable;
  };
  extern State state;

  /// @brief A blank hub on 2.0.0 in slot ota_0, with matching portal assets.
  void Reset();
  /// @brief What a reset does: the bootloader picks a slot, the firmware in it initializes config and update manager.
  void Boot();
  /// @brief Boot(), then what main.cpp does with a trial whose setup succeeds or fails.
  void BootAndSetUp(bool setupOk = true);

  Bytes MakeApp(const char* board = "HostTest");
  /// @brief `data` as the release tooling packs it.
  Bytes Gzip(const Bytes& data);
  Bytes MakeWww(uint8_t seed);
  /// @brief Publishes a release. The latest version of the stable channel becomes this one.
  void Publish(const char* version, const Bytes& app, const Bytes& www);

  Bytes ReadPartition(const char* label, std::size_t size);
  bool WwwIs(const Bytes& www);

  std::string AppUrl(const char* version);
  std::string GzipAppUrl(const char* version);
  std::string WwwUrl(const char* version);
  std::string ReleaseUrl(const char* version);
  extern const char* const kLatestUrl;
  std::size_t CountRequests(const std::string& url);
}  // namespace Fake
