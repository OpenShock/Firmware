#pragma once

// The `lan` config section: the API key that guards the LAN API. Owned by core and kept in NVS through the config
// framework (config/Section.h); namespace "lan", keys key_enabled (u8) and api_key (str).

#include "config/Section.h"

#include <string>
#include <string_view>

namespace OpenShock::JSON {
  class JsonView;
}

namespace OpenShock::Config {
  struct LanConfig {
    LanConfig();  // The defaults: the one place they are defined
    LanConfig(bool apiKeyEnabled, std::string_view apiKey);

    bool apiKeyEnabled;
    std::string apiKey;

    /// @brief No rules to apply yet. The section runs it on every value it takes in.
    void Normalize() { }

    /// @brief Reads this section from `partition`; a missing key is its default, a read error fails.
    bool LoadNvs(const char* partition);
    /// @brief Writes the keys that differ from `previous` (every key when null) to `partition`.
    bool SaveNvs(const char* partition, const LanConfig* previous) const;

    bool FromJSON(JSON::JsonView json);
    void ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const;
  };

  [[nodiscard]] LanConfig GetLanConfig();
  bool SetLanConfig(const LanConfig& config);
}  // namespace OpenShock::Config
