#include "wifi/WiFiPolicy.h"

#include <algorithm>

using namespace OpenShock;

int WiFiPolicy::AuthStrength(wifi_auth_mode_t mode)
{
  switch (mode) {
    case WIFI_AUTH_OPEN:
      return 0;
    case WIFI_AUTH_WEP:
      return 1;
    case WIFI_AUTH_WPA_PSK:
      return 2;
    case WIFI_AUTH_OWE:
      return 3;
    case WIFI_AUTH_WPA2_PSK:
    case WIFI_AUTH_WPA_WPA2_PSK:
      return 4;
    case WIFI_AUTH_WAPI_PSK:
      return 5;
    case WIFI_AUTH_WPA3_PSK:
    case WIFI_AUTH_WPA2_WPA3_PSK:
    case WIFI_AUTH_DPP:
      return 6;
    case WIFI_AUTH_WPA_ENTERPRISE:
    case WIFI_AUTH_WPA2_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:
      return kEnterpriseStrength;
    default:
      return 0;
  }
}

bool WiFiPolicy::IsAuthModeAcceptable(wifi_auth_mode_t offered, wifi_auth_mode_t expected)
{
  return AuthStrength(offered) >= AuthStrength(expected);
}

int64_t WiFiPolicy::ConnectBackoffMs(uint16_t attempts, int64_t maxMs)
{
  return std::min<int64_t>(1000LL << std::min<uint16_t>(attempts, 20), maxMs);  // 1000 << 20 is past the largest cap
}

std::optional<uint8_t> WiFiPolicy::HiddenConnectSchedule::next(std::span<const uint8_t> credentialIds, int64_t nowMs)
{
  if (m_lastAttemptMs && nowMs - *m_lastAttemptMs < kMinSpacingMs) {
    return std::nullopt;
  }

  auto find = [this](uint8_t id) {
    return std::find_if(m_entries.begin(), m_entries.end(), [id](const Entry& entry) { return entry.credentialId == id; });
  };

  std::optional<uint8_t> best;
  uint16_t bestAttempts = 0;
  for (uint8_t id : credentialIds) {
    auto it           = find(id);
    uint16_t attempts = it != m_entries.end() ? it->attempts : 0;
    if (attempts != 0 && nowMs - it->lastAttemptMs < ConnectBackoffMs(attempts, m_maxBackoffMs)) {
      continue;
    }
    if (!best || attempts < bestAttempts) {
      best         = id;
      bestAttempts = attempts;
    }
  }
  if (!best) {
    return std::nullopt;
  }

  auto it = find(*best);
  if (it == m_entries.end()) {
    m_entries.push_back({.credentialId = *best, .attempts = 1, .lastAttemptMs = nowMs});
  } else {
    it->attempts      = it->attempts < UINT16_MAX ? it->attempts + 1 : it->attempts;
    it->lastAttemptMs = nowMs;
  }
  m_lastAttemptMs = nowMs;
  return best;
}

void WiFiPolicy::HiddenConnectSchedule::reset(uint8_t credentialId)
{
  std::erase_if(m_entries, [credentialId](const Entry& entry) { return entry.credentialId == credentialId; });
}
