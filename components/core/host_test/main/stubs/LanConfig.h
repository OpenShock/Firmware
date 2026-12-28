#pragma once

// Stand-in for core's LanConfig.h: the setting without the config store. Tests change it through Hub (host_fakes.h).
#include <string>

namespace OpenShock::Config {
  struct LanConfig {
    bool apiKeyEnabled = false;
    std::string apiKey;
  };

  [[nodiscard]] LanConfig GetLanConfig();
}  // namespace OpenShock::Config
