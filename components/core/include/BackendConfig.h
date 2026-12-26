#pragma once

// The `backend` config section: the API domain and the hub's auth token. Owned by core (GatewayConnectionManager)
// and kept in NVS through the config framework (config/Section.h); namespace "backend", keys domain and token (str).

#include "config/Section.h"
#include "serialization/_fbs/HubConfig_generated.h"

#include <cstdint>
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

    [[nodiscard]] flatbuffers::Offset<Serialization::Configuration::BackendConfig> ToFlatbuffers(flatbuffers::FlatBufferBuilder& builder, bool withSensitiveData) const;

    /// @brief Reads this section from `partition`; a missing key is its default, a read error fails.
    bool LoadNvs(const char* partition);
    /// @brief Writes the keys that differ from `previous` (every key when null) to `partition`.
    bool SaveNvs(const char* partition, const BackendConfig* previous) const;

    bool FromJSON(JSON::JsonView json);
    void ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const;

    bool operator==(const BackendConfig&) const = default;
  };

  enum class BackendTokenUpdate : uint8_t {
    Saved,
    Superseded,  // the domain or token is no longer the expected one; nothing was changed
    SaveFailed,
  };

  // Work that takes a while (a request to the backend) runs on one GetBackendConfig() copy, so its token only ever goes
  // to its own domain, and applies its result only while that copy is still current. Reading the domain and the token
  // separately can pair one with the other's successor.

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
  /// @brief Whether `backend` is still the running domain and token.
  [[nodiscard]] bool IsCurrentBackendConfig(const BackendConfig& backend);
  /// @brief Sets the token (empty clears it) only if the domain and token are still `expected`, with no other writer in
  ///        between: for a token that was requested or checked with `expected`.
  BackendTokenUpdate CompareExchangeBackendAuthToken(const BackendConfig& expected, std::string token);
}  // namespace OpenShock::Config
