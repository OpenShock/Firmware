#pragma once

// The update task's decisions, apart from everything that carries them out, so the host tests can run them: when to
// check, which versions the hub may install on the storage layout it has, in which order an install happens, and what
// a boot says about the install before it.

#include "enums/OtaUpdateStep.h"
#include "SemVer.h"
#include "util/FunctionRef.h"

#include <cstdint>
#include <optional>

namespace OpenShock::OtaPolicy {
  /// @brief Retries something that failed, after 1, 2, 4... minutes, a bounded number of times.
  class Retry {
  public:
    static constexpr int kMaxRetries       = 6;
    static constexpr int64_t kFirstDelayMs = 60'000;

    /// @brief Makes it due now, with a fresh budget.
    void arm(int64_t now)
    {
      m_failures = 0;
      m_at       = now;
    }
    void failed(int64_t now)
    {
      m_at.reset();
      if (m_failures < kMaxRetries) {
        m_at = now + (kFirstDelayMs << m_failures);
        ++m_failures;
      }
    }
    void settled()
    {
      m_failures = 0;
      m_at.reset();
    }
    [[nodiscard]] bool due(int64_t now) const { return m_at && now >= *m_at; }

  private:
    int m_failures = 0;
    std::optional<int64_t> m_at;
  };

  /// @brief When the update task checks for an update. A check counts as done only once it had an answer; one that did
  ///        not (no metadata, a failed download) is retried, so the one check at startup is not lost to a bad moment.
  class CheckSchedule {
  public:
    struct Settings {
      bool onStartup;
      bool periodically;
      uint16_t intervalMinutes;
    };

    /// @param requested The backend directed the hub to a version. @param asked The user asked for a check.
    [[nodiscard]] bool due(int64_t now, const Settings& settings, bool requested, bool asked) const
    {
      const bool first      = !m_last.has_value();
      const int64_t minutes = (now - m_last.value_or(0)) / 60'000;  // `now` is uptime
      return asked || m_retry.due(now) || (settings.onStartup && first) || (settings.periodically && minutes >= settings.intervalMinutes) || (requested && (first || minutes >= 1));
    }
    void started(int64_t now) { m_last = now; }
    void finished(int64_t now, bool answered)
    {
      if (answered) {
        m_retry.settled();
      } else {
        m_retry.failed(now);
      }
    }
    /// @brief Updates were turned off: a retry must not outlive that.
    void cancelRetry() { m_retry.settled(); }

  private:
    std::optional<int64_t> m_last;
    Retry m_retry;
  };

  /// @brief What the hub's flash looks like, as far as it decides what may be installed.
  struct StorageLayout {
    bool hasCfg;          // the partition table has the 2.x `cfg`: the 1.x config partition is gone
    bool hasWww;          // the partition table has the 2.x `www`: littlefs `static0` is gone
    bool configMigrated;  // Config::IsMigrationComplete(): the config is verified in `cfg`
  };

  enum class InstallVerdict : uint8_t {
    Allowed,
    StorageNotMigrated,  // 2.x onto a hub that has not finished moving its storage
    LayoutTooNew,        // 1.x onto a hub that has started to
  };

  /// @brief Whether the hub may install `version` from the repository server.
  ///
  /// This firmware is the bridge between the layouts, and the only one that knows both. 2.x releases there carry the
  /// www image and read the config from `cfg` alone, so they need both steps done. 1.x panics at boot without its
  /// `config` partition, so it is only possible before the first step.
  [[nodiscard]] constexpr InstallVerdict CheckInstall(uint16_t versionMajor, const StorageLayout& layout)
  {
    if (versionMajor < 2) {
      return layout.hasCfg || layout.hasWww ? InstallVerdict::LayoutTooNew : InstallVerdict::Allowed;
    }
    return layout.hasCfg && layout.hasWww && layout.configMigrated ? InstallVerdict::Allowed : InstallVerdict::StorageNotMigrated;
  }

  enum class InstallResult : uint8_t {
    Installed,
    AppFailed,
    PortalFailed,
    RecordFailed,
    SelectFailed,
  };

  struct InstallSteps {
    Util::FunctionRef<bool()> flashApp;     // into the inactive slot, verified
    Util::FunctionRef<bool()> flashPortal;  // over the only copy
    Util::FunctionRef<bool()> record;       // that the next boot is the new firmware's
    Util::FunctionRef<bool()> selectSlot;   // the new app boots from here on
    Util::FunctionRef<void()> undoRecord;
  };

  /// @brief Runs an install. The app goes first, since only the inactive slot is lost when it fails; the portal is not
  ///        touched before the app is known good; and the new app is not selected before that is recorded, so a failed
  ///        settings write never leaves it selected for the next restart.
  [[nodiscard]] inline InstallResult RunInstall(const InstallSteps& steps)
  {
    if (!steps.flashApp()) {
      return InstallResult::AppFailed;
    }
    if (!steps.flashPortal()) {
      return InstallResult::PortalFailed;
    }
    if (!steps.record()) {
      steps.undoRecord();
      return InstallResult::RecordFailed;
    }
    if (!steps.selectSlot()) {
      steps.undoRecord();
      return InstallResult::SelectFailed;
    }
    return InstallResult::Installed;
  }

  /// @brief Whether the running image still has to pass its first-boot checks.
  ///
  /// A bootloader without rollback support leaves a new image at NEW instead of PENDING_VERIFY, on every boot until it
  /// is marked valid. The recorded step then tells an image that was never checked, or was cut short while it was, from
  /// one that failed the checks and has nothing to roll back to (None): checking that again would restart forever.
  /// Without a config store there is no step to read, and an image that cannot use the config must not be kept.
  [[nodiscard]] constexpr bool NeedsValidation(bool isPendingVerify, bool isNew, OtaUpdateStep recordedStep, bool hasConfigStore)
  {
    return isPendingVerify || (isNew && (!hasConfigStore || recordedStep == OtaUpdateStep::Updated || recordedStep == OtaUpdateStep::Validating));
  }

  struct BootEvidence {
    OtaUpdateStep step;      // as the previous boot left it
    bool targetRecorded;     // an install recorded the version it was about to select
    bool runningTarget;      // and that is the version running now
    bool otherSlotRejected;  // the other slot's image was rolled back (marked invalid or aborted)
    bool needsValidation;    // NeedsValidation(): this is the running image's first boot
  };
  struct BootVerdict {
    OtaUpdateStep step;  // what this boot is
    bool targetFailed;   // the recorded version did not survive its first boot
  };

  /// @brief Corrects the recorded update step with what is actually running. The step is written before the slot is
  ///        selected, so a power cut in between leaves the old firmware running with a step that says it is new.
  [[nodiscard]] constexpr BootVerdict ClassifyBoot(const BootEvidence& evidence)
  {
    if (evidence.needsValidation) {
      // Just installed, whatever is recorded: 1.x keeps no target, so after a downgrade to it and an update back the
      // 1.x version is still there. Validating is this same image, cut short during its checks.
      return {evidence.step == OtaUpdateStep::Validating ? OtaUpdateStep::Updated : evidence.step, false};
    }
    if (!evidence.targetRecorded || evidence.runningTarget) {
      return {evidence.step, false};
    }
    if (evidence.otherSlotRejected) {
      return {evidence.step == OtaUpdateStep::Updated ? OtaUpdateStep::RollingBack : evidence.step, true};
    }
    return {evidence.step == OtaUpdateStep::Updated ? OtaUpdateStep::None : evidence.step, false};
  }
}  // namespace OpenShock::OtaPolicy
