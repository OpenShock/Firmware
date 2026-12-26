#pragma once

#include <cstdint>

namespace OpenShock::CaptivePortal {
  /// @brief When the portal opens and closes: the manager's state machine without the portal itself, so it can be
  ///        tested. Times are in microseconds. Owned by the manager task.
  class PortalPolicy {
  public:
    struct Inputs {
      bool alwaysEnabled;  // the setting that keeps the portal open
      bool rfOk;           // the RF transmitter works; without one the hub needs its pin set through the portal
      bool configured;     // has WiFi credentials and is linked
      bool connected;      // to the gateway
      bool running;        // the portal is open
      bool canOpen;        // nothing left of an earlier portal is in the way of a new one
      bool hasClients;     // websocket clients
      int64_t now;
    };

    enum class Action {
      None,
      Open,
      CloseDone,  // setup finished, or the backend disabled the portal
      CloseIdle,  // online, and nobody has been connected for a while
    };

    explicit PortalPolicy(int64_t autoCloseDelay)
      : m_autoCloseDelay(autoCloseDelay)
    {
    }

    /// @brief Until `end`, wait for the gateway connection before opening the portal (a configured hub that just booted).
    void startGrace(int64_t end) { m_graceEnd = end; }
    /// @brief Close the portal as soon as the hub is online and nothing needs it any more.
    void closeWhenOnline(bool close) { m_closeWhenOnline = close; }
    /// @brief The portal was closed for another reason than tick() asking for it.
    void closed() { m_autoCloseAt = 0; }

    [[nodiscard]] Action tick(const Inputs& in)
    {
      // The one condition for being open. Both closes have to respect it too, or the next tick opens the portal again.
      const bool needsPortal = in.alwaysEnabled || !in.rfOk || !in.configured;

      if (m_graceEnd != 0) {
        // Waiting is for a hub that will probably not need the portal; one that needs it either way opens it now
        const bool needsItAnyway = in.alwaysEnabled || !in.rfOk;
        if (!needsItAnyway && !in.connected && in.now < m_graceEnd) {
          return Action::None;
        }
        m_graceEnd = 0;
      }

      if (in.connected && !needsPortal) {
        if (m_closeWhenOnline) {
          m_closeWhenOnline = false;
          m_autoCloseAt     = 0;
          return in.running ? Action::CloseDone : Action::None;
        }
        if (in.running && !in.hasClients) {
          if (m_autoCloseAt == 0) {
            m_autoCloseAt = in.now + m_autoCloseDelay;
          } else if (in.now >= m_autoCloseAt) {
            m_autoCloseAt = 0;
            return Action::CloseIdle;
          }
          return Action::None;
        }
      }
      m_autoCloseAt = 0;

      return !in.running && in.canOpen && needsPortal ? Action::Open : Action::None;
    }

  private:
    int64_t m_autoCloseDelay;
    int64_t m_graceEnd     = 0;  // 0 = no grace period
    int64_t m_autoCloseAt  = 0;  // 0 = not armed
    bool m_closeWhenOnline = false;
  };

  /// @brief Whether the portal has to stay closed, and who has been told that it is. Requests are numbered: an
  ///        acknowledgement covers the requests up to the one it names, so one meant for an earlier request that timed
  ///        out, or a release that came before a new request, can't be taken for an answer to it. Not thread-safe.
  class ForceCloseState {
  public:
    /// @brief Requires the portal to be closed. Returns the request's number, for isAcknowledged().
    uint32_t request()
    {
      m_active = true;
      return ++m_requested;
    }
    /// @brief Ends the requests made so far.
    void release() { m_active = false; }

    struct Snapshot {
      bool active;
      uint32_t request;
    };
    [[nodiscard]] Snapshot get() const { return {m_active, m_requested}; }

    /// @brief The portal has been seen fully closed while `request` was the latest one.
    void acknowledge(uint32_t request) { m_acknowledged = request; }
    [[nodiscard]] bool isAcknowledged(uint32_t request) const { return static_cast<int32_t>(m_acknowledged - request) >= 0; }

  private:
    bool m_active           = false;
    uint32_t m_requested    = 0;
    uint32_t m_acknowledged = 0;
  };
}  // namespace OpenShock::CaptivePortal
