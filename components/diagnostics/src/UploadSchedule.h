#pragma once

#include <algorithm>
#include <cstdint>

namespace OpenShock::Diagnostics {
  /// @brief When the next upload may start. Every way an attempt can fail, including one that never got its task, goes
  ///        through Failed(), so nothing can retry without a growing wait. Not synchronized.
  class UploadSchedule {
  public:
    static constexpr int64_t kLogIntervalMs = 60 * 1000;  // Batch log lines: at most one log upload a minute
    static constexpr int64_t kMinRetryMs    = 60 * 1000;
    static constexpr int64_t kMaxRetryMs    = 60 * 60 * 1000;

    /// @brief Whether the wait after a failure is over. `forced` (the owner asked for an upload now) skips it.
    bool MayAttempt(int64_t nowMs, bool forced) const { return forced || nowMs >= m_retryAtMs; }
    bool MayUploadLogs(int64_t nowMs, bool forced) const { return forced || nowMs >= m_nextLogsMs; }

    void Succeeded(int64_t nowMs)
    {
      m_failures   = 0;
      m_retryAtMs  = 0;
      m_nextLogsMs = nowMs + kLogIntervalMs;
    }

    void Failed(int64_t nowMs)
    {
      m_retryAtMs = nowMs + std::min(kMaxRetryMs, kMinRetryMs << std::min<uint32_t>(m_failures, 6));
      m_failures++;
    }

  private:
    int64_t m_retryAtMs  = 0;
    int64_t m_nextLogsMs = 0;
    uint32_t m_failures  = 0;
  };
}  // namespace OpenShock::Diagnostics
