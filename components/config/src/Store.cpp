#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "config/Store.h"

const char* const TAG = "Config";

#include "config/Nvs.h"
#include "config/Section.h"
#include "config/Wire.h"
#include "Logging.h"
#include "SimpleMutex.h"

#include "fs/LfsPartition.h"
#include "json/Json.h"

#include <esp_partition.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace OpenShock;

static constexpr const char* kPartitionCfg    = "cfg";
static constexpr const char* kPartitionShared = "nvs";
static constexpr const char* kRootNamespace   = "root";
static constexpr const char* kSchemaKey       = "schema";
static constexpr uint8_t kSchemaVersion       = 1;

// The 1.x config file: the HubConfig the Arduino firmware stored as "config" at the root of the littlefs partition
// labelled "config" (partitions/legacy/ota_4mb_v1.csv). Never written, so a rollback to 1.x finds it.
static constexpr const char* kLegacyPartitionLabel = "config";
static constexpr const char* kLegacyFilePath       = "/config";

// What the store came from, beside the schema marker: which 1.x file it was filled from. While the 1.x partition is
// still on flash a hub can be rolled back to 1.x, have its settings edited there and be updated again, and only this
// tells the file it was filled from from a newer one.
static constexpr const char* kLegacyKey = "legacy";

// The migration's own bookkeeping, outside the config's namespaces so it is never copied from one store to the other
static constexpr const char* kMigrationNamespace = "migration";
static constexpr const char* kPurgeKey           = "purge";  // u8, in cfg: the shared nvs still has to be wiped

static constexpr int kReadAttempts          = 3;
static constexpr TickType_t kReadRetryDelay = pdMS_TO_TICKS(20);

// Written by Init() and FactoryReset() alone, under the write lock. StorageLabel() reads it without.
static std::atomic<const char*> s_partition = nullptr;

// Whether the 1.x config partition holds nothing that is not in the shared nvs too. Write lock only.
static bool s_legacySettled = false;

const char* Config::StorageLabel()
{
  return s_partition;
}

#define CONFIG_LOCK_WRITE() ScopedLock lock__(&Config::Internal::WriteLock())

// Runs `read` until it gives a value, a few times: one failed read must not decide where the config is.
template<typename Fn>
static auto retryRead(Fn&& read) -> decltype(read())
{
  auto result = read();
  for (int attempt = 1; !result.has_value() && attempt < kReadAttempts; ++attempt) {
    vTaskDelay(kReadRetryDelay);
    result = read();
  }
  return result;
}

// Whether `partition` holds a filled store: true, false, or nullopt when NVS would not say (a failed open or read).
// A store marked by a newer firmware (a rollback) counts as filled: it is loaded best-effort, never refilled.
static std::optional<bool> hasSchema(const char* partition)
{
  return retryRead([&]() -> std::optional<bool> {
    auto handle    = Config::Nvs::Handle::OpenForLoad(partition, kRootNamespace);
    uint8_t schema = 0;
    if (!handle || !Config::Nvs::Load(*handle, kSchemaKey, schema, 0)) {
      return std::nullopt;
    }
    if (schema > kSchemaVersion) {
      OS_LOGW(TAG, "The config in %s has schema %u, newer than this firmware's %u; loading what this firmware knows", partition, schema, kSchemaVersion);
    }
    return schema >= kSchemaVersion;
  });
}

namespace {
  enum class LegacyKind : uint8_t {
    Unknown    = 0,  // no record: a store filled by a build that kept none
    None       = 1,  // there was no 1.x file; filled with the defaults
    Imported   = 2,  // filled from the file the fingerprint names, or preferred over it (prepareStore)
    Discarded  = 3,  // a factory reset: the user gave up whatever the file held, and the 1.x partition was erased
    Discarding = 4,  // the same, but the 1.x partition may not be erased yet: whatever is in it goes
  };

  struct LegacyRecord {
    LegacyKind kind = LegacyKind::Unknown;
    uint32_t size   = 0;
    uint64_t hash   = 0;

    [[nodiscard]] bool SameFile(const LegacyRecord& other) const { return size == other.size && hash == other.hash; }
  };

  // Stored little-endian, field by field
  constexpr std::size_t kLegacyRecordSize = 1 + 4 + 8;

  std::array<uint8_t, kLegacyRecordSize> encode(const LegacyRecord& record)
  {
    std::array<uint8_t, kLegacyRecordSize> out;
    out[0] = static_cast<uint8_t>(record.kind);
    for (std::size_t i = 0; i < 4; ++i) out[1 + i] = static_cast<uint8_t>(record.size >> (8 * i));
    for (std::size_t i = 0; i < 8; ++i) out[5 + i] = static_cast<uint8_t>(record.hash >> (8 * i));
    return out;
  }

  LegacyRecord fingerprint(LegacyKind kind, std::span<const uint8_t> file)
  {
    // FNV-1a: it only has to notice an edit, not withstand an attacker, who could write the store itself
    LegacyRecord record {.kind = kind, .size = static_cast<uint32_t>(file.size()), .hash = 0xcbf29ce484222325ULL};
    for (uint8_t byte : file) {
      record.hash = (record.hash ^ byte) * 0x100000001b3ULL;
    }
    return record;
  }

  enum class LegacyState : uint8_t {
    None,    // no 1.x config partition, or littlefs says it holds no config file
    Found,   // `blob` is the file
    Failed,  // it would not mount or read: there may well be a config in it
  };

  struct LegacyFile {
    LegacyState state = LegacyState::None;
    std::vector<uint8_t> blob;
  };

  enum class StoreState : uint8_t {
    Settled,   // filled, and the 1.x partition holds nothing newer: it can go
    Filled,    // filled, but the 1.x partition could not be checked against it: it must stay
    Unfilled,  // could not be filled or not even read: nothing may be saved to it
  };

  enum class Littlefs : uint8_t {
    Absent,
    Present,
    Unknown,  // the partition would not read
  };
}  // namespace

// Nullopt when it cannot be read; kind Unknown when there is none.
static std::optional<LegacyRecord> readRecord(const char* partition)
{
  return retryRead([&]() -> std::optional<LegacyRecord> {
    auto handle = Config::Nvs::Handle::OpenForLoad(partition, kRootNamespace);
    if (!handle) {
      return std::nullopt;
    }
    std::vector<uint8_t> blob;
    switch (handle->GetBlob(kLegacyKey, blob)) {
      case Config::Nvs::Result::Error:
        return std::nullopt;
      case Config::Nvs::Result::Missing:
        return LegacyRecord {};
      case Config::Nvs::Result::Found:
        break;
    }
    if (blob.size() != kLegacyRecordSize || blob[0] > static_cast<uint8_t>(LegacyKind::Discarding)) {
      return LegacyRecord {};
    }
    LegacyRecord record;
    record.kind = static_cast<LegacyKind>(blob[0]);
    for (std::size_t i = 0; i < 4; ++i) record.size |= static_cast<uint32_t>(blob[1 + i]) << (8 * i);
    for (std::size_t i = 0; i < 8; ++i) record.hash |= static_cast<uint64_t>(blob[5 + i]) << (8 * i);
    return record;
  });
}

// Marks `partition` filled: the record first and the schema, which is what counts, last. Read back.
static bool markFilled(const char* partition, const LegacyRecord& record)
{
  {
    auto handle = Config::Nvs::Handle::Open(partition, kRootNamespace, true);
    if (!handle || !handle->SetBlob(kLegacyKey, encode(record)) || !handle->Commit() || !handle->SetU8(kSchemaKey, kSchemaVersion) || !handle->Commit()) {
      return false;
    }
  }
  const auto stored = readRecord(partition);
  return hasSchema(partition) == true && stored && stored->kind == record.kind && stored->SameFile(record);
}

static bool unmark(const char* partition)
{
  auto handle = Config::Nvs::Handle::Open(partition, kRootNamespace, true);
  return handle && handle->Erase(kSchemaKey) && handle->Commit();
}

// Every namespace the config owns: the store's own and each section's.
static std::vector<const char*> allNamespaces()
{
  std::vector<const char*> namespaces {kRootNamespace};
  for (auto* section = Config::SectionBase::First(); section != nullptr; section = section->Next()) {
    for (const char* ns : section->Info().namespaces) {
      namespaces.push_back(ns);
    }
  }
  return namespaces;
}

static const esp_partition_t* findNvs(const char* label)
{
  return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, label);
}

static const esp_partition_t* findLegacyPartition()
{
  return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, kLegacyPartitionLabel);
}

// ---------------------------------------------------------------------------
// The 1.x littlefs
// ---------------------------------------------------------------------------

static constexpr uint32_t kLfsBlockSize   = 0x1000;
static constexpr uint32_t kLfsMagicOffset = 8;
static constexpr uint32_t kLfsMagicBlocks = 2;
static constexpr char kLfsMagic[]         = {'l', 'i', 't', 't', 'l', 'e', 'f', 's'};

// The 2.x cfg is the 1.x littlefs `config` partition retyped in place, so on the first boot after the table rewrite it
// still holds that littlefs, and NVS must never try to make sense of it. littlefs names itself in the superblock entry
// at the start of either of its first two blocks (revision count, tag, then "littlefs").
static Littlefs findLittlefs(const esp_partition_t* partition)
{
  bool readable = true;
  for (uint32_t block = 0; block < kLfsMagicBlocks && (block + 1) * kLfsBlockSize <= partition->size; ++block) {
    const auto found = retryRead([&]() -> std::optional<bool> {
      char magic[sizeof(kLfsMagic)];
      if (esp_partition_read(partition, block * kLfsBlockSize + kLfsMagicOffset, magic, sizeof(magic)) != ESP_OK) {
        return std::nullopt;
      }
      return memcmp(magic, kLfsMagic, sizeof(kLfsMagic)) == 0;
    });
    if (found == true) {
      return Littlefs::Present;
    }
    readable &= found.has_value();
  }
  return readable ? Littlefs::Absent : Littlefs::Unknown;
}

// Erased from the end, so the blocks that name the littlefs go last: an erase cut short is found again on the next boot
// instead of leaving the file's block (WiFi passwords, the hub token) behind.
static bool eraseLittlefs(const esp_partition_t* partition)
{
  OS_LOGI(TAG, "Partition %s still holds the 1.x littlefs; erasing it", partition->label);
  // Of the two, the one that carries the name last, should only one of them do
  bool nameInFirst = true;
  char magic[sizeof(kLfsMagic)];
  if (esp_partition_read(partition, kLfsMagicOffset, magic, sizeof(magic)) != ESP_OK) {
    return false;
  }
  nameInFirst = memcmp(magic, kLfsMagic, sizeof(kLfsMagic)) == 0;

  auto eraseBlock = [&](uint32_t block) {
    if (esp_partition_erase_range(partition, block * kLfsBlockSize, kLfsBlockSize) != ESP_OK) {
      OS_LOGE(TAG, "Failed to erase block %u of partition %s", static_cast<unsigned>(block), partition->label);
      return false;
    }
    return true;
  };
  for (uint32_t block = partition->size / kLfsBlockSize; block-- > kLfsMagicBlocks;) {
    if (!eraseBlock(block)) {
      return false;
    }
  }
  return eraseBlock(nameInFirst ? 1 : 0) && eraseBlock(nameInFirst ? 0 : 1);
}

// The config file a 1.x hub left in `partition` (null: there is no such partition).
static LegacyFile readLegacyFile(const esp_partition_t* partition)
{
  LegacyFile file;
  if (partition == nullptr) {
    return file;
  }
  for (int attempt = 0; attempt < kReadAttempts; ++attempt) {
    if (attempt > 0) {
      vTaskDelay(kReadRetryDelay);
    }
    // Read-only and never formatted: the file must survive a rollback to 1.x
    LfsPartition fs;
    if (!fs.mount(partition, /*writable=*/false, /*formatOnFail=*/false)) {
      continue;
    }
    const auto result = fs.readFile(kLegacyFilePath, file.blob);
    fs.unmount();
    if (result == LfsPartition::ReadResult::Ok) {
      file.state = LegacyState::Found;
      return file;
    }
    if (result == LfsPartition::ReadResult::NotFound) {
      return file;
    }
  }
  OS_LOGE(TAG, "The 1.x config partition does not read; leaving it as it is");
  file.state = LegacyState::Failed;
  return file;
}

// ---------------------------------------------------------------------------
// Filling and loading
// ---------------------------------------------------------------------------

// Requires the write lock. Stages `root` in every section; on success commits each (every key when `full`).
static bool applyDocument(JSON::JsonView root, const char* partition, bool full)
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
    if (!section->CommitStaged(partition, full)) {
      OS_LOGE(TAG, "Failed to save the %s config", section->Info().name);
      ok = false;
    }
  }
  return ok;
}

// Fills the unmarked store in `partition` with `document` (null: every section's defaults) and marks it, only once
// every section is on flash as the hub runs it. After a failure it is unmarked, and filled again on the next boot.
static bool fillStore(const char* partition, const std::string* document, const LegacyRecord& record)
{
  bool written = true;
  if (document != nullptr) {
    JSON::JsonDocument doc;
    written = doc.parse(*document) && applyDocument(doc.root(), partition, true);
  } else {
    OS_LOGW(TAG, "No stored config, writing the defaults");
    for (auto* section = Config::SectionBase::First(); section != nullptr; section = section->Next()) {
      written &= section->Reset(partition);
    }
  }

  // Read back: what the hub runs with must be what is on flash, as every later save assumes
  for (auto* section = Config::SectionBase::First(); written && section != nullptr; section = section->Next()) {
    if (!section->VerifyStored(partition)) {
      OS_LOGE(TAG, "The %s config does not read back as written to %s", section->Info().name, partition);
      written = false;
    }
  }
  if (!written || !markFilled(partition, record)) {
    OS_LOGE(TAG, "Failed to fill the config store in %s; it will be filled again on the next boot", partition);
    // The marker may have landed and only its read-back failed
    (void)unmark(partition);
    return false;
  }
  return true;
}

// Erases the 1.x partition a factory reset gave up, and records in the store in `partition` that it is gone. The record
// says so only afterwards, so a reset cut short is finished on the next boot: what an erase leaves half done may be an
// older revision of the file, or its passwords in a partition that no longer mounts.
static bool finishDiscarding(const char* partition, const esp_partition_t* legacyPartition)
{
  if (legacyPartition != nullptr && esp_partition_erase_range(legacyPartition, 0, legacyPartition->size) != ESP_OK) {
    OS_LOGE(TAG, "Failed to erase the 1.x config partition after a factory reset");
    return false;
  }
  return markFilled(partition, {.kind = LegacyKind::Discarded});
}

// Whether nothing was written to `partition` since it was erased. False when it does not read.
static bool isBlank(const esp_partition_t* partition)
{
  std::array<uint8_t, 256> chunk;
  for (std::size_t offset = 0; offset < partition->size; offset += chunk.size()) {
    if (esp_partition_read(partition, offset, chunk.data(), chunk.size()) != ESP_OK || !std::ranges::all_of(chunk, [](uint8_t byte) { return byte == 0xFF; })) {
      return false;
    }
  }
  return true;
}

// Whether the filled store in `partition` holds nothing but the defaults. Leaves the sections on them, unloaded.
static bool holdsDefaults(const char* partition)
{
  bool same = true;
  for (auto* section = Config::SectionBase::First(); section != nullptr; section = section->Next()) {
    (void)section->Reset(nullptr);
    same = same && section->VerifyStored(partition);
  }
  return same;
}

// Makes sure `partition` holds the config, importing the 1.x file in `legacyPartition` when that is what the hub ran
// last. `retyped`: legacyPartition is the 1.x partition after the table rewrite, which no 1.x firmware can have written
// to since.
static StoreState prepareStore(const char* partition, const esp_partition_t* legacyPartition, bool retyped)
{
  const auto filled = hasSchema(partition);
  const auto record = readRecord(partition);
  if (!filled || !record) {
    OS_LOGE(TAG, "Cannot tell what the config store in %s holds; leaving it as it is", partition);
    return StoreState::Unfilled;
  }
  if (*filled && retyped && record->kind != LegacyKind::Unknown) {
    return StoreState::Settled;  // checked against the file right before the table was rewritten
  }

  if (*filled && record->kind == LegacyKind::Discarding) {
    return finishDiscarding(partition, legacyPartition) ? StoreState::Settled : StoreState::Filled;
  }

  const LegacyFile file = readLegacyFile(legacyPartition);
  if (file.state == LegacyState::None) {
    const LegacyRecord none {.kind = LegacyKind::None};
    if (!*filled) {
      return fillStore(partition, nullptr, none) ? StoreState::Settled : StoreState::Unfilled;
    }
    // Filled by a build that kept no record: with no file there is nothing it could have missed
    return record->kind != LegacyKind::Unknown || markFilled(partition, none) ? StoreState::Settled : StoreState::Filled;
  }
  if (file.state == LegacyState::Failed) {
    if (!*filled) {
      return StoreState::Unfilled;
    }
    // A factory reset leaves it blank, which does not mount. When it is not blank, 1.x wrote to it since.
    if (!isBlank(legacyPartition)) {
      return StoreState::Filled;
    }
    // NVS can lose the record to a power cut while it is replaced, right after that erase
    return record->kind != LegacyKind::Unknown || markFilled(partition, {.kind = LegacyKind::Discarded}) ? StoreState::Settled : StoreState::Filled;
  }

  const LegacyRecord current = fingerprint(LegacyKind::Imported, file.blob);
  if (*filled && record->kind != LegacyKind::Unknown && record->SameFile(current)) {
    return StoreState::Settled;
  }

  // The store was never filled, or its file is not the one it was filled from
  const auto document = Config::HubConfigToJSON(file.blob, Config::BadStrings::Drop);
  if (!document) {
    OS_LOGE(TAG, "The 1.x config file (%zu bytes) is not a valid config; leaving it as it is", file.blob.size());
    return *filled ? StoreState::Filled : StoreState::Unfilled;
  }
  if (*filled && record->kind == LegacyKind::Unknown && !holdsDefaults(partition)) {
    // Filled by an early 2.x build, which imported the file once and kept no record of it. Nothing says which of the two
    // is newer, but the store is what the hub has been running on, and importing would undo every change made since. The
    // file is recorded as seen, so an edit made on 1.x from here on is noticed. A store of plain defaults has nothing to
    // lose: those builds also wrote one when the file did not read.
    OS_LOGW(TAG, "Keeping the config in %s over the 1.x file, which it has no record of", partition);
    return markFilled(partition, current) ? StoreState::Settled : StoreState::Filled;
  }
  if (*filled && !unmark(partition)) {
    return StoreState::Filled;
  }
  OS_LOGI(TAG, "Importing the 1.x config (%zu bytes)", file.blob.size());
  return fillStore(partition, &*document, current) ? StoreState::Settled : StoreState::Unfilled;
}

// Loads every section from `partition`. False when one does not load; it then runs on its defaults, and flash is left
// alone: erasing it would take every key with it (all WiFi networks).
static bool loadSections(const char* partition)
{
  bool ok = true;
  for (auto* section = Config::SectionBase::First(); section != nullptr; section = section->Next()) {
    if (!section->Load(partition)) {
      OS_LOGE(TAG, "Failed to load the %s config from %s, running it on the defaults", section->Info().name, partition);
      ok = false;
    }
  }
  return ok;
}

// ---------------------------------------------------------------------------
// The move from the shared nvs into cfg
// ---------------------------------------------------------------------------

static bool setPurgePending(bool pending)
{
  auto handle = Config::Nvs::Handle::Open(kPartitionCfg, kMigrationNamespace, true);
  return handle && (pending ? handle->SetU8(kPurgeKey, 1) : handle->Erase(kPurgeKey)) && handle->Commit();
}

// Copies the config from the shared `nvs` into an unmarked `cfg` and compares it. The schema marker (`root`) is copied
// last, so a power cut mid-copy leaves `cfg` unmarked and the copy is redone.
static bool copySharedIntoCfg()
{
  const auto namespaces = allNamespaces();  // kRootNamespace first, so walked backwards

  bool ok = true;
  for (const char* ns : namespaces) {
    ok = ok && Config::Nvs::EraseNamespace(kPartitionCfg, ns);  // what an earlier copy cut short left
  }
  ok = ok && setPurgePending(true);
  for (std::size_t i = namespaces.size(); ok && i-- > 0;) {
    ok = Config::Nvs::CopyNamespace(kPartitionShared, kPartitionCfg, namespaces[i]) && Config::Nvs::NamespacesEqual(kPartitionShared, kPartitionCfg, namespaces[i]);
  }
  if (!ok) {
    OS_LOGE(TAG, "Failed to copy the config into cfg; it stays in the shared nvs partition");
    // `root` with the marker first: without it the rest is only leftovers
    for (const char* ns : namespaces) {
      (void)Config::Nvs::EraseNamespace(kPartitionCfg, ns);
    }
    return false;
  }
  OS_LOGI(TAG, "Moved the config from the shared nvs partition into cfg");
  return true;
}

// Once cfg is the store, wipes the copy the move left in the shared `nvs`. The whole partition, since a deleted NVS
// entry keeps its value (WiFi passwords, the hub token) on flash; everything else in there regenerates.
static void purgeShared()
{
  uint8_t pending = 0;
  {
    auto handle = Config::Nvs::Handle::OpenForLoad(kPartitionCfg, kMigrationNamespace);
    if (!handle || !Config::Nvs::Load(*handle, kPurgeKey, pending, 0)) {
      return;
    }
  }
  if (pending == 0 && hasSchema(kPartitionShared) != true) {
    return;
  }
  // The mark stays until the wipe is through, so one cut short is redone
  if (setPurgePending(true) && Config::Nvs::WipePartition(kPartitionShared) && setPurgePending(false)) {
    OS_LOGI(TAG, "Removed the config copy from the shared nvs partition");
  }
}

// ---------------------------------------------------------------------------
// Picking the store
// ---------------------------------------------------------------------------

// Each of these returns the partition the config is in, with every section loaded from it, or null when the hub has to
// run on defaults in RAM: flash is then left exactly as it is, for the next boot to try again.

static const char* openStoreIn(const char* partition, StoreState state)
{
  if (state == StoreState::Unfilled) {
    return nullptr;
  }
  s_legacySettled = state == StoreState::Settled;
  (void)loadSections(partition);
  return partition;
}

// The 1.x layout: the config stays in the shared nvs until the table is rewritten.
static const char* openOnLegacyLayout()
{
  if (findNvs(kPartitionShared) == nullptr || !Config::Nvs::InitPartition(kPartitionShared, false)) {
    return nullptr;
  }
  OS_LOGW(TAG, "No cfg partition (1.x partition layout): the config is kept in the shared nvs partition until the layout is migrated");
  return openStoreIn(kPartitionShared, prepareStore(kPartitionShared, findLegacyPartition(), false));
}

static const char* openCfg(const esp_partition_t* cfg)
{
  const bool sharedExists = findNvs(kPartitionShared) != nullptr;

  const Littlefs littlefs = findLittlefs(cfg);
  if (littlefs == Littlefs::Unknown) {
    OS_LOGE(TAG, "The cfg partition does not read");
    return nullptr;
  }
  if (littlefs == Littlefs::Present) {
    // The first boot after the table rewrite. The littlefs may be the only copy of the config: it goes only once the
    // shared nvs is known to hold it.
    if (!sharedExists || !Config::Nvs::InitPartition(kPartitionShared, false)) {
      return nullptr;
    }
    const StoreState state = prepareStore(kPartitionShared, cfg, true);
    if (state != StoreState::Settled) {
      return openStoreIn(kPartitionShared, state);
    }
    if (!eraseLittlefs(cfg) || !Config::Nvs::InitPartition(kPartitionCfg, false)) {
      return openStoreIn(kPartitionShared, StoreState::Filled);
    }
  } else if (!Config::Nvs::InitPartition(kPartitionCfg, false)) {
    // Never the shared nvs instead: what is saved there is discarded once cfg opens again
    OS_LOGE(TAG, "The cfg partition is unusable");
    return nullptr;
  }

  const std::optional<bool> filled = hasSchema(kPartitionCfg);
  if (!filled) {
    OS_LOGE(TAG, "Cannot tell whether cfg holds the config; leaving it as it is");
    return nullptr;
  }
  if (!*filled) {
    std::optional<bool> sharedFilled = false;
    if (sharedExists) {
      sharedFilled = Config::Nvs::InitPartition(kPartitionShared, false) ? hasSchema(kPartitionShared) : std::nullopt;
    }
    if (!sharedFilled) {
      OS_LOGE(TAG, "Cannot tell whether the shared nvs partition holds the config; leaving both partitions as they are");
      return nullptr;
    }
    if (!*sharedFilled) {
      return openStoreIn(kPartitionCfg, prepareStore(kPartitionCfg, findLegacyPartition(), false));
    }
    if (!copySharedIntoCfg()) {
      return openStoreIn(kPartitionShared, StoreState::Filled);
    }
  }

  // With everything loaded from cfg, whatever is wrong with the shared nvs, it holds nothing that does not regenerate
  if (loadSections(kPartitionCfg) && sharedExists && Config::Nvs::InitPartition(kPartitionShared, true)) {
    purgeShared();
  }
  return kPartitionCfg;
}

// The sections as they run without a store
static void runOnDefaults()
{
  for (auto* section = Config::SectionBase::First(); section != nullptr; section = section->Next()) {
    (void)section->Reset(nullptr);
  }
}

void Config::Init()
{
  CONFIG_LOCK_WRITE();

  s_partition     = nullptr;
  s_legacySettled = false;

  const esp_partition_t* cfg = findNvs(kPartitionCfg);
  const char* partition      = cfg != nullptr ? openCfg(cfg) : openOnLegacyLayout();
  if (partition != nullptr) {
    OS_LOGI(TAG, "The config is in %s", partition);
  } else {
    runOnDefaults();
    OS_LOGE(TAG, "No usable config store; running on defaults in RAM, nothing can be saved");
  }
  s_partition = partition;

  // ESP-IDF keeps its PHY calibration there, and does without when it is not up. Never erased for that.
  if (findNvs(kPartitionShared) != nullptr) {
    (void)Nvs::InitPartition(kPartitionShared, false);
  }
}

static bool allPersisted()
{
  for (auto* section = Config::SectionBase::First(); section != nullptr; section = section->Next()) {
    if (!section->IsPersisted()) {
      return false;
    }
  }
  return true;
}

bool Config::IsMigrationComplete()
{
  CONFIG_LOCK_WRITE();
  const char* partition = s_partition;
  return partition != nullptr && std::strcmp(partition, kPartitionCfg) == 0 && allPersisted() && hasSchema(kPartitionCfg) == true;
}

bool Config::Internal::IsLegacyPartitionDisposable()
{
  const char* partition = s_partition;
  if (partition == nullptr || std::strcmp(partition, kPartitionShared) != 0 || !s_legacySettled || !allPersisted() || !Nvs::IsReadable(kPartitionShared) || hasSchema(kPartitionShared) != true) {
    return false;
  }
  const auto record = readRecord(kPartitionShared);
  return record && record->kind != LegacyKind::Unknown && record->kind != LegacyKind::Discarding;
}

bool Config::FactoryReset()
{
  CONFIG_LOCK_WRITE();

  const bool hasCfg    = findNvs(kPartitionCfg) != nullptr;
  const bool hasShared = findNvs(kPartitionShared) != nullptr;
  const char* target   = hasCfg ? kPartitionCfg : hasShared ? kPartitionShared : nullptr;
  s_partition          = nullptr;
  s_legacySettled      = false;

  // Recorded before the 1.x file is erased, so that a reset cut short does not bring it back
  const esp_partition_t* legacy = hasCfg ? nullptr : findLegacyPartition();
  const LegacyRecord record {.kind = legacy != nullptr ? LegacyKind::Discarding : LegacyKind::Discarded};

  // The whole partition, not key by key: a deleted NVS entry keeps its value on flash
  bool ok = target != nullptr && Nvs::WipePartition(target);
  if (ok && hasCfg && hasShared) {
    ok = setPurgePending(true);
  }
  if (!ok || !fillStore(target, nullptr, record)) {
    runOnDefaults();
    OS_LOGE(TAG, "Failed to reset the config; settings may still be on flash");
    return false;
  }
  s_partition = target;

  // The other copies there may be: the shared nvs before or during the move, the 1.x file before the table rewrite
  if (hasCfg && hasShared) {
    ok = Nvs::WipePartition(kPartitionShared) && setPurgePending(false);
  }
  if (legacy != nullptr) {
    ok = finishDiscarding(target, legacy);
  }
  s_legacySettled = ok;
  if (!ok) {
    OS_LOGE(TAG, "The config is reset, but an old copy of it could not be erased");
    return false;
  }

  OS_LOGI(TAG, "Factory reset complete");
  return true;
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
    OS_LOGE(TAG, "The config holds text that is not valid UTF-8; it has no JSON form");
  }
  return json;
}

// Whether a JSON text holds a NUL, raw or escaped. NVS strings cannot store one, and finding that out while saving
// would leave the sections saved before it changed.
static bool containsNul(std::string_view json)
{
  for (std::size_t i = 0; i < json.size(); ++i) {
    if (json[i] == '\0') {
      return true;
    }
    if (json[i] == '\\') {
      ++i;  // on to what is escaped, so that an escaped backslash is not taken for the start of another escape
      if (json.substr(i).starts_with("u0000")) {
        return true;
      }
    }
  }
  return false;
}

bool Config::SaveFromJSON(std::string_view json)
{
  JSON::JsonDocument doc;
  if (!doc.parse(json)) {
    OS_LOGE(TAG, "Failed to parse JSON");
    return false;
  }

  if (containsNul(json)) {
    OS_LOGE(TAG, "The config holds a string with a NUL in it");
    return false;
  }

  CONFIG_LOCK_WRITE();
  const char* partition = s_partition;
  if (partition == nullptr) {
    OS_LOGE(TAG, "There is no usable config store to save to");
    return false;
  }
  return applyDocument(doc.root(), partition, false);
}
