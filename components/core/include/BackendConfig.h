#pragma once

// The `backend` config section: the API domain and the hub's auth token. Owned by core (GatewayConnectionManager)
// and kept in NVS through the config framework (config/Section.h); namespace "backend", keys domain and token (str).

#include "config/Section.h"

#include <optional>
#include <string>
#include <string_view>

namespace OpenShock::JSON {
  class JsonView;
}

namespace OpenShock::Config {
  struct BackendConfig {
    BackendConfig();  // The defaults: the one place they are defined
    BackendConfig(std::string_view domain, std::string_view authToken);

    std::string domain;
    std::string authToken;

    /// @brief No rules to apply yet. The section runs it on every value it takes in.
    void Normalize() { }

    /// @brief Reads this section from `partition`; a missing key is its default, a read error fails.
    bool LoadNvs(const char* partition);
    /// @brief Writes the keys that differ from `previous` (every key when null) to `partition`. A save that fails or is
    ///        cut short while changing the domain leaves no token, never one stored with the wrong domain.
    bool SaveNvs(const char* partition, const BackendConfig* previous) const;

    bool FromJSON(JSON::JsonView json);
    void ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const;
  };

  [[nodiscard]] BackendConfig GetBackendConfig();
  bool SetBackendConfig(const BackendConfig& config);
  [[nodiscard]] std::string GetBackendDomain();
  /// @brief Changing the domain also clears the auth token, which only the old domain may see: the hub has to be linked
  ///        again. To set both, use SetBackendConfig.
  bool SetBackendDomain(std::string domain);
  bool HasBackendAuthToken();
  [[nodiscard]] std::string GetBackendAuthToken();
  bool SetBackendAuthToken(std::string token);
  bool ClearBackendAuthToken();
}  // namespace OpenShock::Config
