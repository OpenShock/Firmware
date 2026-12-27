#include <freertos/FreeRTOS.h>

#include "estop/EStopConfig.h"

const char* const TAG = "Config::EStopConfig";

#include "BoardDescriptor.h"
#include "Chipset.h"
#include "config/Nvs.h"
#include "config/Parse.h"
#include "config/Store.h"
#include "Logging.h"
#include "SimpleMutex.h"

#include "json/Json.h"

#include <freertos/task.h>

using namespace OpenShock::Config;
namespace Fbs = OpenShock::Serialization::Configuration;

static constexpr const char* kNamespace  = "estop";
static constexpr const char* kKeyEnabled = "enabled";
static constexpr const char* kKeyGpio    = "gpio";
static constexpr const char* kKeyLatched = "latched";

static constexpr const char* kNamespaces[] = {kNamespace};
static Section<EStopConfig> s_section({.name = "estop", .order = 6, .hubConfigField = Fbs::HubConfig::VT_ESTOP, .namespaces = kNamespaces});

EStopConfig::EStopConfig()
  : enabled(OpenShock::IsValidInputPin(Board::Get().estopGpio))
  , gpioPin(static_cast<gpio_num_t>(Board::Get().estopGpio))
{
}

EStopConfig::EStopConfig(bool enabled, gpio_num_t gpioPin)
  : enabled(enabled)
  , gpioPin(gpioPin)
{
}

void EStopConfig::Normalize()
{
  // An E-Stop on a pin that can't be read as an input would never trigger; store it as disabled on every path.
  if (enabled && !OpenShock::IsValidSavedInputPin(gpioPin)) {
    OS_LOGW(TAG, "E-Stop pin %d is not a valid input pin, disabling E-Stop", gpioPin);
    enabled = false;
  }
}

bool EStopConfig::LoadNvs(const char* partition)
{
  auto handle = Nvs::Handle::OpenForLoad(partition, kNamespace);
  if (!handle) {
    return false;
  }

  const int8_t boardPin = static_cast<int8_t>(Board::Get().estopGpio);
  int8_t storedPin      = boardPin;
  if (!Nvs::Load(*handle, kKeyGpio, storedPin, boardPin)) {
    return false;
  }
  // Anything that isn't "no pin" or a real GPIO means a corrupt value, so the whole section falls back.
  auto pin = Parse::GpioNum(storedPin);
  if (!pin) {
    OS_LOGW(TAG, "Invalid E-Stop GPIO pin %d, using default", storedPin);
    *this = EStopConfig();
    return true;
  }
  gpioPin = *pin;
  return Nvs::Load(*handle, kKeyEnabled, enabled, OpenShock::IsValidSavedInputPin(gpioPin));
}

bool EStopConfig::SaveNvs(const char* partition, const EStopConfig* previous) const
{
  auto handle = Nvs::Handle::Open(partition, kNamespace, true);
  if (!handle) {
    return false;
  }
  // The pin first: NVS commits key by key, so a power cut between the two leaves the old enable state on the new pin
  // (disabled stays disabled; enabled moves to the pin that was asked for), never the E-Stop enabled on the old pin
  return Nvs::Saver(*handle, *this, previous).Set<int8_t>(kKeyGpio, &EStopConfig::gpioPin).Set(kKeyEnabled, &EStopConfig::enabled).Commit();
}

bool EStopConfig::FromJSON(JSON::JsonView json)
{
  if (auto done = Parse::ObjectOrDefault(*this, json, TAG)) {
    return *done;
  }

  gpioPin = Parse::JsonGpioNum(json, "gpioPin").value_or(static_cast<gpio_num_t>(Board::Get().estopGpio));

  if (!Parse::JsonBool(enabled, json, "enabled", OpenShock::IsValidSavedInputPin(gpioPin), TAG)) {
    return false;
  }

  return true;
}

void EStopConfig::ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const
{
  (void)withSensitiveData;
  JSON::objBegin(gen, name);
  json_gen_obj_set_bool(gen, "enabled", enabled);
  json_gen_obj_set_int(gen, "gpioPin", gpioPin);
  JSON::objEnd(gen, name);
}

flatbuffers::Offset<Fbs::EStopConfig> EStopConfig::ToFlatbuffers(flatbuffers::FlatBufferBuilder& builder, bool withSensitiveData) const
{
  (void)withSensitiveData;
  return Fbs::CreateEStopConfig(builder, enabled, gpioPin);
}

EStopConfig OpenShock::Config::GetEStopConfig()
{
  return s_section.Get();
}

bool OpenShock::Config::SetEStopConfig(const EStopConfig& config)
{
  return s_section.Set(config);
}

bool OpenShock::Config::GetEStopEnabled()
{
  return s_section.Read([](const EStopConfig& estop) { return estop.enabled; });
}

bool OpenShock::Config::SetEStopEnabled(bool enabled)
{
  return s_section.Update([&](EStopConfig& estop) {
    estop.enabled = enabled;
    return true;
  });
}

gpio_num_t OpenShock::Config::GetEStopGpioPin()
{
  return s_section.Read([](const EStopConfig& estop) { return estop.gpioPin; });
}

bool OpenShock::Config::SetEStopGpioPin(gpio_num_t gpioPin)
{
  // The saved pin may be written again (EStopManager::SetEStopPin rolling back); that one checks a new pin more strictly
  if (!OpenShock::IsValidSavedInputPin(gpioPin)) {
    OS_LOGE(TAG, "Invalid EStop GPIO Pin: %d", gpioPin);
    return false;
  }

  return s_section.Update([&](EStopConfig& estop) {
    estop.gpioPin = gpioPin;
    return true;
  });
}

static LatchLoad readLatch(const char* partition)
{
  auto handle = Nvs::Handle::OpenForLoad(partition, kNamespace);
  if (!handle) {
    return LatchLoad::Unreadable;
  }

  uint8_t latched = 0;
  switch (handle->GetU8(kKeyLatched, latched)) {
    case Nvs::Result::Found:
      return latched != 0 ? LatchLoad::Latched : LatchLoad::Released;
    case Nvs::Result::Missing:
      return LatchLoad::Released;
    case Nvs::Result::Error:
      break;
  }
  return LatchLoad::Unreadable;
}

LatchLoad OpenShock::Config::LoadEStopLatched()
{
  static constexpr int kAttempts = 3;  // One failed read must not stop the hub

  ScopedLock lock__(&Internal::WriteLock());

  const char* partition = StorageLabel();
  if (partition != nullptr) {
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
      if (attempt != 0) {
        vTaskDelay(pdMS_TO_TICKS(20));
      }
      if (LatchLoad latch = readLatch(partition); latch != LatchLoad::Unreadable) {
        return latch;
      }
    }
  }

  OS_LOGE(TAG, "Failed to read the E-Stop latch, treating it as latched");
  return LatchLoad::Unreadable;
}

LatchSave OpenShock::Config::SaveEStopLatched(bool latched, TickType_t timeout)
{
  ScopedTryLock lock__(&Internal::WriteLock(), timeout);
  if (!lock__.isLocked()) {
    return LatchSave::Busy;
  }

  const char* partition = StorageLabel();
  if (partition == nullptr) {
    return LatchSave::Failed;
  }

  auto handle = Nvs::Handle::Open(partition, kNamespace, true);
  if (!handle || !handle->SetU8(kKeyLatched, latched ? 1 : 0) || !handle->Commit()) {
    return LatchSave::Failed;
  }
  return LatchSave::Saved;
}
