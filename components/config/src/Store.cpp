#include <freertos/FreeRTOS.h>

#include "config/Store.h"

const char* const TAG = "Config";

#include "config/Nvs.h"
#include "config/Section.h"
#include "Logging.h"
#include "SimpleMutex.h"

#include "json/Json.h"

#include <atomic>
#include <optional>
#include <string>

using namespace OpenShock;

static constexpr const char* kPartitionCfg    = "cfg";
static constexpr const char* kPartitionShared = "nvs";

// The migration firmware's marker: it writes root/schema last, once a store holds the whole config. This firmware never
// writes it, so a `cfg` without one is either its own or one the migration did not finish filling.
static constexpr const char* kRootNamespace = "root";
static constexpr const char* kSchemaKey     = "schema";

// Only changed under the write lock, by Init() and FactoryReset()
static std::atomic<const char*> s_partition = nullptr;

const char* Config::StorageLabel()
{
  return s_partition;
}

#define CONFIG_LOCK_WRITE() ScopedLock lock__(&Config::Internal::WriteLock())

bool Config::Internal::EnsureReadable(const char* partition)
{
  return Nvs::EnsureReadable(partition);
}

// Whether the migration marked `cfg` as filled; nullopt when it could not be read.
static std::optional<bool> cfgIsMarked()
{
  auto handle    = Config::Nvs::Handle::OpenForLoad(kPartitionCfg, kRootNamespace);
  uint8_t schema = 0;
  if (!handle || !Config::Nvs::Load(*handle, kSchemaKey, schema, 0)) {
    return std::nullopt;
  }
  return schema != 0;
}

// Whether `ns` in the shared partition holds any key; nullopt when it could not be read. The namespace itself existing
// says nothing: it stays when its keys are erased.
static std::optional<bool> sharedHoldsKeys(const char* ns)
{
  auto handle = Config::Nvs::Handle::OpenForLoad(kPartitionShared, ns);
  bool found  = false;
  if (!handle || !handle->ForEachKey(NVS_TYPE_ANY, [&](const char*) { found = true; })) {
    return std::nullopt;
  }
  return found;
}

// Whether the shared partition holds any of the config; nullopt when it could not be read.
static std::optional<bool> sharedHoldsConfig()
{
  if (!Config::Nvs::EnsureReadable(kPartitionShared)) {
    return std::nullopt;  // Its keys could be there all the same
  }
  auto held = sharedHoldsKeys(kRootNamespace);
  for (auto* section = Config::SectionBase::First(); section != nullptr && held == false; section = section->Next()) {
    for (const char* ns : section->Info().namespaces) {
      held = sharedHoldsKeys(ns);
      if (held != false) {
        break;
      }
    }
  }
  return held;
}

// Requires the write lock. Removes the config a migration may have left in the shared partition, the marker last, so
// the migration firmware still sees an interrupted purge as a copy to deal with.
static bool purgeSharedConfig()
{
  bool ok = Config::Nvs::EnsureReadable(kPartitionShared);  // or keys would only seem to be gone
  for (auto* section = Config::SectionBase::First(); section != nullptr; section = section->Next()) {
    for (const char* ns : section->Info().namespaces) {
      ok &= Config::Nvs::PurgeNamespace(kPartitionShared, ns);
    }
  }
  return ok && Config::Nvs::PurgeNamespace(kPartitionShared, kRootNamespace);
}

// Whether the document has an escaped NUL (u0000) in a string. Backslashes only occur in strings, and always start an escape there; a raw
// NUL byte already ends the parse.
static bool hasEscapedNul(std::string_view json)
{
  for (std::size_t i = json.find('\\'); i != std::string_view::npos; i = json.find('\\', i + 2)) {
    if (json.substr(i + 1, 5) == "u0000") {
      return true;
    }
  }
  return false;
}

// Requires the write lock. Stages `root` in every section; on success commits each.
static bool applyDocument(JSON::JsonView root)
{
  if (!root.isObject()) {
    OS_LOGE(TAG, "The config is not a JSON object");
    return false;
  }

  for (auto* section = Config::SectionBase::First(); section != nullptr; section = section->Next()) {
    if (!section->Stage(root[section->Info().name])) {
      OS_LOGE(TAG, "Unable to read the %s config", section->Info().name);
      for (auto* s = Config::SectionBase::First(); s != nullptr; s = s->Next()) {
        s->DiscardStaged();
      }
      return false;
    }
  }

  bool ok = true;
  for (auto* section = Config::SectionBase::First(); section != nullptr; section = section->Next()) {
    if (!ok) {
      section->DiscardStaged();
      continue;
    }
    if (!section->CommitStaged()) {
      OS_LOGE(TAG, "Failed to save the %s config", section->Info().name);
      ok = false;
    }
  }
  return ok;
}

void Config::Init()
{
  CONFIG_LOCK_WRITE();

  const char* partition = Config::Nvs::InitPartition(kPartitionCfg, false) ? kPartitionCfg : nullptr;
  s_partition           = partition;
  if (partition == nullptr) {
    OS_LOGE(TAG, "The cfg partition is unusable; running on defaults in RAM, nothing will be saved");
  }

  for (auto* section = SectionBase::First(); section != nullptr; section = section->Next()) {
    if (!section->Load()) {
      // The section runs on its defaults, but flash is left alone: erasing it would take every key with it (all WiFi
      // networks). Its next update tries the load again, and is refused while it keeps failing.
      OS_LOGE(TAG, "Failed to load the %s config from %s, running it on the defaults", section->Info().name, kPartitionCfg);
    }
  }
  if (partition != nullptr) {
    OS_LOGI(TAG, "Loaded config from %s", partition);
  }
}

bool Config::HasUsableStore()
{
  CONFIG_LOCK_WRITE();

  if (s_partition == nullptr) {
    OS_LOGE(TAG, "The config store is not usable: cfg did not open");
    return false;
  }
  if (!Nvs::EnsureReadable(kPartitionCfg)) {
    OS_LOGE(TAG, "The config store is not usable: a page of cfg could not be read");
    return false;
  }
  for (auto* section = SectionBase::First(); section != nullptr; section = section->Next()) {
    if (section->LoadFailed()) {
      OS_LOGE(TAG, "The config store is not usable: the %s config could not be read", section->Info().name);
      return false;
    }
  }

  // A marked cfg is complete, whatever copy the migration did not get to clean up in the shared partition
  const std::optional<bool> marked = cfgIsMarked();
  if (marked == true) {
    return true;
  }
  if (!marked.has_value()) {
    OS_LOGE(TAG, "The config store is not usable: the marker in cfg could not be read");
    return false;
  }
  const std::optional<bool> leftBehind = sharedHoldsConfig();
  if (leftBehind != false) {
    OS_LOGE(TAG, "The config store is not usable: %s", leftBehind.has_value() ? "the config was never moved out of the shared nvs partition" : "the shared nvs partition could not be read");
    return false;
  }
  return true;
}

bool Config::FactoryReset()
{
  CONFIG_LOCK_WRITE();

  // Before cfg: while cfg still has its marker, nothing takes a half-purged shared copy for the config
  const bool purged = purgeSharedConfig();
  if (!purged) {
    OS_LOGE(TAG, "Failed to remove the config copy from the shared nvs partition");
  }

  // Section by section first: a power cut halfway through the erase below leaves some of the pages, and keys that were
  // still live on them would come back, under whichever namespace is next given the index of the one they were in.
  // Best effort: a cfg that does not open or purge is still erased.
  if (s_partition != nullptr && Nvs::EnsureReadable(kPartitionCfg)) {
    for (auto* section = SectionBase::First(); section != nullptr; section = section->Next()) {
      for (const char* ns : section->Info().namespaces) {
        (void)Nvs::PurgeNamespace(kPartitionCfg, ns);
      }
    }
  }

  if (!Nvs::FormatPartition(kPartitionCfg)) {
    OS_LOGE(TAG, "Failed to erase the config store; stored settings may still be on flash");
    // Keep running as before, on whatever still opens
    s_partition = Nvs::InitPartition(kPartitionCfg, false) ? kPartitionCfg : nullptr;
    for (auto* section = SectionBase::First(); section != nullptr; section = section->Next()) {
      section->DistrustFlash();
    }
    return false;
  }

  s_partition = kPartitionCfg;
  for (auto* section = SectionBase::First(); section != nullptr; section = section->Next()) {
    section->PublishDefaults();
  }
  if (purged) {
    OS_LOGI(TAG, "Factory reset complete");
  }
  return purged;
}

std::string Config::GetAsJSON(bool withSensitiveData)
{
  JSON::StringWriter writer;
  json_gen_str_t* gen = writer.gen();

  json_gen_start_object(gen);
  for (auto* section = SectionBase::First(); section != nullptr; section = section->Next()) {
    section->ToJSON(gen, withSensitiveData);
  }
  json_gen_end_object(gen);

  std::string json = writer.finish();
  if (writer.failed()) {
    OS_LOGE(TAG, "Failed to render the config as JSON: a stored string is not valid UTF-8");
  }
  return json;
}

bool Config::SaveFromJSON(std::string_view json)
{
  JSON::JsonDocument doc;
  if (!doc.parse(json)) {
    OS_LOGE(TAG, "Failed to parse JSON");
    return false;
  }
  if (hasEscapedNul(json)) {
    OS_LOGE(TAG, "The config has a NUL character in a string, which cannot be stored");
    return false;
  }

  CONFIG_LOCK_WRITE();
  if (s_partition == nullptr) {
    OS_LOGE(TAG, "No usable config store, nothing can be saved");
    return false;
  }
  return applyDocument(doc.root());
}
