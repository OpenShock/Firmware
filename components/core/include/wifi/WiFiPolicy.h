#pragma once

// The decisions WiFiManager makes about which network to join and when, as plain functions of their inputs so they
// can be tested on the host (components/core/host_test).

#include <esp_wifi_types.h>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace OpenShock::WiFiPolicy {
  /// @brief What AuthStrength() gives the enterprise modes, above every passphrase mode.
  inline constexpr int kEnterpriseStrength = 7;

  /// @brief How strong the best security `mode` offers is; higher is stronger. A mixed mode counts as the stronger of
  ///        the two, the same order esp_wifi applies to its auth mode threshold (wifi_auth_mode_t is not in order:
  ///        WPA/WPA2 mixed is numerically above WPA2 alone). Unknown modes rank with open networks.
  [[nodiscard]] int AuthStrength(wifi_auth_mode_t mode);

  /// @brief Whether an access point may be joined with credentials saved for a network of mode `expected`: not when it
  ///        offers less than that (evil twin protection). WIFI_AUTH_MAX and other modes that say nothing accept all.
  [[nodiscard]] bool IsAuthModeAcceptable(wifi_auth_mode_t offered, wifi_auth_mode_t expected);

  /// @brief The hold-off after `attempts` attempts in a row: 2 s, 4 s, 8 s, ... up to `maxMs`.
  [[nodiscard]] int64_t ConnectBackoffMs(uint16_t attempts, int64_t maxMs);

  /// @brief Schedules directed connects to saved networks that no scan entry names, which is how hidden networks look.
  ///        Each is an all-channel probe that takes the radio off the portal AP's channel, so attempts are spaced
  ///        apart overall and backed off per network. Not thread-safe.
  class HiddenConnectSchedule {
  public:
    static constexpr int64_t kMinSpacingMs = 10'000;

    explicit HiddenConnectSchedule(int64_t maxBackoffMs)
      : m_maxBackoffMs(maxBackoffMs)
    {
    }

    /// @brief The credential to try now, recorded as attempted, or nullopt if none is due. The least tried goes first.
    [[nodiscard]] std::optional<uint8_t> next(std::span<const uint8_t> credentialIds, int64_t nowMs);
    /// @brief Forgets the attempts for a credential: it connected, or was saved anew.
    void reset(uint8_t credentialId);

  private:
    struct Entry {
      uint8_t credentialId;
      uint16_t attempts;
      int64_t lastAttemptMs;
    };

    int64_t m_maxBackoffMs;
    std::optional<int64_t> m_lastAttemptMs;
    std::vector<Entry> m_entries;
  };
}  // namespace OpenShock::WiFiPolicy
