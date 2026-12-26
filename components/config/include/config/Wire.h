#pragma once

// The whole config in the FlatBuffers HubConfig form. It is never stored: it is the shape the local (captive
// portal) protocol's Ready message carries, and the binary form of the rawconfig serial command. Assembled from
// every section's own ToFlatbuffers; parsed back through the JSON importer (HubConfig -> jsonconfig document).

#include "serialization/_fbs/HubConfig_generated.h"
#include "TinyVec.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace OpenShock::Config {
  /// @brief Builds a HubConfig table from every section that has a HubConfig field.
  [[nodiscard]] flatbuffers::Offset<Serialization::Configuration::HubConfig> GetAsFlatBuffer(flatbuffers::FlatBufferBuilder& builder, bool withSensitiveData);

  /// @brief The largest HubConfig accepted: what the 1.x config partition could hold, which is also far more than
  ///        any real config renders to.
  inline constexpr std::size_t kMaxHubConfigSize = 4096;

  /// @brief The largest buffer whose base64 fits, after `prefix` characters of command, on a serial line of `line`.
  [[nodiscard]] constexpr std::size_t MaxRawSizeForLine(std::size_t line, std::size_t prefix)
  {
    return line > prefix ? (line - prefix) / 4 * 3 : 0;
  }

  /// @brief The finished HubConfig buffer, secrets included (rawconfig get). False, with `buffer` empty, when it is
  ///        larger than `maxSize` or than SetRaw takes back: the store holds more than this form can carry, and a
  ///        backup that cannot be restored is worse than none.
  [[nodiscard]] bool GetRaw(TinyVec<uint8_t>& buffer, std::size_t maxSize = kMaxHubConfigSize);

  /// @brief Applies a HubConfig buffer as SaveFromJSON applies a document (rawconfig set). False when it does not
  ///        verify or a section refuses its part.
  bool SetRaw(const uint8_t* buffer, std::size_t size);

  /// @brief What HubConfigToJSON does with a string a config cannot hold (not UTF-8, an embedded NUL, an SSID or
  ///        password longer than WiFi allows).
  enum class BadStrings : uint8_t {
    Refuse,  // the whole buffer (rawconfig: the user can fix it)
    Drop,    // only the setting or the WiFi network it is in (the 1.x file: 1.5.x stored strings unchecked)
  };

  /// @brief The jsonconfig document a HubConfig buffer stands for: what SetRaw applies and how the 1.x config file
  ///        (the same HubConfig, written by the Arduino firmware) is imported. Nullopt when the buffer does not verify,
  ///        or when it refers to the same strings over and over and would expand past its own size.
  [[nodiscard]] std::optional<std::string> HubConfigToJSON(std::span<const uint8_t> buffer, BadStrings badStrings = BadStrings::Refuse);
}  // namespace OpenShock::Config
