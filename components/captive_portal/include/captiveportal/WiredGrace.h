#pragma once

#include <cstdint>

namespace OpenShock::CaptivePortal {
  /// @brief Whether a hub without saved WiFi networks can count on Ethernet, so its setup portal stays closed.
  ///
  /// Ethernet has no saved setting to go by, and its IP comes seconds after boot and goes with any cable or DHCP outage.
  /// So a hub whose Ethernet runs counts as wired until it has been without an IP for the grace period, from boot or from
  /// the start of an outage. After that it needs the portal: there may be no cable at all.
  class WiredGrace {
  public:
    /// @brief Call often: an outage starts with the first call that sees it. Times are in microseconds.
    /// @param started Ethernet hardware is present and running
    constexpr bool update(bool started, bool hasIp, int64_t now, int64_t gracePeriod)
    {
      if (!started) {
        return false;
      }
      if (hasIp) {
        m_down = false;
        return true;
      }
      if (!m_down) {
        m_down      = true;
        m_downSince = now;
      }
      return now - m_downSince < gracePeriod;
    }

  private:
    bool m_down         = false;
    int64_t m_downSince = 0;
  };
}  // namespace OpenShock::CaptivePortal
