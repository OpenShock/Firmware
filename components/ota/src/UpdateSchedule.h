#pragma once

// When the update task looks for an update, and when it tries again. Pure (time is passed in), so the host tests cover
// it. Not thread-safe: owned by the update task.

#include "util/Backoff.h"

#include <cstdint>
#include <optional>

namespace OpenShock::OtaUpdateManager {
  class UpdateSchedule {
  public:
    enum class Trigger : uint8_t {
      None,
      Startup,
      Periodic,
      UserCheck,  // the user asked to check the channel
      Directed,   // the backend asked for a specific version
    };

    enum class Outcome : uint8_t {
      Done,           // a definite answer: nothing to install, or something that trying again won't change
      LookupFailed,   // could not find out what to install
      InstallFailed,  // a download or a write failed
    };

    struct Settings {
      bool enabled;
      bool paused;
      bool checkOnStartup;
      bool checkPeriodically;
      uint16_t intervalMinutes;
      bool allowDirected;
    };

    static constexpr int64_t kRetryInitialMs     = 60'000;
    static constexpr int64_t kRetryMaxMs         = 60 * 60'000;
    static constexpr int64_t kDirectedIntervalMs = 60'000;
    // Every attempt at an install downloads and writes the whole image again, and someone who asked for something is
    // not served by it happening hours later. Failed lookups of the automatic checks go on for as long as it takes.
    static constexpr uint8_t kMaxAttempts = 5;

    /// @brief Whether a trigger is automatic: it doesn't reinstall a version that failed before.
    [[nodiscard]] static constexpr bool IsAutomatic(Trigger trigger) { return trigger == Trigger::Startup || trigger == Trigger::Periodic; }

    void RequestDirected() { m_directedRequested = true; }
    void RequestCheck() { m_checkRequested = true; }

    /// @brief What to do now. Anything but None starts an attempt, which must be ended with Finish().
    [[nodiscard]] Trigger Next(int64_t now, const Settings& settings)
    {
      if (!settings.enabled || settings.paused) {
        // Dropped rather than kept for later: turning updates back on shouldn't act on a request made while they were off
        m_directedRequested = false;
        m_checkRequested    = false;
        clearRetry();
        return Trigger::None;
      }
      if (!settings.allowDirected) {
        m_directedRequested = false;
      }
      if ((m_retry == Trigger::Directed && !settings.allowDirected) || (m_retry == Trigger::Startup && !settings.checkOnStartup) || (m_retry == Trigger::Periodic && !settings.checkPeriodically)) {
        clearRetry();
      }

      // A request doesn't wait for an earlier failure's retry, and starts counting afresh
      if (m_directedRequested && (!m_lastAttempt || now - *m_lastAttempt >= kDirectedIntervalMs)) {
        m_directedRequested = false;
        clearRetry();
        return begin(Trigger::Directed, now);
      }
      if (m_checkRequested) {
        m_checkRequested = false;
        clearRetry();
        return begin(Trigger::UserCheck, now);
      }

      if (m_retry != Trigger::None) {
        return m_backoff.ready(now) ? begin(m_retry, now) : Trigger::None;
      }
      if (settings.checkOnStartup && !m_startupDone) {
        return begin(Trigger::Startup, now);
      }
      if (settings.checkPeriodically && now - m_lastCheck >= settings.intervalMinutes * int64_t {60'000}) {
        return begin(Trigger::Periodic, now);
      }
      return Trigger::None;
    }

    /// @brief Ends the attempt `trigger` started.
    /// @return Whether it will be tried again.
    bool Finish(Trigger trigger, Outcome outcome, int64_t now)
    {
      if (outcome != Outcome::Done) {
        if (outcome == Outcome::InstallFailed || !IsAutomatic(trigger)) {
          ++m_attempts;
        }
        if (m_attempts < kMaxAttempts) {
          m_retry = trigger;
          m_backoff.backOff(now);
          return true;
        }
      }

      clearRetry();
      if (trigger != Trigger::Directed) {
        m_startupDone = true;  // whoever asked, the channel was checked
        m_lastCheck   = now;
      }
      return false;
    }

  private:
    Trigger begin(Trigger trigger, int64_t now)
    {
      m_lastAttempt = now;
      return trigger;
    }

    void clearRetry()
    {
      m_retry    = Trigger::None;
      m_attempts = 0;
      m_backoff.reset();
    }

    bool m_directedRequested = false;
    bool m_checkRequested    = false;
    bool m_startupDone       = false;
    int64_t m_lastCheck      = 0;  // of the channel; the first periodic check comes one interval after boot
    std::optional<int64_t> m_lastAttempt;

    Trigger m_retry    = Trigger::None;
    uint8_t m_attempts = 0;  // counted towards kMaxAttempts
    Backoff m_backoff {kRetryInitialMs, kRetryMaxMs};
  };
}  // namespace OpenShock::OtaUpdateManager
