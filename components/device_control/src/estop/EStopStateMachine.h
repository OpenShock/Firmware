#pragma once

#include "estop/EStopState.h"

#include <sdkconfig.h>

#include <cstdint>

namespace OpenShock {
  /// @brief The EStop debounce + hold-to-clear state machine, free of FreeRTOS/GPIO so it can be host tested.
  ///        EStopManager's task feeds it one GPIO sample per tick (or a software trigger) and mirrors activatedAt() into
  ///        the atomic that IsEStopped() reads. activatedAt() is non-zero in every state except Idle.
  ///
  ///        Momentary mode (latching == false), for a momentary push button:
  ///          Idle -> press -> Active -> press and hold for kHoldToClearTime -> AwaitingRelease -> release -> Idle
  ///
  ///        Latching mode (latching == true), for a switch that mechanically stays engaged (e.g. twist-to-release mushroom button):
  ///          Idle -> engage -> Active -> disengage -> Idle
  ///          A software triggered (or restored) E-Stop is cleared by cycling the switch: engage, then disengage. Only a
  ///          full debounce of engaged samples taken after the trigger counts as engaging, so noise can't clear it.
  class EStopStateMachine {
  public:
    static constexpr int64_t kHoldToClearTime = 5000;
    // The poll interval is a build setting; the debounce time is not, so the sample count follows from it
    static constexpr uint32_t kDebounceTimeMs = 65;
    static constexpr uint32_t kCheckCount     = (kDebounceTimeMs + CONFIG_OPENSHOCK_ESTOP_POLL_INTERVAL_MS - 1) / CONFIG_OPENSHOCK_ESTOP_POLL_INTERVAL_MS;  // 13 at 5 ms
    static_assert(kCheckCount >= 1 && kCheckCount <= 16, "the debounce history holds 16 samples");
    static constexpr uint16_t kCheckMask = 0xFFFF >> ((sizeof(uint16_t) * 8) - kCheckCount);                                                                // Mask to check only last kCheckCount bits within history

    // Momentary mode: grace period after deactivation (prevents immediate re-trigger on release bounce/EMI). Latching
    // mode has none: a switch pushed back in must work at once, and a bounce there clears itself on release.
    static constexpr int64_t kRearmGraceTime = 250;  // tune as needed

    explicit EStopStateMachine(bool latching = false) noexcept
      : m_latching(latching)
    {
    }

    bool latching() const noexcept { return m_latching; }
    EStopState state() const noexcept { return m_state; }
    int64_t activatedAt() const noexcept { return m_activatedAt; }

    /// @brief Software trigger: forcibly set the E-Stop active. Keeps the original activation time if already active.
    void Trigger(int64_t now) noexcept
    {
      if (m_activatedAt == 0) {
        m_activatedAt = now;
      }

      m_state         = EStopState::Active;
      m_rearmBlocked  = false;
      m_switchEngaged = false;
      m_engagedCount  = 0;

      // Do not modify history/lastBtnState here; rely on physical button state
      // on subsequent samples.
    }

    /// @brief Feed one sample of the EStop input. The input is pulled up, so level 0 means pressed.
    void Sample(int level, int64_t now) noexcept
    {
      m_history = static_cast<uint16_t>((m_history << 1) | level);

      // Debounce:
      // If all recent bits are 1 -> fully released.
      // If any bit is 0 -> pressed (or bouncing toward pressed).
      bool btnState    = (m_history & kCheckMask) != kCheckMask;  // true == pressed
      bool pressedEdge = (btnState && !m_lastBtnState);
      m_lastBtnState   = btnState;

      if (level != 0) {
        m_engagedCount = 0;
      } else if (m_engagedCount < kCheckCount) {
        ++m_engagedCount;
      }

      switch (m_state) {
        case EStopState::Idle:
          // Rearm grace: after clearing, ignore presses for a short window.
          // After the window ends, any press activates again (fail-safe: no released state is required first).
          if (m_rearmBlocked) {
            if (now < m_rearmAt) {
              // Still in grace window: ignore any press. Track input to avoid phantom edges later.
              break;
            }

            // Grace window ended: re-armed.
            m_rearmBlocked = false;
          }

          if (btnState) {
            m_state         = EStopState::Active;
            m_activatedAt   = now;
            m_switchEngaged = true;
          }
          break;

        case EStopState::Active:
          if (m_latching) {
            if (m_engagedCount >= kCheckCount) {
              m_switchEngaged = true;
            } else if (!btnState && m_switchEngaged) {  // switch disengaged -> clear E-Stop
              clear(now);
            }
            break;
          }

          // Once active, if the input gets pressed, start hold-to-clear timing.
          if (pressedEdge) {
            m_state         = EStopState::ActiveClearing;
            m_deactivatesAt = now + kHoldToClearTime;
          }
          break;

        case EStopState::ActiveClearing:
          if (!btnState) {  // released before hold time -> go back to Active
            m_state = EStopState::Active;
          } else if (now >= m_deactivatesAt) {
            // Hold complete -> now wait for release edge to fully clear
            m_state = EStopState::AwaitingRelease;
          }
          break;

        case EStopState::AwaitingRelease:
          if (!btnState) {  // fully released -> clear E-Stop
            clear(now);
          }
          break;
      }
    }

  private:
    void clear(int64_t now) noexcept
    {
      m_state       = EStopState::Idle;
      m_activatedAt = 0;

      // Start grace period to prevent immediate re-trigger.
      m_rearmBlocked = !m_latching;
      m_rearmAt      = now + kRearmGraceTime;
    }

    bool m_latching;

    EStopState m_state    = EStopState::Idle;
    int64_t m_activatedAt = 0;    // When == 0, EStop not active. When != 0, EStop is active.

    uint16_t m_history = 0xFFFF;  // Bit history of samples, 0 is pressed

    int64_t m_deactivatesAt = 0;

    // Rearm grace state
    int64_t m_rearmAt   = 0;
    bool m_rearmBlocked = false;

    // Debounced button state: true == pressed, false == released
    bool m_lastBtnState = false;

    // Latching mode: whether the switch has been seen engaged since the E-Stop became active (or was last triggered)
    bool m_switchEngaged = false;
    // Pressed samples in a row since the last trigger, capped at kCheckCount
    uint32_t m_engagedCount = 0;
  };
}  // namespace OpenShock
