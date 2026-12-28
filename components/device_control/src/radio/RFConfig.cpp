#include <freertos/FreeRTOS.h>

#include "radio/RFConfig.h"

const char* const TAG = "Config::RFConfig";

#include "../PinOwnershipInternal.h"
#include "BoardDescriptor.h"
#include "config/Nvs.h"
#include "config/Parse.h"
#include "Logging.h"
#include "RfSkew.h"

#include "json/Json.h"

using namespace OpenShock::Config;

static constexpr const char* kNamespace    = "rf";
static constexpr const char* kKeyTxPin     = "tx_pin";
static constexpr const char* kKeyKeepAlive = "keepalive";
static constexpr const char* kKeySkewUs    = "skew_us";

static constexpr const char* kNamespaces[] = {kNamespace};
static Section<RFConfig> s_section({.name = "rf", .order = 0, .namespaces = kNamespaces});

gpio_num_t OpenShock::PinOwnership::StagedRfPin()
{
  return s_section.Staged().txPin;
}

RFConfig::RFConfig()
  : txPin(static_cast<gpio_num_t>(Board::Get().rfTxGpio))
  , keepAliveEnabled(true)
{
}

RFConfig::RFConfig(gpio_num_t txPin, bool keepAliveEnabled)
  : txPin(txPin)
  , keepAliveEnabled(keepAliveEnabled)
{
}

void RFConfig::Normalize()
{
  if (!IsValidRfSkewUs(skewUs)) skewUs = 0;
}

bool RFConfig::LoadNvs(const char* partition)
{
  auto handle = Nvs::Handle::OpenForLoad(partition, kNamespace);
  if (!handle) {
    return false;
  }

  const int8_t boardPin = static_cast<int8_t>(Board::Get().rfTxGpio);
  int8_t storedPin      = boardPin;
  if (!Nvs::Load(*handle, kKeyTxPin, storedPin, boardPin)) {
    return false;
  }
  // "No pin" (-1) is not a usable TX pin either; both fall back to the board default, as FromJSON does.
  if (auto pin = Parse::GpioNum(storedPin); pin && *pin != GPIO_NUM_NC) {
    txPin = *pin;
  } else {
    txPin = static_cast<gpio_num_t>(Board::Get().rfTxGpio);
  }
  return Nvs::Load(*handle, kKeyKeepAlive, keepAliveEnabled, true) && Nvs::Load(*handle, kKeySkewUs, skewUs, 0);
}

bool RFConfig::SaveNvs(const char* partition, const RFConfig* previous) const
{
  auto handle = Nvs::Handle::OpenForWrite(partition, kNamespace);
  if (!handle) {
    return false;
  }
  return Nvs::Saver(*handle, *this, previous).Set<int8_t>(kKeyTxPin, &RFConfig::txPin).Set(kKeyKeepAlive, &RFConfig::keepAliveEnabled).Set(kKeySkewUs, &RFConfig::skewUs).Commit();
}

bool RFConfig::FromJSON(JSON::JsonView json)
{
  if (auto done = Parse::ObjectOrDefault(*this, json, TAG)) {
    return *done;
  }

  if (auto pin = Parse::JsonGpioNum(json, "txPin"); pin && *pin != GPIO_NUM_NC) {
    txPin = *pin;
  } else {
    txPin = static_cast<gpio_num_t>(Board::Get().rfTxGpio);
  }
  skewUs = 0;
  if (auto field = json["skewUs"]; field.valid()) {
    auto value = field.tryGetI32();
    if (!value || !IsValidRfSkewUs(*value)) return false;
    skewUs = static_cast<int8_t>(*value);
  }
  if (!Parse::JsonBool(keepAliveEnabled, json, "keepAliveEnabled", true, TAG)) {
    return false;
  }

  return true;
}

void RFConfig::ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const
{
  (void)withSensitiveData;
  JSON::objBegin(gen, name);
  json_gen_obj_set_int(gen, "txPin", static_cast<int>(txPin));
  json_gen_obj_set_bool(gen, "keepAliveEnabled", keepAliveEnabled);
  json_gen_obj_set_int(gen, "skewUs", skewUs);
  JSON::objEnd(gen, name);
}

RFConfig OpenShock::Config::GetRFConfig()
{
  return s_section.Get();
}

bool OpenShock::Config::SetRFConfig(const RFConfig& config)
{
  return s_section.Set(config);
}

gpio_num_t OpenShock::Config::GetRFConfigTxPin()
{
  return s_section.Read([](const RFConfig& rf) { return rf.txPin; });
}

bool OpenShock::Config::SetRFConfigTxPin(gpio_num_t txPin)
{
  return s_section.Update([&](RFConfig& rf) {
    rf.txPin = txPin;
    return true;
  });
}

bool OpenShock::Config::SetRFConfigSkewUs(int skewUs)
{
  if (!IsValidRfSkewUs(skewUs)) return false;
  return s_section.Update([&](RFConfig& rf) {
    if (rf.skewUs == skewUs) return false;
    rf.skewUs = static_cast<int8_t>(skewUs);
    return true;
  });
}

bool OpenShock::Config::GetRFConfigKeepAliveEnabled()
{
  return s_section.Read([](const RFConfig& rf) { return rf.keepAliveEnabled; });
}

bool OpenShock::Config::SetRFConfigKeepAliveEnabled(bool enabled)
{
  return s_section.Update([&](RFConfig& rf) {
    rf.keepAliveEnabled = enabled;
    return true;
  });
}
