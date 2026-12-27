#include <freertos/FreeRTOS.h>

#include "migration/StorageMigration.h"

const char* const TAG = "StorageMigration";

#include "captiveportal/Manager.h"
#include "config/Migration.h"
#include "estop/EStopManager.h"
#include "http/HTTPRequestManager.h"
#include "Logging.h"
#include "OpenShock.h"
#include "OtaUpdateManager.h"
#include "partition_layout/LiveTable.h"
#include "partition_layout/PartitionTable.h"
#include "SimpleMutex.h"
#include "TableAttempts.h"
#include "Temporal.h"
#include "util/TaskUtils.h"
#include "wifi/WiFiManager.h"
#include "www/Migration.h"
#include "www/Staging.h"
#include "www/WwwPartition.h"

#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>

using namespace OpenShock;
namespace PT       = OpenShock::PartitionTable;
namespace Attempts = OpenShock::Migration::TableAttempts;

namespace {
  constexpr TickType_t kWifiPoll       = pdMS_TO_TICKS(5'000);
  constexpr TickType_t kEStopPoll      = pdMS_TO_TICKS(5'000);
  constexpr TickType_t kRetryDelay     = pdMS_TO_TICKS(10 * 60'000);  // a network, server or busy-hub problem
  constexpr TickType_t kReadRetryDelay = pdMS_TO_TICKS(30'000);       // a flash read or write that failed

  struct WwwSource {
    std::string url;
    uint8_t sha256[32];
  };

  TaskHandle_t s_task = nullptr;
  SimpleMutex s_requestMutex {};
  std::optional<WwwSource> s_requestedWww;  // Guarded by s_requestMutex; kept until a migration succeeds or a new request replaces it
  std::atomic<bool> s_requested = false;    // `migrate now` or `migrate www`: try even when the tries are used up
  bool s_saidNoRelease          = false;

  struct Pending {
    bool cfg;  // `config` is still the 1.x littlefs and there is no `cfg`
    bool www;  // `static0` is still the 1.x littlefs and there is no `www`
  };

  // What the live table still has to migrate; nullopt when it cannot be read.
  std::optional<Pending> readPending()
  {
    struct Tables {
      PT::Bytes live;
      PT::Table parsed;
    };
    auto tables = std::make_unique<Tables>();
    if (!PT::ReadLiveBytes(tables->live) || !PT::Parse(tables->live, tables->parsed)) {
      OS_LOGE(TAG, "Cannot read the partition table");
      return std::nullopt;
    }
    auto isLittlefs = [](const PT::Entry* entry) {
      return entry != nullptr && entry->type == PT::kTypeData && entry->subtype == PT::kSubtypeDataSpiffs;
    };
    return Pending {
      .cfg = tables->parsed.Find("cfg") == nullptr && isLittlefs(tables->parsed.Find("config")),
      .www = tables->parsed.Find("www") == nullptr && isLittlefs(tables->parsed.Find("static0")),
    };
  }

  // An image staged for a www partition the hub already has: it may not have been written over it yet
  bool stagedForWww()
  {
    const esp_partition_t* www = Www::FindPartition();
    return www != nullptr && Www::HasStagedImage(www->size);
  }

  // A copy of the serial-supplied source, so a failed attempt (a busy hub, a download that did not go through)
  // retries from it instead of falling back to the release lookup
  std::optional<WwwSource> requestedWww()
  {
    ScopedLock lock(&s_requestMutex);
    return s_requestedWww;
  }

  // The running release's www image, for a build that has one published. Fetched whatever the OTA settings say: they
  // decide which firmware runs, and this is the portal of the one that already does.
  //
  // Only a 2.x-numbered release has one. The bridge is 2.x-numbered: 1.x hubs install it from the legacy CDN, which
  // always carries the littlefs image, and it finds its own www image on the repository server.
  std::optional<WwwSource> releaseWww(HTTP::Client& client)
  {
    const SemVer& version = Constants::FirmwareVersion();
    if (version.major < 2) {
      if (!s_saidNoRelease) {
        OS_LOGW(TAG, "No www image is published for firmware %s; waiting for `migrate www <url> <sha256>` over serial", Constants::FW_VERSION);
        s_saidNoRelease = true;
      }
      return std::nullopt;
    }
    auto release = OtaUpdateManager::TryGetFirmwareRelease(client, version);
    if (!release) {
      OS_LOGW(TAG, "The release for firmware %s is not available; retrying later", Constants::FW_VERSION);
      return std::nullopt;
    }
    WwwSource source;
    source.url = std::move(release->filesystemBinaryUrl);
    memcpy(source.sha256, release->filesystemBinaryHash, sizeof(source.sha256));
    return source;
  }

  // Every step holds the OTA flash-write lock from before its first flash write to the restart, and gives it back on
  // every return (every return of a table step is a failure: success ends in esp_restart).
  struct FlashWriteLock {
    bool held = OtaUpdateManager::TryLockFlashWrites();
    ~FlashWriteLock()
    {
      if (held) OtaUpdateManager::UnlockFlashWrites();
    }
  };

  // The portal stays closed for as long as this lives. A close that timed out still leaves the portal force-closed, so
  // it is released either way.
  struct ClosedPortal {
    bool closed = CaptivePortal::ForceClose(5000);
    ~ClosedPortal() { CaptivePortal::ReleaseForceClose(); }
  };

  // How long `step` has to wait before it may write the partition table: 0 for now, portMAX_DELAY when its tries are
  // used up and only a request (`forced`) or another firmware can start one.
  TickType_t tableWait(Attempts::Step step, bool forced)
  {
    const auto made = Attempts::Made(step, Constants::FW_VERSION);
    if (!made) {
      OS_LOGE(TAG, "Cannot read how often the partition table was tried; not touching it");
      return kRetryDelay;
    }
    if (forced) {
      return 0;
    }
    const auto uptime = Attempts::UptimeBeforeNext(*made);
    if (!uptime) {
      OS_LOGE(TAG, "The partition table did not take in %u tries; giving up until `migrate now` or a firmware update", static_cast<unsigned>(*made));
      return portMAX_DELAY;
    }
    const int64_t left = *uptime - OpenShock::millis();
    return left > 0 ? pdMS_TO_TICKS(static_cast<uint32_t>(left)) : 0;
  }

  // The last say before the table write. A migration restarts the hub, so none starts while the E-Stop is active; one
  // pressed after this is stored before that restart (EStopManager::WaitUntilRestartSafe). Counts the try here, so one
  // that ends in a restart or a power cut counts too.
  bool startTableWrite(Attempts::Step step)
  {
    if (EStopManager::IsEStopped()) {
      OS_LOGW(TAG, "The E-Stop is active; not touching the partition table");
      return false;
    }
    const auto made = Attempts::Made(step, Constants::FW_VERSION);
    if (!made || !Attempts::Record(step, static_cast<uint8_t>(std::min<unsigned>(*made + 1u, UINT8_MAX)), Constants::FW_VERSION)) {
      OS_LOGE(TAG, "Cannot count this try at the partition table; not touching it");
      return false;
    }
    return true;
  }

  // Returns only when nothing was migrated (the step restarts the hub when it was)
  void migrateCfg()
  {
    FlashWriteLock lock;
    if (!lock.held) {
      OS_LOGI(TAG, "An update is being installed; migrating the config partition later");
      return;
    }
    // Counted only once nothing but the table write is left. A count stands whatever comes of it: the table may have
    // been erased and put back.
    if (Config::MigrateToCfgPartition([] { return startTableWrite(Attempts::Step::Config); }, EStopManager::WaitUntilRestartSafe) != Config::MigrationResult::NotNeeded) {
      OS_LOGE(TAG, "The config partition was not migrated; the config stays in the shared nvs");
    }
  }

  void logWwwResult(Www::MigrationResult result)
  {
    switch (result) {
      case Www::MigrationResult::NotNeeded:
      case Www::MigrationResult::NothingStaged:
        break;
      case Www::MigrationResult::Refused:
        OS_LOGE(TAG, "The www partition migration was refused; the portal keeps serving from static0");
        break;
      case Www::MigrationResult::Failed:
        OS_LOGE(TAG, "The www partition did not migrate; the portal keeps serving from static0. Retrying later");
        break;
    }
  }

  // Finishes from an image already on flash, which needs no network. False when there is none and one has to be
  // downloaded.
  bool resumeWww()
  {
    if (requestedWww()) {
      return false;  // someone asked for another image than the one that may be staged
    }
    FlashWriteLock lock;
    if (!lock.held) {
      OS_LOGI(TAG, "An update is being installed; migrating the www partition later");
      return true;
    }
    const auto result = Www::ResumeMigration([] { return startTableWrite(Attempts::Step::Www); }, EStopManager::WaitUntilRestartSafe);
    logWwwResult(result);
    return result != Www::MigrationResult::NothingStaged;
  }

  void migrateWww()
  {
    HTTP::Client client;
    auto source = requestedWww();
    if (!source) {
      source = releaseWww(client);
    }
    if (!source) {
      return;
    }

    FlashWriteLock lock;
    if (!lock.held) {
      OS_LOGI(TAG, "An update is being installed; migrating the www partition later");
      return;
    }
    ClosedPortal portal;  // Frees its memory for the TLS download, and leaves static0 unused for the table write
    if (!portal.closed) {
      OS_LOGE(TAG, "Failed to close the captive portal; migrating the www partition later");
      return;
    }
    OS_LOGI(TAG, "Migrating the www partition from %s", source->url.c_str());
    logWwwResult(Www::MigrateToWwwPartition(client, source->url, source->sha256, Constants::FW_VERSION, [] { return startTableWrite(Attempts::Step::Www); }, EStopManager::WaitUntilRestartSafe));
  }

  // The last step, on the new table: the www partition still holds the 1.x littlefs (or half an image, after a power
  // cut) and the staged image goes over it. False when it has to be tried again.
  bool restoreWww()
  {
    const esp_partition_t* www = Www::FindPartition();
    if (www == nullptr || Www::VerifyPartition(www)) {
      return true;  // Nothing to write, so no reason to close the portal
    }
    FlashWriteLock lock;
    if (!lock.held) {
      return false;  // The install finishes this itself before it needs the slot the image is staged in
    }
    ClosedPortal portal;
    if (!portal.closed) {
      OS_LOGE(TAG, "Failed to close the captive portal; writing the www image later");
      return false;
    }
    switch (Www::RestoreFromStaging()) {
      case Www::RestoreResult::NotNeeded:
        return true;
      case Www::RestoreResult::NothingStaged:
        OS_LOGE(TAG, "The www partition holds no valid image and none is staged; the update task downloads one");
        return true;
      case Www::RestoreResult::Restored:
        OS_LOGI(TAG, "The portal now serves from the www partition");
        return true;
      case Www::RestoreResult::Failed:
        OS_LOGE(TAG, "Failed to write the staged www image; retrying later");
        return false;
    }
    return false;
  }

  void migrationTask(void*)
  {
    while (true) {
      auto pending = readPending();
      if (pending && (pending->cfg || pending->www) && EStopManager::IsEStopped()) {
        TaskUtils::WaitForNotify(kEStopPoll);  // Both steps end in a restart. A request stays set until then.
        continue;
      }
      TickType_t wait   = kRetryDelay;
      const bool forced = s_requested.exchange(false);
      if (!pending) {
        // Unreadable: nothing can be decided; look again soon, a failed read is likely transient
        wait = kReadRetryDelay;
      } else if (pending->cfg && !forced && Constants::FirmwareVersion().major < 2) {
        // No www image is published for this firmware, so it could not finish what the config step starts, and that
        // step rules out going back to 1.x
        OS_LOGW(TAG, "Firmware %s does not migrate the storage by itself; waiting for `migrate now` over serial", Constants::FW_VERSION);
        wait = portMAX_DELAY;
      } else if (pending->cfg) {
        const TickType_t due = tableWait(Attempts::Step::Config, forced);
        if (due == 0) {
          migrateCfg();
        } else {
          wait = due;
        }
      } else if (pending->www) {
        const TickType_t due = tableWait(Attempts::Step::Www, forced);
        if (due != 0) {
          wait = due;
        } else if (!resumeWww()) {
          if (!WiFiManager::IsConnected()) {
            TaskUtils::WaitForNotify(kWifiPoll);
            // A request still stands until the step it asked for could run
            if (forced) s_requested = true;
            continue;
          }
          migrateWww();
        }
      } else if (restoreWww()) {
        Attempts::Clear();
        OS_LOGI(TAG, "The storage migration is complete");
        break;
      } else {
        wait = kReadRetryDelay;
      }
      // Each table step restarts the hub on success; being here means it did not happen this round
      TaskUtils::WaitForNotify(wait);
    }
    s_task = nullptr;
    vTaskDelete(nullptr);
  }
}  // namespace

bool Migration::Start()
{
  auto pending = readPending();
  if (pending && !pending->cfg && !pending->www && !stagedForWww()) {
    OS_LOGD(TAG, "The partition table is the 2.x layout; nothing to migrate");
    return true;
  }
  if (!pending) {
    OS_LOGW(TAG, "Whether a storage migration is pending is not known yet");
  } else if (pending->cfg || pending->www) {
    OS_LOGI(TAG, "This hub still has the 1.x %s%s%s partition; the storage migration is pending", pending->cfg ? "config" : "", pending->cfg && pending->www ? " and " : "", pending->www ? "static0" : "");
  }
  // The stack is the OTA task's: the www step makes the same TLS downloads
  if (TaskUtils::TaskCreateExpensive(migrationTask, "StorageMigration", 16'384, nullptr, 1, &s_task) != pdPASS) {
    OS_LOGE(TAG, "Failed to create the migration task");
    return false;
  }
  return true;
}

bool Migration::IsPending()
{
  return s_task != nullptr;
}

bool Migration::RequestWww(std::string url, const uint8_t (&sha256)[32])
{
  if (s_task == nullptr) {
    return false;
  }
  {
    ScopedLock lock(&s_requestMutex);
    s_requestedWww.emplace();
    s_requestedWww->url = std::move(url);
    memcpy(s_requestedWww->sha256, sha256, sizeof(s_requestedWww->sha256));
  }
  return RequestNow();
}

bool Migration::RequestNow()
{
  TaskHandle_t task = s_task;
  if (task == nullptr) {
    return false;
  }
  s_requested = true;
  TaskUtils::Notify(task);
  return true;
}
