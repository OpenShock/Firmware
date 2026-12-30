#include <freertos/FreeRTOS.h>

#include "OtaUpdateManager.h"

const char* const TAG = "OtaUpdateManager";

#include "AppHooks.h"
#include "BoardDescriptor.h"
#include "BootPlan.h"
#include "captiveportal/Manager.h"
#include "config/Store.h"
#include "GatewayConnectionManager.h"
#include "GzipInflater.h"
#include "Hashing.h"
#include "http/ContentTypes.h"
#include "http/HTTPRequestManager.h"
#include "Logging.h"
#include "OpenShock.h"
#include "OtaUpdateConfig.h"
#include "OtaUpdateTask.h"
#include "PartitionUtils.h"
#include "SemVer.h"
#include "serialization/WSGateway.h"
#include "SimpleMutex.h"
#include "StringHelpers.h"
#include "Temporal.h"
#include "UpdateSchedule.h"
#include "util/Backoff.h"
#include "util/HexUtils.h"
#include "util/TaskUtils.h"
#include "wifi/WiFiManager.h"
#include "www/WwwPartition.h"
#include "json/Json.h"

#include <esp_event.h>
#include <esp_image_format.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <esp_system.h>
#include <esp_wifi.h>

#include <array>
#include <atomic>
#include <cstring>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

// Firmware version / commit. Regenerated every build, so this file is one of the
// few that recompile on a new commit.

/// Repository server firmware API root. Paths per firmware-api-spec.md §4.
#define OPENSHOCK_FW_REPO_API_PREFIX "/2/firmware"

// The board in these URLs is the name from the descriptor stamped into the image (Board::Get().board), so the
// repository server's per-board releases keep working unchanged now that the firmware is compiled per chip.

/// @brief Latest release for this board on a channel, with the hub's current version attached so the
/// server can answer 204 when there is nothing to do. See spec §4.2.
/// Arguments: domain, channel, board (as %.*s: length, data), version.
#define OPENSHOCK_FW_REPO_LATEST_URL_FORMAT "https://%s" OPENSHOCK_FW_REPO_API_PREFIX "/latest/%s/%.*s?version=%s"

/// @brief Artifacts for one specific version of this board: the directed-update path. See spec §4.4.
/// Arguments: domain, version, board (as %.*s: length, data).
#define OPENSHOCK_FW_REPO_VERSION_URL_FORMAT "https://%s" OPENSHOCK_FW_REPO_API_PREFIX "/versions/" SEMVER_FMT "/%.*s"

enum OtaTaskEventFlag : uint32_t {
  OTA_TASK_EVENT_UPDATE_REQUESTED  = 1 << 0,
  OTA_TASK_EVENT_WIFI_DISCONNECTED = 1 << 1,  // If both connected and disconnected are set, the current link state decides.
  OTA_TASK_EVENT_WIFI_CONNECTED    = 1 << 2,
  OTA_TASK_EVENT_CHECK_REQUESTED   = 1 << 3,
};

static std::atomic<bool> _validating = false;  // this boot is a trial, until ValidateApp()
static OpenShock::FirmwareBootType _bootType;
static bool s_pendingVerify     = false;
static TaskHandle_t _taskHandle = nullptr;
static OpenShock::SemVer _requestedVersion;
static OpenShock::SimpleMutex _requestedVersionMutex = {};

using namespace OpenShock;

static bool otaum_try_notify_task(uint32_t eventFlag)
{
  if (_taskHandle == nullptr) {
    OS_LOGW(TAG, "Unable to notify OTA task, task handle is null");
    return false;
  }

  if (xTaskNotifyIndexed(_taskHandle, TaskUtils::kNotifyIndex, eventFlag, eSetBits) != pdPASS) {
    OS_LOGE(TAG, "Failed to notify OTA task (event: 0x%08x)", static_cast<unsigned>(eventFlag));
    return false;
  }

  return true;
}

static bool otaum_try_queue_update_request(const OpenShock::SemVer& version)
{
  if (!_requestedVersionMutex.lock(pdMS_TO_TICKS(1000))) {
    OS_LOGE(TAG, "Failed to take requested version mutex");
    return false;
  }

  _requestedVersion = version;

  _requestedVersionMutex.unlock();

  return otaum_try_notify_task(OTA_TASK_EVENT_UPDATE_REQUESTED);
}

[[nodiscard]] static std::optional<OpenShock::SemVer> _tryGetRequestedVersion()
{
  if (!_requestedVersionMutex.lock(pdMS_TO_TICKS(1000))) {
    OS_LOGE(TAG, "Failed to take requested version mutex");
    return std::nullopt;
  }

  OpenShock::SemVer version = _requestedVersion;

  _requestedVersionMutex.unlock();

  return version;
}

static void otaum_evh_wifidisconnected(void* event_handler_arg, esp_event_base_t event_base, int32_t event_id, void* event_data)
{
  (void)event_handler_arg;
  (void)event_base;
  (void)event_id;
  (void)event_data;

  otaum_try_notify_task(OTA_TASK_EVENT_WIFI_DISCONNECTED);
}

static void otaum_evh_ipevent(void* event_handler_arg, esp_event_base_t event_base, int32_t event_id, void* event_data)
{
  (void)event_handler_arg;
  (void)event_base;
  (void)event_data;

  switch (event_id) {
    case IP_EVENT_GOT_IP6:
    case IP_EVENT_STA_GOT_IP:
      otaum_try_notify_task(OTA_TASK_EVENT_WIFI_CONNECTED);
      break;
    case IP_EVENT_STA_LOST_IP:
      otaum_try_notify_task(OTA_TASK_EVENT_WIFI_DISCONNECTED);
      break;
    default:
      return;
  }
}

// What the gateway is told is best effort throughout: an update works without a gateway connection (not up yet right
// after boot, or a hub that isn't linked at all), and the boot status reports the result later.
static void otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask task, float progress)
{
  if (!Serialization::Gateway::SerializeOtaUpdateProgressMessage(Config::GetOtaUpdateId(), task, progress, GatewayConnectionManager::SendMessageBIN)) {
    OS_LOGW(TAG, "Failed to send OTA install progress message");
  }
}
static void _sendFailureMessage(std::string_view message, bool fatal = false)
{
  if (!Serialization::Gateway::SerializeOtaUpdateFailedMessage(Config::GetOtaUpdateId(), message, fatal, GatewayConnectionManager::SendMessageBIN)) {
    OS_LOGW(TAG, "Failed to send OTA install failed message");
  }
}

enum class FlashResult : uint8_t {
  Ok,
  Failed,    // may work the next time
  Unusable,  // the release itself is no good for this hub
};

/// @brief Whether the descriptor in `slot` names the board this hub is, logging the verdict.
///
/// An image with no descriptor at all, a corrupt one, or a placeholder nobody stamped would run with no pins, so it is
/// refused when strict. Running unstamped ourselves passes, since there is nothing to compare to.
/// @param strict True for an image about to be made bootable: an unreadable, missing, corrupt or unstamped descriptor
///               is a refusal. False for the first-boot check against the slot we came from, where a problem reading
///               the old slot must not roll back a good image.
static bool otaum_slot_matches_this_board(const esp_partition_t* slot, const char* what, bool strict)
{
  uint8_t bytes[OPENSHOCK_BOARD_DESCRIPTOR_SIZE];
  esp_err_t err = esp_partition_read(slot, OPENSHOCK_BOARD_DESCRIPTOR_IMAGE_OFFSET, bytes, sizeof(bytes));
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to read the board descriptor of %s from %s: %s", what, slot->label, esp_err_to_name(err));
    return !strict;
  }

  BoardDescriptor other;
  switch (Board::Parse(bytes, other)) {
    case Board::ParseResult::Absent:
      OS_LOGE(TAG, "%s carries no board descriptor", what);
      return !strict;
    case Board::ParseResult::Invalid:
      OS_LOGE(TAG, "%s carries a corrupt board descriptor", what);
      return !strict;
    case Board::ParseResult::Unstamped:
      OS_LOGE(TAG, "%s was never stamped with a board and would run with no pins", what);
      return !strict;
    case Board::ParseResult::Valid:
      break;
  }

  if (!Board::IsStamped()) {
    OS_LOGW(TAG, "This image carries no valid board descriptor; accepting %s for %s unchecked", what, other.board);
    return true;
  }

  const BoardDescriptor& self = Board::Get();
  if (std::strcmp(other.board, self.board) != 0 || std::strcmp(other.chip, self.chip) != 0) {
    OS_LOGE(TAG, "%s is for %s (%s), but this hub is %s (%s)", what, other.board, other.chip, self.board, self.chip);
    return false;
  }

  OS_LOGD(TAG, "%s is for %s, matching this hub", what, other.board);
  return true;
}

/// @brief Whether the bootloader would run the image in `slot`: the check esp_ota_set_boot_partition does.
static FlashResult otaum_verify_app_image(const esp_partition_t* slot)
{
  const esp_partition_pos_t position = {.offset = slot->address, .size = slot->size};
  esp_image_metadata_t metadata      = {};

  esp_err_t err = esp_image_verify(ESP_IMAGE_VERIFY, &position, &metadata);
  if (err == ESP_OK) {
    return FlashResult::Ok;
  }

  OS_LOGE(TAG, "The app image in %s is not usable: %s", slot->label, esp_err_to_name(err));
  // The hash matched, so an invalid image was published that way. Anything else is a problem on this end.
  return err == ESP_ERR_IMAGE_INVALID ? FlashResult::Unusable : FlashResult::Failed;
}

/// @brief The gzip image sits next to the plain one: the same URL with ".gz" on the path (before any query).
static std::string otaum_gzip_url_for(std::string_view url)
{
  std::size_t pathEnd = url.find_first_of("?#");
  if (pathEnd == std::string_view::npos) {
    pathEnd = url.size();
  }

  std::string gzipUrl;
  gzipUrl.reserve(url.size() + 3);
  gzipUrl.append(url.substr(0, pathEnd)).append(".gz").append(url.substr(pathEnd));
  return gzipUrl;
}

/// @param inflater Holds the memory to decompress the gzip image with; released once the gzip attempt is over, so the
///        plain fallback and everything after the download run without it.
static FlashResult otaum_flash_app_partition(OpenShock::HTTP::Client& client, const esp_partition_t* partition, const std::string& remoteUrl, const uint8_t (&remoteHash)[32], OpenShock::GzipInflater& inflater)
{
  OS_LOGD(TAG, "Flashing app partition");

  otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask::FlashingApplication, 0.0f);

  // Drops the inactive slot's otadata entry, as esp_ota_begin does. What it says is about the image being overwritten,
  // and the next boot reads an entry for this slot as proof that the new one was selected. Fails when there is none.
  esp_ota_invalidate_inactive_ota_data_slot();

  auto onProgress = [](std::size_t current, std::size_t total, float progress) -> bool {
    OS_LOGD(TAG, "Flashing app partition: %u / %u (%.2f%%)", current, total, progress * 100.0f);

    otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask::FlashingApplication, progress);

    return true;
  };

  // Not every release has a gzip image, and the manifest does not say: try it, and on any failure (a 404 for a release
  // without one, or anything else) fall back to the plain image. Only the inactive slot was written by then.
  bool flashed = false;
  if constexpr (OpenShock::GzipInflater::kEnabled) {
    if (inflater.valid()) {
      std::string gzipUrl = otaum_gzip_url_for(remoteUrl);
      flashed             = OpenShock::FlashPartitionFromUrl(client, partition, gzipUrl.c_str(), remoteHash, onProgress, std::nullopt, &inflater);
      if (!flashed) {
        OS_LOGW(TAG, "No usable gzip app image, downloading the uncompressed one");
      }
    }
    inflater.release();
  }

  if (!flashed && !OpenShock::FlashPartitionFromUrl(client, partition, remoteUrl.c_str(), remoteHash, onProgress)) {
    OS_LOGE(TAG, "Failed to flash app partition");
    _sendFailureMessage("Failed to flash app partition");
    return FlashResult::Failed;
  }

  // The hash proved the download is what the server published; this proves the server published it for this
  // board. Checked before the slot is made bootable, so a mislabelled release never gets a chance to boot.
  if (!otaum_slot_matches_this_board(partition, "Downloaded firmware", true)) {
    _sendFailureMessage("Downloaded firmware is for a different board");
    return FlashResult::Unusable;
  }

  // Selecting the slot checks this too, but by then the portal has been replaced
  if (FlashResult result = otaum_verify_app_image(partition); result != FlashResult::Ok) {
    _sendFailureMessage("Downloaded firmware is not a valid app image");
    return result;
  }

  return FlashResult::Ok;
}

/// @brief Records whether the portal assets may be missing or not be the running app's.
static bool otaum_set_www_repair(bool needed)
{
  return Config::UpdateOtaUpdateConfig([needed](Config::OtaUpdateConfig& ota) { return std::exchange(ota.wwwRepair, needed) != needed; });
}

/// @param report Whether the gateway hears about it, i.e. it is part of an update.
static FlashResult otaum_flash_www_partition(OpenShock::HTTP::Client& client, const esp_partition_t* partition, const char* remoteUrl, const uint8_t (&remoteHash)[32], bool report)
{
  OS_LOGD(TAG, "Flashing www partition");

  auto fail = [report](FlashResult result, const char* message) {
    OS_LOGE(TAG, "%s", message);
    if (report) {
      _sendFailureMessage(message);
    }
    return result;
  };

  auto onProgress = [report](std::size_t current, std::size_t total, float progress) -> bool {
    OS_LOGD(TAG, "Flashing www partition: %u / %u (%.2f%%)", current, total, progress * 100.0f);

    if (report) {
      otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask::FlashingFilesystem, progress);
    }

    return true;
  };

  if (report) {
    otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask::FlashingFilesystem, 0.0f);
  }

  // This partition holds the only copy of the portal. Refuse a header this firmware can't read before the first erase,
  // and from that erase on have it on record that the assets need repair: that outlives a failed download, a power cut
  // and a rollback of the app they were for.
  bool formatMismatch = false;
  auto accept         = [partition, &formatMismatch](std::span<const uint8_t> header) -> bool {
    if (auto error = Www::CheckHeader(header, partition->size)) {
      OS_LOGE(TAG, "The downloaded www image is not usable: %s", Www::ParseErrorName(*error));
      formatMismatch = true;
      return false;
    }
    if (!otaum_set_www_repair(true)) {
      OS_LOGE(TAG, "Failed to record that the portal assets are being replaced");
      return false;
    }
    return true;
  };

  if (!OpenShock::FlashPartitionFromUrl(client, partition, remoteUrl, remoteHash, onProgress, HeaderCheck {Www::kHeaderSize, accept})) {
    return formatMismatch ? fail(FlashResult::Unusable, "The downloaded image is not a usable www image") : fail(FlashResult::Failed, "Failed to flash www partition");
  }

  if (report) {
    otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask::VerifyingFilesystem, 0.0f);
  }

  // The hash matched, so an image that doesn't parse was published that way
  if (!Www::VerifyPartition(partition)) {
    return fail(FlashResult::Unusable, "The flashed www image is not valid");
  }

  return FlashResult::Ok;
}

static bool otaum_www_is_current(const esp_partition_t* partition, const uint8_t (&releaseHash)[32])
{
  std::array<uint8_t, 32> hash {};
  return Www::ImageSha256(partition, hash) && memcmp(hash.data(), releaseHash, hash.size()) == 0;
}

// Keeps the captive portal closed while the www partition it serves from changes, and lets it open again afterwards.
class PortalClosed {
  DISABLE_COPY(PortalClosed);
  DISABLE_MOVE(PortalClosed);

public:
  PortalClosed()
    : m_closed(CaptivePortal::ForceClose(5000U))  // stopped, or timed out after 5 seconds
  {
  }
  ~PortalClosed()
  {
    if (!m_keepClosed) CaptivePortal::ReleaseForceClose();
  }

  [[nodiscard]] bool closed() const { return m_closed; }
  void keepClosed() { m_keepClosed = true; }

private:
  bool m_closed;
  bool m_keepClosed = false;
};

enum class InstallResult : uint8_t {
  Installed,  // restart into it
  Failed,     // may work the next time
  Refused,    // won't work the next time either, but not because of the release
  Unusable,   // the release itself is no good for this hub
};

static InstallResult otaum_install(HTTP::Client& client, const SemVer& version)
{
  OS_LOGD(TAG, "Updating to version: " SEMVER_FMT, SEMVER_ARG(version));

  // Nothing about the update could be recorded, and the new firmware would find no usable config store either and roll
  // itself back (see main.cpp)
  if (!Config::HasUsableStore()) {
    OS_LOGE(TAG, "The config store is not usable, refusing to update");
    return InstallResult::Refused;
  }

  // Generate random int32_t for this update.
  int32_t updateId = static_cast<int32_t>(esp_random());
  if (!Config::SetOtaUpdateId(updateId)) {
    OS_LOGE(TAG, "Failed to set OTA update ID");
    return InstallResult::Failed;
  }
  if (!Config::SetOtaUpdateStep(OpenShock::OtaUpdateStep::Updating)) {
    OS_LOGE(TAG, "Failed to set OTA update step");
    return InstallResult::Failed;
  }

  // Every return but the last abandons the update; don't leave the step at Updating for the next boot to report.
  // Only resets Updating, so a step another task moved on (or our own Updated below) is left alone.
  struct ResetStepOnFailure {
    bool succeeded = false;
    ~ResetStepOnFailure()
    {
      if (!succeeded) Config::CompareExchangeOtaUpdateStep(OpenShock::OtaUpdateStep::Updating, OpenShock::OtaUpdateStep::None);
    }
  } resetStepOnFailure;

  if (!Serialization::Gateway::SerializeOtaUpdateStartedMessage(updateId, version, GatewayConnectionManager::SendMessageBIN)) {
    OS_LOGW(TAG, "Failed to send OTA update started message");
  }

  otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask::FetchingMetadata, 0.0f);

  // Fetch current release.
  auto maybeRelease = OtaUpdateManager::TryGetFirmwareRelease(client, version);
  if (!maybeRelease) {
    OS_LOGE(TAG, "Failed to fetch firmware release");
    _sendFailureMessage("Failed to fetch firmware release");
    return InstallResult::Failed;
  }
  const OtaUpdateManager::FirmwareRelease& release = *maybeRelease;

  // Print release.
  OS_LOGD(TAG, "Firmware release:");
  OS_LOGD(TAG, "  Version:                " SEMVER_FMT, SEMVER_ARG(version));
  OS_LOGD(TAG, "  App binary URL:         %.*s", static_cast<int>(release.appBinaryUrl.length()), release.appBinaryUrl.data());
  OS_LOGD(TAG, "  App binary hash:        %s", HexUtils::ToHex<32>(release.appBinaryHash).data());
  OS_LOGD(TAG, "  www image URL:  %.*s", static_cast<int>(release.wwwBinaryUrl.length()), release.wwwBinaryUrl.data());
  OS_LOGD(TAG, "  www image hash: %s", HexUtils::ToHex<32>(release.wwwBinaryHash).data());

  // Get available app update partition.
  const esp_partition_t* appPartition = esp_ota_get_next_update_partition(nullptr);
  if (appPartition == nullptr) {
    OS_LOGE(TAG, "Failed to get app update partition");
    _sendFailureMessage("Failed to get app update partition");
    return InstallResult::Refused;
  }

  // The portal assets go into the www partition
  const esp_partition_t* wwwPartition = Www::FindPartition();
  if (wwwPartition == nullptr) {
    OS_LOGE(TAG, "Failed to find the www partition");
    _sendFailureMessage("Failed to find www partition");
    return InstallResult::Refused;
  }

  otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask::PreparingForUpdate, 0.0f);

  // Closed for the whole install: it serves from the www partition, and the app slot is swapped under it. On success it
  // stays closed until the restart.
  PortalClosed portal;
  if (!portal.closed()) {
    OS_LOGE(TAG, "Failed to force close captive portal (timed out)");
    _sendFailureMessage("Failed to force close captive portal (timed out)");
    return InstallResult::Failed;
  }

  auto failure = [](FlashResult result) {
    return result == FlashResult::Unusable ? InstallResult::Unusable : InstallResult::Failed;
  };

  // Allocated before the downloads connect to the artifact host, so whether to fetch the gzip image is decided on
  // memory already held rather than found missing mid-download. Kept only if enough is left for TLS.
  OpenShock::GzipInflater inflater;  // a never-valid stub without CONFIG_OPENSHOCK_OTA_GZIP

  // Validate the inactive app before touching the only copy of the portal.
  if (FlashResult result = otaum_flash_app_partition(client, appPartition, release.appBinaryUrl, release.appBinaryHash, inflater); result != FlashResult::Ok) {
    return failure(result);
  }
  if (!otaum_www_is_current(wwwPartition, release.wwwBinaryHash)) {
    if (FlashResult result = otaum_flash_www_partition(client, wwwPartition, release.wwwBinaryUrl.c_str(), release.wwwBinaryHash, true); result != FlashResult::Ok) {
      return failure(result);
    }
  }

  otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask::MarkingApplicationBootable, 0.0f);

  // A failed settings write must never leave a new app selected for the next restart. The slot goes on record with the
  // step: a restart before it is selected below still runs this app, and must not take itself for the new one.
  const bool recorded = Config::UpdateOtaUpdateConfig([&](Config::OtaUpdateConfig& ota) {
    ota.targetSlot     = static_cast<uint8_t>(appPartition->subtype);
    ota.targetUpdateId = updateId;
    ota.targetVersion  = version.toString();
    ota.updateStep     = OtaUpdateStep::Updated;
    return true;
  });
  if (!recorded) {
    _sendFailureMessage("Failed to set OTA update step");
    return InstallResult::Failed;
  }
  if (esp_ota_set_boot_partition(appPartition) != ESP_OK) {
    Config::CompareExchangeOtaUpdateStep(OtaUpdateStep::Updated, OtaUpdateStep::None);
    _sendFailureMessage("Failed to set app partition bootable");
    return InstallResult::Failed;
  }
  resetStepOnFailure.succeeded = true;
  portal.keepClosed();

  // Send reboot message.
  otaum_send_progress_msg(Serialization::Types::OtaUpdateProgressTask::Rebooting, 0.0f);
  return InstallResult::Installed;
}

/// @brief Puts the running app's own portal assets back, after an install that replaced them did not go through.
/// @return False if it has to be tried again.
static bool otaum_repair_www(HTTP::Client& client, const esp_partition_t* partition)
{
  OS_LOGW(TAG, "The portal assets may not belong to this firmware, restoring them");

  auto release = OtaUpdateManager::TryGetFirmwareRelease(client, OpenShock::Constants::FirmwareVersion());
  if (!release) {
    OS_LOGE(TAG, "Failed to look up the portal assets of the running version");
    return false;
  }

  if (!otaum_www_is_current(partition, release->wwwBinaryHash)) {
    PortalClosed portal;
    if (!portal.closed()) {
      OS_LOGE(TAG, "Failed to force close captive portal (timed out)");
      return false;
    }
    // Asked again with the portal's mapping out of the way: failing to map a second one also looks like a bad image
    if (!otaum_www_is_current(partition, release->wwwBinaryHash) && otaum_flash_www_partition(client, partition, release->wwwBinaryUrl.c_str(), release->wwwBinaryHash, false) != FlashResult::Ok) {
      return false;
    }
  }

  OS_LOGI(TAG, "The portal assets match the running firmware");
  return otaum_set_www_repair(false);
}

// Owned by the update task, and by Init() before it starts
struct TaskState {
  OtaUpdateManager::UpdateSchedule schedule;
  bool wwwChecked = false;  // the assets were validated once this boot
  bool wwwInvalid = false;  // ... and were no good
  Backoff wwwBackoff {60'000, 60 * 60'000};
};
static TaskState s_task;

/// @brief Looks for an update on behalf of `trigger` and installs it.
/// @param[out] installed Set when the hub has to restart into the new firmware.
static OtaUpdateManager::UpdateSchedule::Outcome otaum_attempt(HTTP::Client& client, OtaUpdateManager::UpdateSchedule::Trigger trigger, const Config::OtaUpdateConfig& config, bool& installed)
{
  using Schedule = OtaUpdateManager::UpdateSchedule;

  std::optional<SemVer> version;
  if (trigger == Schedule::Trigger::Directed) {
    version = _tryGetRequestedVersion();
  } else {
    OS_LOGD(TAG, "Checking for updates");
    version = OtaUpdateManager::TryGetFirmwareVersion(client, config.updateChannel);
  }
  if (!version) {
    OS_LOGE(TAG, "Failed to get the version to install");
    return Schedule::Outcome::LookupFailed;
  }

  if (*version == OpenShock::Constants::FirmwareVersion()) {
    OS_LOGI(TAG, "Requested version is already installed");
    return Schedule::Outcome::Done;
  }

  // Installing it again on our own would go round in circles. Someone asking for it may know better.
  const std::string versionStr = version->toString();
  if (Schedule::IsAutomatic(trigger) && versionStr == config.failedVersion) {
    OS_LOGW(TAG, "Version %s failed on this hub before, not installing it unless asked to", versionStr.c_str());
    return Schedule::Outcome::Done;
  }

  switch (otaum_install(client, *version)) {
    case InstallResult::Installed:
      installed = true;
      return Schedule::Outcome::Done;
    case InstallResult::Failed:
      return Schedule::Outcome::InstallFailed;
    case InstallResult::Unusable:
      if (!Config::UpdateOtaUpdateConfig([&](Config::OtaUpdateConfig& ota) {
        ota.failedVersion = versionStr;
        return true;
      }))
      {
        OS_LOGE(TAG, "Could not record that version %s is unusable", versionStr.c_str());
      }
      return Schedule::Outcome::Done;
    case InstallResult::Refused:
      break;
  }
  return Schedule::Outcome::Done;
}

bool OtaUpdateManager::Task::Run(bool updateRequested, bool checkRequested, bool connected)
{
  if (updateRequested) s_task.schedule.RequestDirected();
  if (checkRequested) s_task.schedule.RequestCheck();

  // Not during the trial either: an update would overwrite the image to roll back to
  if (!connected || _validating) {
    return false;
  }

  const Config::OtaUpdateConfig config = Config::GetOtaUpdateConfig();

  if (updateRequested && !config.allowBackendManagement) {
    OS_LOGW(TAG, "Ignoring backend update request, backend management is disabled");
  }

  // Hold WiFi through installation or portal repair, including failure cleanup.
  // Acquire before Next so a pending radio shutdown cannot consume the request.
  WiFiManager::RadioHold radio;
  if (!radio.acquired()) return false;

  const UpdateSchedule::Trigger trigger = s_task.schedule.Next(
    OpenShock::millis(),
    {
      .enabled           = config.isEnabled,
      .paused            = config.requireManualApproval,
      .checkOnStartup    = config.checkOnStartup,
      .checkPeriodically = config.checkPeriodically,
      .intervalMinutes   = config.checkInterval,
      .allowDirected     = config.allowBackendManagement,
    }
  );

  if (trigger != UpdateSchedule::Trigger::None) {
    // Reuse a single connection for this update's sequential CDN requests
    // (version -> release -> app binary -> www image).
    HTTP::Client client;

    bool installed                        = false;
    const UpdateSchedule::Outcome outcome = otaum_attempt(client, trigger, config, installed);
    if (installed) {
      return true;
    }
    if (s_task.schedule.Finish(trigger, outcome, OpenShock::millis())) {
      OS_LOGW(TAG, "The update check or installation failed, it will be tried again");
    }
    return false;
  }

  if (!config.isEnabled || config.requireManualApproval) {
    return false;
  }

  const esp_partition_t* wwwPartition = Www::FindPartition();
  if (wwwPartition == nullptr) {
    return false;
  }
  if (!s_task.wwwChecked) {
    s_task.wwwChecked = true;
    s_task.wwwInvalid = !Www::VerifyPartition(wwwPartition);
  }
  if ((config.wwwRepair || s_task.wwwInvalid) && s_task.wwwBackoff.ready(OpenShock::millis())) {
    HTTP::Client client;
    if (otaum_repair_www(client, wwwPartition)) {
      s_task.wwwInvalid = false;
      s_task.wwwBackoff.reset();
    } else {
      s_task.wwwBackoff.backOff(OpenShock::millis());
    }
  }
  return false;
}

static void otaum_updatetask(void* arg)
{
  (void)arg;

  OS_LOGD(TAG, "OTA update task started");

  bool connected = false;

  // Update task loop.
  while (true) {
    // Wait for event.
    uint32_t eventBits = 0;
    xTaskNotifyWaitIndexed(TaskUtils::kNotifyIndex, 0, UINT32_MAX, &eventBits, pdMS_TO_TICKS(5000));  // TODO: wait for rest time

    bool gotConnected    = (eventBits & OTA_TASK_EVENT_WIFI_CONNECTED) != 0;
    bool gotDisconnected = (eventBits & OTA_TASK_EVENT_WIFI_DISCONNECTED) != 0;

    if (gotConnected && gotDisconnected) {
      // Both edges were coalesced into one wait, so their order is unknown; ask for the current link state.
      connected = WiFiManager::IsConnected();
      OS_LOGD(TAG, "WiFi connection changed, now %s", connected ? "connected" : "disconnected");
    } else if (gotDisconnected) {
      OS_LOGD(TAG, "WiFi disconnected");
      connected = false;
    } else if (gotConnected && !connected) {
      OS_LOGD(TAG, "WiFi connected");
      connected = true;
    }

    if (OtaUpdateManager::Task::Run((eventBits & OTA_TASK_EVENT_UPDATE_REQUESTED) != 0, (eventBits & OTA_TASK_EVENT_CHECK_REQUESTED) != 0, connected)) {
      break;
    }
  }

  // Reboot into new firmware.
  OS_LOGI(TAG, "Restarting into new firmware...");
  vTaskDelay(pdMS_TO_TICKS(200));
  esp_restart();
}

/// @brief Fetches the repository server domain from runtime config.
///
/// Historically named cdnDomain, from when OTA metadata was flat files served straight off the CDN.
/// It now addresses the repository server's JSON API; artifact URLs come back absolute in the response,
/// so the CDN host no longer has to be known by the hub.
[[nodiscard]] static std::optional<std::string> otaum_try_get_repo_domain()
{
  std::string domain = Config::GetOtaUpdateConfig().cdnDomain;
  if (domain.empty()) {
    OS_LOGE(TAG, "OTA repository domain is not configured");
    return std::nullopt;
  }
  return domain;
}

/// @brief Issues a GET against the repository API and parses the body as JSON.
/// @param body Receives the response body. JsonView is zero-copy, so this must outlive `doc`.
/// @param acceptedCodes Response codes to treat as success. 204 is handled by the caller and must not
///                      reach the parser; an empty body is not valid JSON.
/// @return The response code, or std::nullopt if the request or the JSON parse failed.
[[nodiscard]] static std::optional<int> otaum_try_get_json(HTTP::Client& client, const char* url, std::span<const uint16_t> acceptedCodes, std::string& body, JSON::JsonDocument& doc)
{
  auto response = client.GetString(
    url,
    {
      {"Accept", HTTP::ContentType::JSON}
  },
    acceptedCodes
  );
  if (response.result != OpenShock::HTTP::RequestResult::Success) {
    OS_LOGE(TAG, "Request failed: %s [%d]", response.ResultToString(), response.code);
    return std::nullopt;
  }

  int code = response.code;
  body     = std::move(response.data);

  // 204 carries no body; the caller decides what that means for the endpoint it called.
  if (code == 204) {
    return code;
  }

  if (!doc.parse(body)) {
    OS_LOGE(TAG, "Failed to parse response JSON");
    return std::nullopt;
  }

  return code;
}

static OtaUpdateManager::SlotState otaum_slot_state(esp_ota_img_states_t state)
{
  using OtaUpdateManager::SlotState;
  switch (state) {
    case ESP_OTA_IMG_NEW:
      return SlotState::New;
    case ESP_OTA_IMG_PENDING_VERIFY:
      return SlotState::PendingVerify;
    case ESP_OTA_IMG_VALID:
      return SlotState::Valid;
    default:
      return SlotState::Unknown;
  }
}

bool OtaUpdateManager::Init()
{
  AppHooks::RegisterOtaUpdateManager(OtaUpdateManager::GetFirmwareBootType, OtaUpdateManager::TryStartFirmwareUpdate, OtaUpdateManager::RequestUpdateCheck);

  esp_err_t err;

  OS_LOGD(TAG, "Fetching current partition");

  // Fetch current partition info.
  const esp_partition_t* partition = esp_ota_get_running_partition();
  if (partition == nullptr) {
    OS_PANIC(TAG, "Failed to get currently running partition");
    return false;  // Unreachable, here to make tooling happy
  }

  OS_LOGD(TAG, "Fetching partition state");

  // Get OTA state for said partition. A slot nothing was ever recorded about is one that was flashed over USB.
  esp_ota_img_states_t imageState = ESP_OTA_IMG_UNDEFINED;
  err                             = esp_ota_get_state_partition(partition, &imageState);
  if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
    OS_PANIC(TAG, "Failed to get partition state: %s", esp_err_to_name(err));
    return false;  // Unreachable, here to make tooling happy
  }

  OS_LOGD(TAG, "Fetching previous update step");
  const Config::OtaUpdateConfig config = Config::GetOtaUpdateConfig();

  bool targetSelected = false;
  if (config.HasTarget()) {
    esp_ota_img_states_t targetState;
    const esp_partition_t* target = esp_partition_find_first(ESP_PARTITION_TYPE_APP, static_cast<esp_partition_subtype_t>(config.targetSlot), nullptr);
    targetSelected                = target != nullptr && esp_ota_get_state_partition(target, &targetState) == ESP_OK;
  }

  const BootPlan plan = PlanBoot({
    .step           = config.updateStep,
    .running        = otaum_slot_state(imageState),
    .targetKnown    = config.HasTarget(),
    .runningTarget  = config.targetSlot == static_cast<uint8_t>(partition->subtype),
    .targetSelected = targetSelected,
  });

  s_task          = TaskState();
  _bootType       = plan.bootType;
  _validating     = plan.validate;
  s_pendingVerify = imageState == ESP_OTA_IMG_PENDING_VERIFY;

  const bool recorded = Config::UpdateOtaUpdateConfig([&](Config::OtaUpdateConfig& ota) {
    bool changed = std::exchange(ota.updateStep, plan.step) != plan.step;
    if (plan.installFailed && !ota.targetVersion.empty() && ota.failedVersion != ota.targetVersion) {
      ota.failedVersion = ota.targetVersion;
      changed           = true;
    }
    if (plan.bootType == FirmwareBootType::NewFirmware && plan.validate && !ota.HasTarget()) {
      // Installed by a firmware that doesn't record it. Do it now, for whichever firmware boots after a failed trial.
      ota.targetSlot     = static_cast<uint8_t>(partition->subtype);
      ota.targetUpdateId = ota.updateId;
      ota.targetVersion  = OpenShock::Constants::FirmwareVersion().toString();
      changed            = true;
    }
    return changed;
  });
  if (!recorded) {
    OS_LOGE(TAG, "Could not record the state of the update, continuing without");
  }
  if (plan.installFailed) {
    OS_LOGW(TAG, "The update to %s was rolled back", config.targetVersion.c_str());
  }

  // Start OTA update task.
  if (TaskUtils::TaskCreateExpensive(otaum_updatetask, "OTA Update", CONFIG_OPENSHOCK_OTA_TASK_STACK_SIZE, nullptr, 1, &_taskHandle) != pdPASS) {
    OS_LOGE(TAG, "Failed to create OTA update task");
    return false;
  }

  err = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, otaum_evh_ipevent, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register event handler for IP_EVENT: %s", esp_err_to_name(err));
    return false;
  }

  err = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, otaum_evh_wifidisconnected, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register event handler for WIFI_EVENT: %s", esp_err_to_name(err));
    return false;
  }

  err = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_STOP, otaum_evh_wifidisconnected, nullptr);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to register event handler for WIFI_EVENT: %s", esp_err_to_name(err));
    return false;
  }

  return true;
}

std::optional<OpenShock::SemVer> OtaUpdateManager::TryGetFirmwareVersion(HTTP::Client& client, OtaUpdateChannel channel)
{
  const char* channelName = OtaUpdateChannelName(channel);

  auto domain = otaum_try_get_repo_domain();
  if (!domain) {
    return std::nullopt;
  }

  std::string uri;
  const auto board = Board::Name();
  if (!FormatToString(uri, OPENSHOCK_FW_REPO_LATEST_URL_FORMAT, domain->c_str(), channelName, static_cast<int>(board.size()), board.data(), OpenShock::Constants::FW_VERSION)) {
    OS_LOGE(TAG, "Failed to format URL");
    return std::nullopt;
  }

  OS_LOGD(TAG, "Fetching latest firmware version from %s", uri.c_str());

  std::string body;
  JSON::JsonDocument doc;
  auto code = otaum_try_get_json(client, uri.c_str(), std::array<uint16_t, 2> {200, 204}, body, doc);
  if (!code) {
    return std::nullopt;
  }

  // 204 means the server compared our version against the channel head and found no work to do.
  // Report the running version back so the caller's "already installed" check short-circuits.
  if (*code == 204) {
    OS_LOGD(TAG, "Already on the latest version for this channel");
    return OpenShock::Constants::FirmwareVersion();
  }

  // Owned, not a view into scratch: a valid SemVer has no length limit, and this runs once per update check
  auto versionStr = doc.root()["version"].tryGetStr();
  if (!versionStr) {
    OS_LOGE(TAG, "Response is missing a 'version' string");
    return std::nullopt;
  }

  auto version = OpenShock::TryParseSemVer(*versionStr);
  if (!version) {
    OS_LOGE(TAG, "Failed to parse firmware version: %.*s", static_cast<int>(versionStr->size()), versionStr->data());
    return std::nullopt;
  }

  return version;
}

static bool _tryParseIntoHash(std::string_view hash, uint8_t (&hashBytes)[32])
{
  if (hash.size() != 64) {
    OS_LOGE(TAG, "Invalid hash length %u, expected 64", static_cast<unsigned>(hash.size()));
    return false;
  }

  if (HexUtils::TryParseHex(hash, std::span<uint8_t>(hashBytes)) != 32) {
    OS_LOGE(TAG, "Failed to parse hash: %.*s", static_cast<int>(hash.size()), hash.data());
    return false;
  }

  return true;
}

/// @brief Pulls the app and staticfs artifacts out of a board release response.
///
/// OTA is per-partition, so the hub wants exactly these two. The 'merged' artifact is deliberately
/// ignored: it is a full-flash esptool image (bootloader at 0x1000, partition table at 0x8000, app at
/// 0x10000, www image at its offset) meant for USB flashing a blank device. Writing it into an OTA app
/// slot would put a bootloader image where the app belongs. See firmware-api-spec.md §9.2.
[[nodiscard]] static std::optional<OtaUpdateManager::FirmwareRelease> otaum_parse_board_artifacts(JSON::JsonView root)
{
  auto artifacts = root["artifacts"];
  if (!artifacts.isArray()) {
    OS_LOGE(TAG, "Response is missing an 'artifacts' array");
    return std::nullopt;
  }

  OtaUpdateManager::FirmwareRelease release {};

  bool foundApp = false, foundWww = false;

  int count = artifacts.count();
  for (int i = 0; i < count; i++) {
    auto artifact = artifacts.at(i);

    char typeScratch[16];
    auto typeStr = artifact["type"].tryGetStrView(typeScratch);
    if (!typeStr) {
      continue;
    }
    auto urlStr = artifact["url"].tryGetStr();
    if (!urlStr) {
      continue;
    }
    char hashScratch[64];
    auto hashStr = artifact["sha256Hash"].tryGetStrView(hashScratch);
    if (!hashStr) {
      continue;
    }

    if (*typeStr == "app") {
      if (foundApp) {
        OS_LOGE(TAG, "Duplicate 'app' artifact");
        return std::nullopt;
      }
      if (!_tryParseIntoHash(*hashStr, release.appBinaryHash)) {
        return std::nullopt;
      }
      release.appBinaryUrl = std::move(*urlStr);
      foundApp             = true;
    } else if (*typeStr == "staticfs") {
      if (foundWww) {
        OS_LOGE(TAG, "Duplicate 'staticfs' artifact");
        return std::nullopt;
      }
      if (!_tryParseIntoHash(*hashStr, release.wwwBinaryHash)) {
        return std::nullopt;
      }
      release.wwwBinaryUrl = std::move(*urlStr);
      foundWww             = true;
    }
  }

  if (!foundApp) {
    OS_LOGE(TAG, "Release is missing an 'app' artifact");
    return std::nullopt;
  }

  if (!foundWww) {
    OS_LOGE(TAG, "Release is missing a 'staticfs' artifact");
    return std::nullopt;
  }

  return release;
}

std::optional<OtaUpdateManager::FirmwareRelease> OtaUpdateManager::TryGetFirmwareRelease(HTTP::Client& client, const OpenShock::SemVer& version)
{
  auto domain = otaum_try_get_repo_domain();
  if (!domain) {
    return std::nullopt;
  }

  std::string uri;
  const auto board = Board::Name();
  if (!FormatToString(uri, OPENSHOCK_FW_REPO_VERSION_URL_FORMAT, domain->c_str(), SEMVER_ARG(version), static_cast<int>(board.size()), board.data())) {
    OS_LOGE(TAG, "Failed to format URL");
    return std::nullopt;
  }

  OS_LOGD(TAG, "Fetching firmware release from %s", uri.c_str());

  std::string body;
  JSON::JsonDocument doc;
  if (!otaum_try_get_json(client, uri.c_str(), std::array<uint16_t, 1> {200}, body, doc)) {
    return std::nullopt;
  }

  return otaum_parse_board_artifacts(doc.root());
}

bool OtaUpdateManager::TryStartFirmwareUpdate(const OpenShock::SemVer& version)
{
  // The version ends up in the firmware repository URL path: only the SemVer grammar may get there
  if (!version.isValid()) {
    OS_LOGE(TAG, "Rejecting firmware update to an invalid version");
    return false;
  }

  const auto config = Config::GetOtaUpdateConfig();
  if (!config.isEnabled || config.requireManualApproval || !config.allowBackendManagement) return false;

  OS_LOGD(TAG, "Requesting firmware version " SEMVER_FMT, SEMVER_ARG(version));

  return otaum_try_queue_update_request(version);
}

bool OtaUpdateManager::RequestUpdateCheck()
{
  const auto config = Config::GetOtaUpdateConfig();
  return config.isEnabled && !config.requireManualApproval && otaum_try_notify_task(OTA_TASK_EVENT_CHECK_REQUESTED);
}

FirmwareBootType OtaUpdateManager::GetFirmwareBootType()
{
  return _bootType;
}

bool OtaUpdateManager::IsValidatingApp()
{
  return _validating;
}

bool OtaUpdateManager::IsPendingImageForThisBoard()
{
  // The slot we were installed from is the other OTA slot, which is also the next update target.
  const esp_partition_t* previous = esp_ota_get_next_update_partition(nullptr);
  if (previous == nullptr) {
    OS_LOGW(TAG, "No previous app slot to check the board against");
    return true;
  }

  return otaum_slot_matches_this_board(previous, "The previous firmware", false);
}

void OtaUpdateManager::InvalidateAndRollback()
{
  // Set OTA boot type in config, and the version to stay away from.
  const bool recorded = Config::UpdateOtaUpdateConfig([](Config::OtaUpdateConfig& ota) {
    ota.updateStep    = OtaUpdateStep::RollingBack;
    ota.failedVersion = ota.HasTarget() ? ota.targetVersion : OpenShock::Constants::FirmwareVersion().toString();
    return true;
  });
  if (!recorded) {
    OS_LOGE(TAG, "Could not record rollback, proceeding with rollback");
  }

  switch (esp_ota_mark_app_invalid_rollback_and_reboot()) {
    case ESP_FAIL:
      OS_LOGE(TAG, "Rollback failed (ESP_FAIL)");
      break;
    case ESP_ERR_OTA_ROLLBACK_FAILED:
      OS_LOGE(TAG, "Rollback failed (ESP_ERR_OTA_ROLLBACK_FAILED)");
      break;
    default:
      OS_LOGE(TAG, "Rollback failed (Unknown)");
      break;
  }

  // Set OTA boot type in config.
  if (!Config::SetOtaUpdateStep(OpenShock::OtaUpdateStep::None)) {
    OS_LOGE(TAG, "Failed to set OTA firmware boot type");
  }

  esp_restart();
}

bool OtaUpdateManager::ValidateApp()
{
  if (esp_err_t err = esp_ota_mark_app_valid_cancel_rollback(); err != ESP_OK) {
    OS_LOGE(TAG, "Failed to mark the app valid: %s", esp_err_to_name(err));
    // A failed otadata write can make a second read fail too. Keep the rollback
    // slot protected until the bootloader resolves this trial on restart.
    if (s_pendingVerify) return false;
  }

  // Set OTA boot type in config.
  if (_bootType == FirmwareBootType::NewFirmware) {
    const bool recorded = Config::UpdateOtaUpdateConfig([](Config::OtaUpdateConfig& ota) {
      ota.updateStep = OtaUpdateStep::Validated;
      ota.wwwRepair  = false;  // The assets were installed along with this app
      if (ota.failedVersion == ota.targetVersion) {
        ota.failedVersion.clear();
      }
      return true;
    });
    if (!recorded) {
      OS_LOGE(TAG, "App validated but could not persist the update step");
    }
  }

  _validating = false;
  return true;
}
