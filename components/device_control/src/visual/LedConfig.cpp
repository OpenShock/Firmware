#include <freertos/FreeRTOS.h>

#include "visual/LedConfig.h"

const char* const TAG = "Config::LedConfig";

#include "config/Nvs.h"
#include "config/Parse.h"
#include "Logging.h"

#include "json/Json.h"

#include <utility>

using namespace OpenShock::Config;
using OpenShock::LedMode;
using OpenShock::LedSignal;
using OpenShock::LedType;

static constexpr const char* kNamespace   = "led";
static constexpr const char* kKeyMode     = "mode";
static constexpr const char* kKeyMonoCrit = "monoCrit";
static constexpr const char* kKeyMonoNorm = "monoNorm";
static constexpr const char* kKeyRgbCrit  = "rgbCrit";
static constexpr const char* kKeyRgbNorm  = "rgbNorm";

static constexpr LedMode kDefaultMode            = LedMode::All;
static constexpr uint16_t kDefaultMonoCritBright = CONFIG_OPENSHOCK_LED_MONO_CRITICAL_BRIGHTNESS;
static constexpr uint16_t kDefaultMonoNormBright = CONFIG_OPENSHOCK_LED_MONO_NORMAL_BRIGHTNESS;
static constexpr uint16_t kDefaultRgbCritBright  = CONFIG_OPENSHOCK_LED_RGB_CRITICAL_BRIGHTNESS;
static constexpr uint16_t kDefaultRgbNormBright  = CONFIG_OPENSHOCK_LED_RGB_NORMAL_BRIGHTNESS;

static constexpr const char* kNamespaces[] = {kNamespace};
static Section<LedConfig> s_section({.name = "led", .order = 7, .namespaces = kNamespaces});

LedConfig::LedConfig()
  : mode(kDefaultMode)
  , monoCriticalBrightness(kDefaultMonoCritBright)
  , monoNormalBrightness(kDefaultMonoNormBright)
  , rgbCriticalBrightness(kDefaultRgbCritBright)
  , rgbNormalBrightness(kDefaultRgbNormBright)
{
}

LedConfig::LedConfig(LedMode mode, uint16_t monoCriticalBrightness, uint16_t monoNormalBrightness, uint16_t rgbCriticalBrightness, uint16_t rgbNormalBrightness)
  : mode(mode)
  , monoCriticalBrightness(monoCriticalBrightness)
  , monoNormalBrightness(monoNormalBrightness)
  , rgbCriticalBrightness(rgbCriticalBrightness)
  , rgbNormalBrightness(rgbNormalBrightness)
{
}

uint16_t& LedConfig::Brightness(LedType type, LedSignal signal)
{
  if (type == LedType::Mono) {
    return signal == LedSignal::Critical ? monoCriticalBrightness : monoNormalBrightness;
  }
  return signal == LedSignal::Critical ? rgbCriticalBrightness : rgbNormalBrightness;
}

void LedConfig::Normalize()
{
  // Exhaustive with no default: -Werror=switch fails the build when LedMode gains a value not listed here
  switch (mode) {
    case LedMode::All:
    case LedMode::CriticalOnly:
    case LedMode::Off:
      return;
  }
  OS_LOGW(TAG, "Unknown LED mode %u, using the default", static_cast<unsigned>(std::to_underlying(mode)));
  mode = kDefaultMode;
}

bool LedConfig::FromJSON(JSON::JsonView json)
{
  if (auto done = Parse::ObjectOrDefault(*this, json, TAG)) {
    return *done;
  }

  // The mode is strict like a boolean: taking the default for a bad value would turn LEDs back on that were turned off
  if (!Parse::JsonStrParsed(mode, json, "mode", OpenShock::TryParseLedMode, kDefaultMode)) {
    OS_LOGE(TAG, "mode is not one of all, critical or off");
    return false;
  }

  // An older export can omit a field. A present but invalid value must not silently
  // replace the stored brightness with the build default.
  const auto readBrightness = [json](const char* key, uint16_t& out, uint16_t fallback) {
    const auto field = json[key];
    if (!field.valid()) {
      out = fallback;
      return true;
    }
    const auto value = field.tryGetU16();
    if (!value) {
      OS_LOGE(TAG, "Invalid LED brightness for %s, expected an integer from 0 to 65535", key);
      return false;
    }
    out = *value;
    return true;
  };

  return readBrightness("monoCriticalBrightness", monoCriticalBrightness, kDefaultMonoCritBright) && readBrightness("monoNormalBrightness", monoNormalBrightness, kDefaultMonoNormBright)
      && readBrightness("rgbCriticalBrightness", rgbCriticalBrightness, kDefaultRgbCritBright) && readBrightness("rgbNormalBrightness", rgbNormalBrightness, kDefaultRgbNormBright);
}

void LedConfig::ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const
{
  (void)withSensitiveData;
  JSON::objBegin(gen, name);
  JSON::objSetString(gen, "mode", OpenShock::LedModeName(mode));
  json_gen_obj_set_int(gen, "monoCriticalBrightness", monoCriticalBrightness);
  json_gen_obj_set_int(gen, "monoNormalBrightness", monoNormalBrightness);
  json_gen_obj_set_int(gen, "rgbCriticalBrightness", rgbCriticalBrightness);
  json_gen_obj_set_int(gen, "rgbNormalBrightness", rgbNormalBrightness);
  JSON::objEnd(gen, name);
}

bool LedConfig::LoadNvs(const char* partition)
{
  auto handle = Nvs::Handle::OpenForLoad(partition, kNamespace);
  if (!handle) {
    return false;
  }

  uint8_t storedMode = std::to_underlying(kDefaultMode);
  bool ok            = Nvs::Load(*handle, kKeyMode, storedMode, storedMode) && Nvs::Load(*handle, kKeyMonoCrit, monoCriticalBrightness, kDefaultMonoCritBright) && Nvs::Load(*handle, kKeyMonoNorm, monoNormalBrightness, kDefaultMonoNormBright)
                    && Nvs::Load(*handle, kKeyRgbCrit, rgbCriticalBrightness, kDefaultRgbCritBright) && Nvs::Load(*handle, kKeyRgbNorm, rgbNormalBrightness, kDefaultRgbNormBright);
  if (!ok) {
    return false;
  }

  mode = storedMode <= std::to_underlying(LedMode::Off) ? static_cast<LedMode>(storedMode) : kDefaultMode;
  return true;
}

bool LedConfig::SaveNvs(const char* partition, const LedConfig* previous) const
{
  auto handle = Nvs::Handle::OpenForWrite(partition, kNamespace);
  if (!handle) {
    return false;
  }
  return Nvs::Saver(*handle, *this, previous)
    .Set<uint8_t>(kKeyMode, &LedConfig::mode)
    .Set(kKeyMonoCrit, &LedConfig::monoCriticalBrightness)
    .Set(kKeyMonoNorm, &LedConfig::monoNormalBrightness)
    .Set(kKeyRgbCrit, &LedConfig::rgbCriticalBrightness)
    .Set(kKeyRgbNorm, &LedConfig::rgbNormalBrightness)
    .Commit();
}

LedConfig OpenShock::Config::GetLedConfig()
{
  return s_section.Get();
}

bool OpenShock::Config::SetLedConfig(const LedConfig& config)
{
  return s_section.Set(config);
}

bool OpenShock::Config::UpdateLedConfig(Util::FunctionRef<bool(LedConfig&)> update)
{
  return s_section.Update(update);
}
