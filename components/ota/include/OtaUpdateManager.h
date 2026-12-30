#pragma once

#include "enums/FirmwareBootType.h"
#include "enums/OtaUpdateChannel.h"
#include "SemVer.h"

#include <array>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace OpenShock::HTTP {
  class Client;
}

namespace OpenShock::OtaUpdateManager {
  [[nodiscard]] bool Init();

  struct FirmwareRelease {
    std::string appBinaryUrl;
    uint8_t appBinaryHash[32];  // of the image, so it also checks what `appBinaryUrl` + ".gz" decompresses to
    std::string wwwBinaryUrl;   // the `staticfs` artifact: the www image (www.bin)
    uint8_t wwwBinaryHash[32];
  };

  /// @brief Asks the repository server for the head of a channel for this board.
  /// @return The version to install, or std::nullopt on failure. When the hub is already current the server
  ///         answers 204 and this is the running version, so an equality check skips the update.
  [[nodiscard]] std::optional<OpenShock::SemVer> TryGetFirmwareVersion(HTTP::Client& client, OtaUpdateChannel channel);

  /// @brief Fetches the app and staticfs artifacts for a specific version of this board.
  [[nodiscard]] std::optional<FirmwareRelease> TryGetFirmwareRelease(HTTP::Client& client, const OpenShock::SemVer& version);

  bool TryStartFirmwareUpdate(const OpenShock::SemVer& version);

  /// @brief Asks the update task to check the configured channel for a new version as soon as it can.
  bool RequestUpdateCheck();

  FirmwareBootType GetFirmwareBootType();
  /// @brief Whether this boot is a trial of newly installed firmware, to be ended with ValidateApp() or
  ///        InvalidateAndRollback(). Also the case under a bootloader without rollback support, which boots the image
  ///        like any other: there a failed setup is rolled back too, but not a crash.
  bool IsValidatingApp();

  /// @brief On the first boot of a freshly installed image, whether it was meant for this board.
  ///
  /// Compares the running image's board descriptor with the one in the slot it was installed from. The update
  /// path already refuses a foreign image before it is made bootable; this is the second line, for an image that
  /// got into the slot some other way. A slot without a descriptor (a pre-descriptor build, or empty) cannot be
  /// compared and passes.
  /// @return false when the previous slot names a different board, in which case the caller should roll back.
  bool IsPendingImageForThisBoard();

  void InvalidateAndRollback();
  /// False if a pending image could not be validated and must restart.
  [[nodiscard]] bool ValidateApp();
}  // namespace OpenShock::OtaUpdateManager
