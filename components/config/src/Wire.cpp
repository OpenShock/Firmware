#include <freertos/FreeRTOS.h>

#include "config/Wire.h"

const char* const TAG = "Config::Wire";

#include "config/Parse.h"
#include "config/Section.h"
#include "config/Store.h"
#include "Logging.h"
#include "serialization/VerifiedRoot.h"
#include "util/HexUtils.h"

#include "json/Json.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

using namespace OpenShock;
namespace Fbs = OpenShock::Serialization::Configuration;

flatbuffers::Offset<Fbs::HubConfig> Config::GetAsFlatBuffer(flatbuffers::FlatBufferBuilder& builder, bool withSensitiveData)
{
  // Every sub-table is finished before the HubConfig table starts, as flatbuffers requires
  std::vector<std::pair<flatbuffers::voffset_t, flatbuffers::uoffset_t>> fields;
  for (auto* section = SectionBase::First(); section != nullptr; section = section->Next()) {
    if (section->Info().hubConfigField != 0) {
      fields.emplace_back(section->Info().hubConfigField, section->ToFlatbuffers(builder, withSensitiveData));
    }
  }

  const flatbuffers::uoffset_t start = builder.StartTable();
  for (const auto& [field, offset] : fields) {
    builder.AddOffset(field, flatbuffers::Offset<void>(offset));
  }
  return flatbuffers::Offset<Fbs::HubConfig>(builder.EndTable(start));
}

bool Config::GetRaw(TinyVec<uint8_t>& buffer, std::size_t maxSize)
{
  buffer.clear();

  // Write every field, even ones equal to the schema default. Older firmware may use different defaults (1.5.x reads a
  // missing is_enabled/keepalive_enabled as false), so an omitted field changes meaning when the dump is loaded there.
  flatbuffers::FlatBufferBuilder builder;
  builder.ForceDefaults(true);
  Fbs::FinishHubConfigBuffer(builder, GetAsFlatBuffer(builder, true));

  if (builder.GetSize() > std::min(maxSize, kMaxHubConfigSize)) {
    OS_LOGE(TAG, "The config takes %u bytes as a HubConfig, more than the %zu that could be imported again", static_cast<unsigned>(builder.GetSize()), std::min(maxSize, kMaxHubConfigSize));
    return false;
  }

  buffer.resize(builder.GetSize());
  memcpy(buffer.data(), builder.GetBufferPointer(), builder.GetSize());
  return true;
}

bool Config::SetRaw(const uint8_t* buffer, std::size_t size)
{
  if (buffer == nullptr) {
    return false;
  }
  auto json = HubConfigToJSON(std::span<const uint8_t>(buffer, size));
  if (!json) {
    OS_LOGE(TAG, "Not a valid HubConfig (%zu bytes)", size);
    return false;
  }
  return SaveFromJSON(*json);
}

// ---------------------------------------------------------------------------
// HubConfig -> jsonconfig document. Emits, per section, exactly what the section's own FromJSON reads, so a
// HubConfig and the JSON it converts to configure a hub the same way.
// ---------------------------------------------------------------------------

namespace {
  // Whether `field` is physically present in `table` (flatbuffers omits a scalar equal to its schema default). The
  // generated tables derive privately from flatbuffers::Table, which is only a view of the same bytes.
  bool isStored(const void* table, flatbuffers::voffset_t field)
  {
    return table != nullptr && static_cast<const flatbuffers::Table*>(table)->CheckField(field);
  }

  // Whether `field` is present in `table` with a non-zero value, ignoring the schema default.
  bool storedTrue(const void* table, flatbuffers::voffset_t field)
  {
    return isStored(table, field) && static_cast<const flatbuffers::Table*>(table)->GetField<uint8_t>(field, 0) != 0;
  }

  constexpr std::size_t kMaxCredentials  = 255;  // ids are 1..255
  constexpr std::size_t kMaxSsidSize     = 32;
  constexpr std::size_t kMaxPasswordSize = 64;

  std::string_view view(const flatbuffers::String* value)
  {
    return value != nullptr ? std::string_view(value->c_str(), value->size()) : std::string_view();
  }

  // Whether a config can hold `text`: well-formed UTF-8 (RFC 3629, what the JSON generator insists on) without NULs
  bool isCleanText(std::string_view text)
  {
    for (std::size_t i = 0; i < text.size();) {
      const auto lead = static_cast<uint8_t>(text[i]);
      if (lead == 0) return false;
      if (lead < 0x80) {
        ++i;
        continue;
      }
      std::size_t length = 0;
      uint8_t low = 0x80, high = 0xBF;  // the range of the first continuation byte: no overlong forms, no surrogates
      if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
      } else if (lead >= 0xE0 && lead <= 0xEF) {
        length = 3;
        if (lead == 0xE0) low = 0xA0;
        if (lead == 0xED) high = 0x9F;
      } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        if (lead == 0xF0) low = 0x90;
        if (lead == 0xF4) high = 0x8F;
      } else {
        return false;
      }
      if (text.size() - i < length) return false;
      for (std::size_t k = 1; k < length; ++k) {
        const auto next = static_cast<uint8_t>(text[i + k]);
        if (next < low || next > high) return false;
        low  = 0x80;
        high = 0xBF;
      }
      i += length;
    }
    return true;
  }

  void setString(json_gen_str_t* gen, const char* name, const flatbuffers::String* value, Config::BadStrings badStrings)
  {
    if (value == nullptr) {
      return;
    }
    if (badStrings == Config::BadStrings::Drop && !isCleanText(view(value))) {
      OS_LOGW(TAG, "The stored %s is not valid text, using the default", name);
      return;
    }
    JSON::objSetString(gen, name, view(value));
  }

  bool isUsable(const Fbs::WiFiCredentials& creds)
  {
    const std::string_view ssid     = view(creds.ssid());
    const std::string_view password = view(creds.password());
    return !ssid.empty() && ssid.size() <= kMaxSsidSize && password.size() <= kMaxPasswordSize && isCleanText(ssid) && isCleanText(password);
  }

  // Whether `config` is small enough to convert. A verified buffer may refer to one string (or one credential) any
  // number of times, so its strings can come to far more than its size; every real writer stores each one separately.
  bool isBounded(const Fbs::HubConfig* config, std::size_t bufferSize)
  {
    std::size_t total = 0;
    auto add          = [&](const flatbuffers::String* value) {
      total += view(value).size();
    };
    if (const auto* wifi = config->wifi()) {
      add(wifi->ap_ssid());
      add(wifi->hostname());
      if (const auto* list = wifi->credentials()) {
        if (list->size() > kMaxCredentials) {
          return false;
        }
        for (const Fbs::WiFiCredentials* creds : *list) {
          if (creds == nullptr) continue;
          add(creds->ssid());
          add(creds->password());
        }
      }
    }
    if (const auto* backend = config->backend()) {
      add(backend->domain());
      add(backend->auth_token());
    }
    if (const auto* ota = config->ota_update()) {
      add(ota->cdn_domain());
    }
    return total <= bufferSize;
  }

  struct LegacyBools {
    bool keepAliveEnabled;
    bool otaEnabled;
    bool allowBackendManagement;
  };

  // Up to 1.5.x the schema declared rf.keepalive_enabled, ota_update.is_enabled and ota_update.allow_backend_management
  // with default false; since 1.6.0-rc.1 they default to true. Flatbuffers omits a field equal to its default, so a field
  // omitted by a 1.5.x hub (false) reads back as true under the current schema.
  //
  // Which convention wrote a buffer shows only when at least one of the three is stored: a stored true can only come
  // from the old schema or from a writer that omits nothing (1.6.0-rc.2 and later, 1.6.0 and the 2.x wire form store
  // all three; only 1.6.0-rc.1 omits true). When that is the case, the omitted ones meant false. A buffer that omits
  // all three is ambiguous: 1.5.x with all three off, or 1.6.0-rc.1 with all three on. Leave these features off until
  // explicitly enabled after migration.
  LegacyBools resolveFlippedDefaults(const Fbs::HubConfig* config)
  {
    const Fbs::RFConfig* rf         = config->rf();
    const Fbs::OtaUpdateConfig* ota = config->ota_update();

    LegacyBools out {
      .keepAliveEnabled       = rf != nullptr ? rf->keepalive_enabled() : true,
      .otaEnabled             = ota != nullptr ? ota->is_enabled() : true,
      .allowBackendManagement = ota != nullptr ? ota->allow_backend_management() : true,
    };

    const bool legacyWriter = storedTrue(rf, Fbs::RFConfig::VT_KEEPALIVE_ENABLED) || storedTrue(ota, Fbs::OtaUpdateConfig::VT_IS_ENABLED) || storedTrue(ota, Fbs::OtaUpdateConfig::VT_ALLOW_BACKEND_MANAGEMENT);
    const bool ambiguous    = rf && ota && !isStored(rf, Fbs::RFConfig::VT_KEEPALIVE_ENABLED) && !isStored(ota, Fbs::OtaUpdateConfig::VT_IS_ENABLED) && !isStored(ota, Fbs::OtaUpdateConfig::VT_ALLOW_BACKEND_MANAGEMENT);
    if (ambiguous) {
      OS_LOGW(TAG, "The config does not say whether keep-alive, updates and backend management are on (1.5.x with all off, or 1.6.0-rc.1 with all on); leaving them off");
    }
    if (legacyWriter || ambiguous) {
      if (rf != nullptr && !isStored(rf, Fbs::RFConfig::VT_KEEPALIVE_ENABLED)) out.keepAliveEnabled = false;
      if (ota != nullptr && !isStored(ota, Fbs::OtaUpdateConfig::VT_IS_ENABLED)) out.otaEnabled = false;
      if (ota != nullptr && !isStored(ota, Fbs::OtaUpdateConfig::VT_ALLOW_BACKEND_MANAGEMENT)) out.allowBackendManagement = false;
    }
    return out;
  }

  void writeRf(json_gen_str_t* gen, const Fbs::RFConfig* rf, const LegacyBools& bools)
  {
    if (rf == nullptr) {
      return;
    }
    json_gen_push_object(gen, "rf");
    json_gen_obj_set_int(gen, "txPin", rf->tx_pin());  // RFConfig::FromJSON maps "no pin" and invalid pins to the board's
    json_gen_obj_set_bool(gen, "keepAliveEnabled", bools.keepAliveEnabled);
    json_gen_pop_object(gen);
  }

  void writeWifi(json_gen_str_t* gen, const Fbs::WiFiConfig* wifi, Config::BadStrings badStrings)
  {
    if (wifi == nullptr) {
      return;
    }
    json_gen_push_object(gen, "wifi");
    setString(gen, "accessPointSSID", wifi->ap_ssid(), badStrings);
    setString(gen, "hostname", wifi->hostname(), badStrings);
    json_gen_push_array(gen, "credentials");  // Required by WiFiConfig::FromJSON whenever "wifi" is given
    if (const auto* list = wifi->credentials()) {
      for (const Fbs::WiFiCredentials* creds : *list) {
        if (creds == nullptr) {
          continue;
        }
        if (badStrings == Config::BadStrings::Drop && !isUsable(*creds)) {
          OS_LOGW(TAG, "Dropping WiFi network %u: its name or password is not valid", creds->id());
          continue;
        }
        json_gen_start_object(gen);
        json_gen_obj_set_int(gen, "id", creds->id());
        setString(gen, "ssid", creds->ssid(), badStrings);
        setString(gen, "password", creds->password(), badStrings);
        json_gen_obj_set_int(gen, "authMode", std::to_underlying(creds->auth_mode()));
        if (const auto* bssid = creds->bssid()) {
          JSON::objSetString(gen, "bssid", HexUtils::ToHex(std::span<const uint8_t, 6>(bssid->bytes()->data(), 6)).data());
        }
        json_gen_end_object(gen);
      }
    }
    json_gen_pop_array(gen);
    json_gen_pop_object(gen);
  }

  void writeCaptivePortal(json_gen_str_t* gen, const Fbs::CaptivePortalConfig* portal)
  {
    if (portal == nullptr) {
      return;
    }
    json_gen_push_object(gen, "captivePortal");
    json_gen_obj_set_bool(gen, "alwaysEnabled", portal->always_enabled());
    json_gen_pop_object(gen);
  }

  void writeBackend(json_gen_str_t* gen, const Fbs::BackendConfig* backend, Config::BadStrings badStrings)
  {
    if (backend == nullptr) {
      return;
    }
    if (badStrings == Config::BadStrings::Drop && !isCleanText(view(backend->domain()))) {
      OS_LOGW(TAG, "The stored backend domain is not valid text; dropping it and the token that belongs to it");
      return;
    }
    json_gen_push_object(gen, "backend");
    setString(gen, "domain", backend->domain(), badStrings);
    setString(gen, "authToken", backend->auth_token(), badStrings);
    json_gen_pop_object(gen);
  }

  void writeSerialInput(json_gen_str_t* gen, const Fbs::SerialInputConfig* serial)
  {
    if (serial == nullptr) {
      return;
    }
    json_gen_push_object(gen, "serialInput");
    json_gen_obj_set_bool(gen, "echoEnabled", serial->echo_enabled());
    json_gen_pop_object(gen);
  }

  void writeOtaUpdate(json_gen_str_t* gen, const Fbs::OtaUpdateConfig* ota, const LegacyBools& bools, Config::BadStrings badStrings)
  {
    if (ota == nullptr) {
      return;
    }
    json_gen_push_object(gen, "otaUpdate");
    json_gen_obj_set_bool(gen, "isEnabled", bools.otaEnabled);
    setString(gen, "cdnDomain", ota->cdn_domain(), badStrings);
    // Out-of-range values (bit flips, configs from newer firmware) have no name and are left out: the default
    if (const char* channel = Fbs::EnumNameOtaUpdateChannel(ota->update_channel()); channel != nullptr && channel[0] != '\0') {
      JSON::objSetString(gen, "updateChannel", channel);
    }
    json_gen_obj_set_bool(gen, "checkOnStartup", ota->check_on_startup());
    json_gen_obj_set_bool(gen, "checkPeriodically", ota->check_periodically());
    json_gen_obj_set_int(gen, "checkInterval", ota->check_interval());
    json_gen_obj_set_bool(gen, "allowBackendManagement", bools.allowBackendManagement);
    json_gen_obj_set_bool(gen, "requireManualApproval", ota->require_manual_approval());
    json_gen_obj_set_int(gen, "updateId", ota->update_id());
    if (const char* step = Fbs::EnumNameOtaUpdateStep(ota->update_step()); step != nullptr && step[0] != '\0') {
      JSON::objSetString(gen, "updateStep", step);
    }
    json_gen_pop_object(gen);
  }

  void writeEStop(json_gen_str_t* gen, const Fbs::EStopConfig* estop)
  {
    if (estop == nullptr) {
      return;
    }
    // A pin that is neither "no pin" nor a real GPIO means a corrupt section: left out, so it takes its defaults
    if (!Config::Parse::GpioNum(estop->gpio_pin())) {
      OS_LOGW(TAG, "Invalid E-Stop GPIO pin %d, using the default E-Stop config", estop->gpio_pin());
      return;
    }
    json_gen_push_object(gen, "estop");
    json_gen_obj_set_bool(gen, "enabled", estop->enabled());
    json_gen_obj_set_int(gen, "gpioPin", estop->gpio_pin());
    json_gen_pop_object(gen);
  }
}  // namespace

std::optional<std::string> Config::HubConfigToJSON(std::span<const uint8_t> buffer, BadStrings badStrings)
{
  if (buffer.empty() || buffer.size() > kMaxHubConfigSize) {
    OS_LOGE(TAG, "HubConfig has an impossible size (%zu bytes)", buffer.size());
    return std::nullopt;
  }
  const Fbs::HubConfig* config = Serialization::GetVerifiedRoot<Fbs::HubConfig>(buffer, kMaxHubConfigSize);
  if (config == nullptr) {
    OS_LOGE(TAG, "HubConfig failed verification (%zu bytes)", buffer.size());
    return std::nullopt;
  }

  if (!isBounded(config, buffer.size())) {
    OS_LOGE(TAG, "HubConfig expands to more than its own size (%zu bytes)", buffer.size());
    return std::nullopt;
  }
  if (badStrings == BadStrings::Refuse && config->wifi() != nullptr && config->wifi()->credentials() != nullptr) {
    for (const Fbs::WiFiCredentials* creds : *config->wifi()->credentials()) {
      if (creds != nullptr && !isUsable(*creds)) {
        OS_LOGE(TAG, "WiFi network %u has no valid name or password", creds->id());
        return std::nullopt;
      }
    }
  }

  const LegacyBools bools = resolveFlippedDefaults(config);

  JSON::StringWriter writer;
  json_gen_str_t* gen = writer.gen();
  json_gen_start_object(gen);
  writeRf(gen, config->rf(), bools);
  writeWifi(gen, config->wifi(), badStrings);
  writeCaptivePortal(gen, config->captive_portal());
  writeBackend(gen, config->backend(), badStrings);
  writeSerialInput(gen, config->serial_input());
  writeOtaUpdate(gen, config->ota_update(), bools, badStrings);
  writeEStop(gen, config->estop());
  json_gen_end_object(gen);

  std::string json = writer.finish();
  if (writer.failed()) {
    OS_LOGE(TAG, "HubConfig holds a string that is not valid UTF-8");
    return std::nullopt;
  }
  return json;
}
