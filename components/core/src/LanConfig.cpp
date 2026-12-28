#include <freertos/FreeRTOS.h>

#include "LanConfig.h"

const char* const TAG = "Config::LanConfig";

#include "config/Nvs.h"
#include "config/Parse.h"
#include "Logging.h"
#include "util/HexUtils.h"

#include "json/Json.h"

using namespace OpenShock::Config;

static constexpr const char* kNamespace     = "lan";
static constexpr const char* kKeyKeyEnabled = "key_enabled";
static constexpr const char* kKeyApiKey     = "api_key";

static constexpr const char* kNamespaces[] = {kNamespace};
static Section<LanConfig> s_section({.name = "lan", .order = 8, .namespaces = kNamespaces});

static bool valid(const LanConfig& cfg)
{
  uint8_t bytes[32];
  return !cfg.apiKeyEnabled || OpenShock::HexUtils::TryParseHex(cfg.apiKey, bytes) == sizeof(bytes);
}

LanConfig::LanConfig()
  : apiKeyEnabled(false)
  , apiKey()
{
}

LanConfig::LanConfig(bool apiKeyEnabled, std::string_view apiKey)
  : apiKeyEnabled(apiKeyEnabled)
  , apiKey(apiKey)
{
}

bool LanConfig::FromJSON(JSON::JsonView json)
{
  if (auto done = Parse::ObjectOrDefault(*this, json, TAG)) {
    return *done;
  }

  if (!Parse::JsonBool(apiKeyEnabled, json, "apiKeyEnabled", false, TAG)) {
    return false;
  }

  apiKey = json["apiKey"].tryGetStr().value_or(std::string());

  return valid(*this);
}

void LanConfig::ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const
{
  JSON::objBegin(gen, name);
  json_gen_obj_set_bool(gen, "apiKeyEnabled", apiKeyEnabled);

  if (withSensitiveData) {
    JSON::objSetString(gen, "apiKey", apiKey);
  }
  JSON::objEnd(gen, name);
}

bool LanConfig::LoadNvs(const char* partition)
{
  auto handle = Nvs::Handle::OpenForLoad(partition, kNamespace);
  if (!handle) {
    return false;
  }
  return Nvs::Load(*handle, kKeyKeyEnabled, apiKeyEnabled, false) && Nvs::Load(*handle, kKeyApiKey, apiKey, "") && valid(*this);
}

bool LanConfig::SaveNvs(const char* partition, const LanConfig* previous) const
{
  auto handle = Nvs::Handle::OpenForWrite(partition, kNamespace);
  if (!handle) {
    return false;
  }
  return Nvs::Saver(*handle, *this, previous).Set(kKeyKeyEnabled, &LanConfig::apiKeyEnabled).Set(kKeyApiKey, &LanConfig::apiKey).Commit();
}

LanConfig OpenShock::Config::GetLanConfig()
{
  return s_section.Get();
}

bool OpenShock::Config::SetLanConfig(const LanConfig& config)
{
  return valid(config) && s_section.Set(config);
}
