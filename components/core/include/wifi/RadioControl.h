#pragma once

#include <atomic>
#include <cstdint>

namespace OpenShock::WiFiManager {
  struct RadioStatus {
    bool enabled;  // Requested by the operator.
    bool running;  // Last successful driver operation.
    bool pending;  // Includes a reversal while a driver call is still in flight.
  };

  namespace Detail {
    // Only the WiFi task changes the driver. OTA and shutdown compete for the same Running
    // state, so neither can slip between the other's check and the start of its operation.
    class RadioControl {
      enum class Phase : uint8_t {
        Stopped,
        Starting,
        Running,
        Stopping,
        HeldOn,
        HeldOff
      };
      std::atomic<Phase> m_phase {Phase::Stopped};
      std::atomic<bool> m_enabled {true};

    public:
      bool request(bool enabled) { return m_enabled.exchange(enabled) != enabled; }
      bool enabled() const { return m_enabled.load(); }

      RadioStatus status() const
      {
        const bool wanted  = enabled();
        const Phase phase  = m_phase.load();
        const bool running = phase == Phase::Running || phase == Phase::Stopping || phase == Phase::HeldOn;
        return {wanted, running, wanted != running || phase == Phase::Starting || phase == Phase::Stopping};
      }

      // The portal advertises startup before this check. The WiFi task publishes Stopping
      // before checking for a portal. Keep both sides sequentially consistent.
      bool canStartPortal() const { return enabled() && m_phase.load() == Phase::Running; }

      bool tryHold()
      {
        // An install over another interface must also work with WiFi already off.
        const bool on  = enabled();
        Phase expected = on ? Phase::Running : Phase::Stopped;
        return m_phase.compare_exchange_strong(expected, on ? Phase::HeldOn : Phase::HeldOff);
      }

      void release() { confirm(m_phase.load() == Phase::HeldOn); }

      // WiFi task only. An unsuccessful operation restores the last confirmed state for retry.
      bool beginChange(bool start)
      {
        Phase expected = start ? Phase::Stopped : Phase::Running;
        if (!m_phase.compare_exchange_strong(expected, start ? Phase::Starting : Phase::Stopping)) {
          return false;
        }
        // A newer request may have completed before we published the transition.
        // Discard that stale snapshot instead of starting the radio after a confirmed off.
        if (enabled() != start) {
          confirm(!start);
          return false;
        }
        return true;
      }

      void confirm(bool running) { m_phase.store(running ? Phase::Running : Phase::Stopped); }
    };
  }  // namespace Detail
}  // namespace OpenShock::WiFiManager
