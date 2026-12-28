#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <optional>

// The decisions of the captive portal's manager task, with no portal, task or clock of their own: Manager.cpp samples
// the hub's state, passes the time in and carries out what comes back. Times are esp_timer microseconds.

namespace OpenShock::CaptivePortal {
  enum class PortalAction : uint8_t {
    None,
    Open,
    CloseSetupDone,  // Setup finished or the portal was disabled
    CloseIdle,       // No client for the auto-close delay
  };

  struct PortalInputs {
    int64_t now;
    bool connected;   // To the gateway
    bool rfReady;     // CommandHandler::Ok(): there is a working RF transmitter
    bool configured;  // Network credentials and an account
    bool running;
    bool hasClients;
    bool canStart;  // No earlier instance still holds the ports
  };

  struct PortalPolicy {
    bool alwaysEnabled      = false;
    bool closeWhenOnline    = false;  // Setup finished or the backend disabled the portal: close it once online
    int64_t startupGraceEnd = 0;      // Until when a configured hub waits for the gateway before opening; 0 = no grace
    int64_t autoCloseAt     = 0;      // When an idle portal closes; 0 = not armed

    /// @brief One step. Opening and both ways of closing share one condition, so what one tick closes the next can't
    ///        open again.
    PortalAction Tick(const PortalInputs& in, int64_t autoCloseDelay)
    {
      // Connecting can't help with these two, so they don't wait for it
      const bool needsPortalNow = alwaysEnabled || !in.rfReady;
      const bool needsPortal    = needsPortalNow || !in.configured;

      if (startupGraceEnd != 0) {
        if (!needsPortalNow && !in.running && !in.connected && in.now < startupGraceEnd) {
          return PortalAction::None;
        }
        startupGraceEnd = 0;
      }

      if (needsPortal || !in.connected || !in.running) {
        autoCloseAt = 0;
      }

      if (needsPortal) {
        return !in.running && in.canStart ? PortalAction::Open : PortalAction::None;
      }
      if (!in.connected) {
        return PortalAction::None;
      }

      if (closeWhenOnline) {
        closeWhenOnline = false;
        return in.running ? PortalAction::CloseSetupDone : PortalAction::None;
      }
      if (!in.running || in.hasClients) {
        autoCloseAt = 0;
        return PortalAction::None;
      }
      if (autoCloseAt == 0) {
        autoCloseAt = in.now + autoCloseDelay;
        return PortalAction::None;
      }
      if (in.now < autoCloseAt) {
        return PortalAction::None;
      }
      autoCloseAt = 0;
      return PortalAction::CloseIdle;
    }
  };

  /// @brief Force-close requests from other tasks to the manager task. Only the latest request counts, whatever order
  ///        the manager gets around to them in: the task notification that comes with one is just a wake-up.
  class ForceCloseGate {
  public:
    struct Request {
      uint32_t ticket;
      bool closed;
    };

    /// @brief Asks for the portal to be closed and stay so. Wait for acknowledged() on the returned ticket.
    uint32_t requestClose() { return request(true); }
    void release() { request(false); }

    [[nodiscard]] Request current() const
    {
      uint32_t value = m_request.load();
      return {.ticket = value >> 1, .closed = (value & 1) != 0};
    }

    /// @brief Manager task: the portal is fully down, as `ticket` asked.
    void acknowledge(uint32_t ticket) { m_acknowledged.store(ticket); }
    /// @brief Whether the portal was fully down at some point since `ticket` was handed out.
    [[nodiscard]] bool acknowledged(uint32_t ticket) const
    {
      // Tickets are 31 bits; shifted up, the difference has the sign of the wrapped order
      return static_cast<int32_t>((m_acknowledged.load() - ticket) << 1) >= 0;
    }

  private:
    uint32_t request(bool closed)
    {
      uint32_t current = m_request.load();
      uint32_t next;
      do {
        next = (((current >> 1) + 1) << 1) | (closed ? 1 : 0);
      } while (!m_request.compare_exchange_weak(current, next));
      return next >> 1;
    }

    std::atomic<uint32_t> m_request {0};  // The ticket, then whether it asks for closed in the low bit
    std::atomic<uint32_t> m_acknowledged {0};
  };

  /// @brief When to save a setting that may fail to save: at once, then again with growing delays until it works.
  class SaveRetry {
  public:
    static constexpr int64_t kMinDelay = 5'000'000;
    static constexpr int64_t kMaxDelay = 300'000'000;

    void request(int64_t now)
    {
      m_dueAt = now;
      m_delay = kMinDelay;
    }
    [[nodiscard]] bool due(int64_t now) const { return m_dueAt.has_value() && now >= *m_dueAt; }
    void finished(bool saved, int64_t now)
    {
      if (saved) {
        m_dueAt.reset();
        return;
      }
      m_dueAt = now + m_delay;
      m_delay = std::min(m_delay * 2, kMaxDelay);
    }

  private:
    std::optional<int64_t> m_dueAt;
    int64_t m_delay = kMinDelay;
  };
}  // namespace OpenShock::CaptivePortal
