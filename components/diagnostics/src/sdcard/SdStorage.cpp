#include <freertos/FreeRTOS.h>

#include "diagnostics/SdCard.h"

const char* const TAG = "SdStorage";

#include "BoardDescriptor.h"
#include "Coredump.h"
#include "Internal.h"
#include "Logging.h"
#include "OpenShock.h"
#include "sdcard/SdHostCard.h"
#include "sdcard/SdLayout.h"
#include "SimpleMutex.h"
#include "Temporal.h"
#include "util/HexUtils.h"
#include "util/TaskUtils.h"

#include <driver/gpio.h>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#include <esp_mac.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <esp_system.h>
#include <freertos/ringbuf.h>
#include <freertos/semphr.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>
#include <string_view>

using namespace OpenShock;
using namespace OpenShock::Diagnostics;
using namespace OpenShock::Diagnostics::SdCard;

static constexpr std::size_t kBufferBlocks     = 8;     // 4 KiB of blocks per flush
static constexpr int64_t kFlushIntervalMs      = 2000;  // Oldest unflushed record waits at most this long
static constexpr TickType_t kPollTicks         = pdMS_TO_TICKS(50);
static constexpr int64_t kDebounceMs           = 50;
static constexpr int64_t kTimeSyncIntervalMs   = 6LL * 60 * 60 * 1000;
static constexpr int64_t kShutdownFlushMs      = 200;
static constexpr int64_t kShutdownDrainMs      = 100;     // Of those, spent on queued records before the final write
static constexpr int64_t kEjectTimeoutMs       = 5000;
static constexpr int64_t kFormatTimeoutMs      = 60'000;  // Takes seconds; bounded for a card that answers every command late
static constexpr uint32_t kScanReadsPerDelay   = 32;
static constexpr std::size_t kCopyScratchSize  = 4096;
static constexpr std::size_t kMaxQueuedMessage = kBlockPayloadSize;

// A queued record: this header, then the tag, then the message (Log) or a QueuedTimeSync (TimeSync).
enum class QueuedKind : uint8_t {
  Log,
  TimeSync,
};
struct QueuedHeader {
  uint64_t uptimeMs;
  QueuedKind kind;
  uint8_t level;
  uint8_t tagLen;
  uint8_t reserved;
};
struct QueuedTimeSync {
  int64_t unixUs;
  uint8_t source;
};

enum Request : uint32_t {
  RequestNone   = 0,
  RequestFormat = 1,
  RequestEject  = 2,
  RequestFlush  = 3,
};

static RingbufHandle_t s_queue = nullptr;
static TaskHandle_t s_task     = nullptr;
static std::atomic<State> s_state {State::Disabled};
static std::atomic<uint32_t> s_droppedRecords {0};  // Since the last Dropped record
static std::atomic<uint32_t> s_droppedBytes {0};
static std::atomic<uint32_t> s_droppedRecordsTotal {0};
static std::atomic<uint32_t> s_droppedBytesTotal {0};

// Requests and completions carry an ID, so that a completion that comes after its request timed out is not taken for that
// of the next one.
static SemaphoreHandle_t s_requestMutex = nullptr;     // One request at a time
static SemaphoreHandle_t s_requestDone  = nullptr;
static uint32_t s_lastRequestId         = 0;           // Guarded by s_requestMutex
static std::atomic<uint32_t> s_request {RequestNone};  // ID << 8 | Request; RequestNone once the task took it
static std::atomic<uint32_t> s_completion {0};         // ID << 8 | result

// What GetInfo() hands out. The storage task publishes it; the fields it comes from are not safe to read elsewhere.
static SimpleMutex s_infoMutex;
static SdCard::Info s_info {};

// Owned by the storage task.
static SdHostCard s_card;
static LogBlock s_blocks[kBufferBlocks];
static LogRing s_ring(s_blocks);
static DumpStore s_dumps;
static Geometry s_geometry {};
static CardId s_cardId {};                               // Of the mounted card
static MountReason s_mountReason   = MountReason::Boot;  // Of the current insertion
static bool s_mountedThisBoot      = false;              // A BOOT record has gone to some card this boot
static uint32_t s_lastEpoch        = 0;                  // Card mounted last, and the boot counter it used
static uint32_t s_lastBoot         = 0;
static bool s_haveTime             = false;              // Last TIME_SYNC, to repeat it every 6 hours and after a mount
static int64_t s_syncUnixUs        = 0;
static int64_t s_syncUptimeMs      = 0;
static int64_t s_lastSyncWrittenMs = 0;
static bool s_cardPresent          = false;  // Debounced card detect

static bool readCardDetect()
{
  int level = gpio_get_level(static_cast<gpio_num_t>(CONFIG_OPENSHOCK_DIAG_SDCARD_CD_GPIO));
#if CONFIG_OPENSHOCK_DIAG_SDCARD_CD_ACTIVE_LOW
  return level == 0;
#else
  return level != 0;
#endif
}

static void publishInfo()
{
  Info info {
    .state          = s_state.load(),
    .cardSectors    = s_card.SectorCount(),
    .epoch          = s_geometry.epoch,
    .nextSeq        = s_ring.NextSeq(),
    .boot           = s_ring.Boot(),
    .droppedRecords = 0,  // Filled in by GetInfo()
    .droppedBytes   = 0,
    .nextDumpSeq    = s_dumps.NextSeq(),
  };
  ScopedLock lock(&s_infoMutex);
  s_info = info;
}

static void setState(State state)
{
  s_state.store(state);
  publishInfo();
}

bool Detail::SdCardConfigured()
{
  return s_state.load() != State::Disabled;
}

const char* SdCard::StateName(State state)
{
  switch (state) {
    case State::Disabled:
      return "disabled";
    case State::NoCard:
      return "no card";
    case State::Unusable:
      return "unusable";
    case State::NeedsFormat:
      return "needs formatting";
    case State::Recovering:
      return "recovering";
    case State::Mounted:
      return "mounted";
    case State::Ejected:
      return "safe to remove";
    case State::Failed:
      return "failed";
  }
  return "unknown";
}

// ---------------------------------------------------------------------------------------------------------------------
// Producers: never block, drop and count when the queue is full.

static void countDrops(uint32_t records, std::size_t bytes)
{
  s_droppedRecords.fetch_add(records, std::memory_order_relaxed);
  s_droppedBytes.fetch_add(static_cast<uint32_t>(bytes), std::memory_order_relaxed);
  s_droppedRecordsTotal.fetch_add(records, std::memory_order_relaxed);
  s_droppedBytesTotal.fetch_add(static_cast<uint32_t>(bytes), std::memory_order_relaxed);
}

// Puts back counts that a Dropped record was to report. They are in the totals already.
static void restoreDrops(uint32_t records, uint32_t bytes)
{
  s_droppedRecords.fetch_add(records, std::memory_order_relaxed);
  s_droppedBytes.fetch_add(bytes, std::memory_order_relaxed);
}

void Detail::SdCardEnqueueLog(char level, const char* tag, std::size_t tagLen, const char* message, std::size_t len)
{
  if (s_queue == nullptr) {
    return;
  }

  tagLen         = std::min<std::size_t>(tagLen, 32);
  len            = std::min(len, kMaxQueuedMessage);
  std::size_t sz = sizeof(QueuedHeader) + tagLen + len;

  // Acquire/complete writes straight into the queue, so the logging task needs no copy on its stack.
  void* slot = nullptr;
  if (xRingbufferSendAcquire(s_queue, &slot, sz, 0) != pdTRUE || slot == nullptr) {
    countDrops(1, sz);
    return;
  }

  QueuedHeader header {
    .uptimeMs = static_cast<uint64_t>(OpenShock::millis()),
    .kind     = QueuedKind::Log,
    .level    = Detail::CardLevel(level),
    .tagLen   = static_cast<uint8_t>(tagLen),
    .reserved = 0,
  };
  auto* bytes = static_cast<uint8_t*>(slot);
  std::memcpy(bytes, &header, sizeof(header));
  std::memcpy(bytes + sizeof(header), tag, tagLen);
  std::memcpy(bytes + sizeof(header) + tagLen, message, len);
  xRingbufferSendComplete(s_queue, slot);
}

void SdCard::RecordTimeSync(int64_t unixUs, TimeSource source)
{
  if (s_queue == nullptr) {
    return;
  }

  uint8_t item[sizeof(QueuedHeader) + sizeof(QueuedTimeSync)] = {};
  QueuedHeader header {.uptimeMs = static_cast<uint64_t>(OpenShock::millis()), .kind = QueuedKind::TimeSync, .level = 0, .tagLen = 0, .reserved = 0};
  QueuedTimeSync sync {.unixUs = unixUs, .source = static_cast<uint8_t>(source)};
  std::memcpy(item, &header, sizeof(header));
  std::memcpy(item + sizeof(header), &sync, sizeof(sync));
  if (xRingbufferSend(s_queue, item, sizeof(item), 0) != pdTRUE) {
    countDrops(1, sizeof(item));
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Writer (storage task only)

// Stops writing. What the block buffer still held is lost, and counted.
static void closeStores()
{
  const UnwrittenRecords lost = s_ring.Unwritten();
  countDrops(lost.records, lost.bytes);
  restoreDrops(lost.reportedRecords, lost.reportedBytes);
  s_ring.Close();
  s_dumps.Close();
}

static void shutDownCard(State state)
{
  closeStores();
  s_card.Deinit();
  setState(state);
}

// The card is gone, or not the one it was. Whatever is in the slot goes through a full insertion, even if card detect
// never got to show the change.
static void forgetCard()
{
  shutDownCard(State::NoCard);
  s_cardPresent = false;
}

// Writes the ring's buffered blocks. On failure: reinitialise the card once and retry, if it is still the same card; a
// second failure marks the card failed and stops the writer until it is reinserted.
static bool flushRing()
{
  if (!s_ring.IsOpen()) {
    return false;
  }

  auto reconnect = [] {
    OS_LOGW(TAG, "SD card write failed, reinitialising the card and retrying");
    return readCardDetect() && s_card.Init();
  };
  switch (FlushOrReconnect(s_ring, s_card, s_geometry, s_cardId, reconnect)) {
    case FlushResult::Ok:
      return true;
    case FlushResult::DifferentCard:
      OS_LOGW(TAG, "The SD card was swapped");
      forgetCard();
      return false;
    case FlushResult::Failed:
      break;
  }

  if (!readCardDetect()) {
    OS_LOGW(TAG, "SD card removed while writing to it");
    forgetCard();
    return false;
  }
  OS_LOGE(TAG, "SD card write failed again, giving up on the card until it is reinserted");
  shutDownCard(State::Failed);
  return false;
}

// Adds a record, flushing first when the block buffer is full.
template<typename AddFn>
static bool addRecord(AddFn add)
{
  if (!s_ring.IsOpen()) {
    return false;
  }
  if (add()) {
    return true;
  }
  return flushRing() && add();
}

static void addDroppedIfAny(uint64_t uptimeMs)
{
  uint32_t records = s_droppedRecords.exchange(0, std::memory_order_relaxed);
  uint32_t bytes   = s_droppedBytes.exchange(0, std::memory_order_relaxed);
  if (records == 0) {
    return;
  }

  uint8_t data[8];
  std::memcpy(data, &records, 4);
  std::memcpy(data + 4, &bytes, 4);
  if (!addRecord([&] { return s_ring.Add(RecordType::Dropped, data, uptimeMs); })) {
    restoreDrops(records, bytes);
  }
}

static bool addTimeSync(int64_t unixUs, TimeSource source, uint64_t uptimeMs)
{
  if (!addRecord([&] { return s_ring.AddTimeSync(unixUs, source, uptimeMs); })) {
    return false;
  }
  s_lastSyncWrittenMs = static_cast<int64_t>(uptimeMs);
  return true;
}

static void addBootRecord(uint64_t uptimeMs)
{
  uint8_t data[kBlockPayloadSize];
  std::size_t len = 0;

  const esp_partition_t* running = esp_ota_get_running_partition();
  data[len++]                    = static_cast<uint8_t>(esp_reset_reason());
  data[len++]                    = running != nullptr && running->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN ? static_cast<uint8_t>(running->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN) : 0xFF;
  data[len++]                    = 0;
  data[len++]                    = 0;
  esp_efuse_mac_get_default(data + len);
  len += 6;

  auto putString = [&](std::string_view s) {
    s           = s.substr(0, std::min<std::size_t>(s.size(), 64));
    data[len++] = static_cast<uint8_t>(s.size());
    std::memcpy(data + len, s.data(), s.size());
    len += s.size();
  };
  putString(Constants::FW_VERSION);
  putString(Board::Name());
  putString(OPENSHOCK_FW_CHIP);  // The build variant id isn't known to the firmware; the chip names the compile
  putString(esp_get_idf_version());

  addRecord([&] { return s_ring.Add(RecordType::Boot, std::span<const uint8_t>(data, len), uptimeMs); });
}

static void addDumpStored(const SlotHeader& header, uint64_t uptimeMs)
{
  uint8_t data[24] = {};
  uint32_t slot    = static_cast<uint32_t>(header.seq % kSlotCount);
  std::memcpy(data, &header.seq, 8);
  std::memcpy(data + 8, &slot, 4);
  std::memcpy(data + 12, &header.objectType, 2);
  std::memcpy(data + 16, &header.size, 4);
  std::memcpy(data + 20, &header.originBoot, 4);
  addRecord([&] { return s_ring.Add(RecordType::DumpStored, data, uptimeMs); });
}

// Steps 1-8 of "Storing a coredump" in docs/SDCARD.md.
static void copyCoredump()
{
  Detail::LockCoredump();

  auto image = Coredump::Find();
  if (!image) {
    Detail::UnlockCoredump();
    return;
  }
  if (image->size > kSlotDataBytes) {
    Detail::UnlockCoredump();
    OS_LOGE(TAG, "Crash dump of %zu bytes does not fit a slot", image->size);
    return;
  }

  SlotHeader header {};
  header.storedBoot     = s_ring.Boot();
  header.originBoot     = s_ring.Boot() > 0 ? s_ring.Boot() - 1 : 0;
  header.objectType     = kObjectCoredump;
  header.resetReason    = static_cast<uint8_t>(esp_reset_reason());
  header.storedUptimeMs = static_cast<uint64_t>(OpenShock::millis());
  std::string_view fw   = Constants::FW_VERSION;
  std::memcpy(header.storedFwVersion, fw.data(), std::min(fw.size(), sizeof(header.storedFwVersion) - 1));
  std::memcpy(header.board, Board::Name().data(), std::min(Board::Name().size(), sizeof(header.board) - 1));
  if (auto summary = Coredump::GetSummary()) {
    for (std::size_t i = 0; i + 1 < summary->elfSha256.size() && i / 2 < sizeof(header.appElfSha256); i += 2) {
      auto byte = HexUtils::TryParseHexPair(summary->elfSha256[i], summary->elfSha256[i + 1]);
      if (!byte) {
        break;
      }
      header.appElfSha256[i / 2] = *byte;
    }
    header.excPc = summary->excPc;
    std::memcpy(header.excTask, summary->excTask, sizeof(header.excTask));
  }

  auto reader = [&image](uint32_t offset, uint8_t* out, std::size_t len) {
    return Coredump::Read(*image, offset, out, len);
  };

  uint8_t* scratch = static_cast<uint8_t*>(heap_caps_malloc(kCopyScratchSize, MALLOC_CAP_INTERNAL));
  if (scratch == nullptr) {
    Detail::UnlockCoredump();
    OS_LOGE(TAG, "Out of memory copying the crash dump");
    return;
  }

  std::optional<SlotHeader> stored;
  const std::span<uint8_t> buffer(scratch, kCopyScratchSize);
  const uint32_t size = static_cast<uint32_t>(image->size);
  auto crc            = DumpStore::Checksum(size, reader, buffer);
  if (crc && s_dumps.HeadHolds(size, *crc, header.appElfSha256, buffer)) {
    stored = s_dumps.Head();  // Already on the card: a crash between commit and the log record last time
  } else {
    stored = s_dumps.Store(header, size, reader, buffer);
  }

  heap_caps_free(scratch);
  Detail::UnlockCoredump();

  if (!stored) {
    OS_LOGE(TAG, "Failed to copy the crash dump to the SD card; it stays in flash and is retried at the next mount");
    return;
  }

  addDumpStored(*stored, static_cast<uint64_t>(OpenShock::millis()));
  if (!flushRing()) {
    return;
  }

  OS_LOGI(TAG, "Crash dump stored on the SD card (object %llu)", static_cast<unsigned long long>(stored->seq));
  Detail::MarkCoredumpDelivered(Detail::SinkSdCard);
}

static void mount(const Geometry& geometry, MountReason reason)
{
  // The scan gives way to a removal and to requests. It starts over after a request that left the card in place.
  uint32_t scanReads = 0;
  bool interrupted   = false;
  auto keepScanning  = [&scanReads, &interrupted] {
    if (scanReads == 0) {
      OS_LOGW(TAG, "SD card log ring is damaged, looking for its newest block (this can take a minute)");
      setState(State::Recovering);
    }
    if (++scanReads % kScanReadsPerDelay == 0) {
      vTaskDelay(1);  // Let the idle task run, whatever the bus driver does
    }
    interrupted = !readCardDetect() || s_request.load() != RequestNone;
    return !interrupted;
  };
  // The block buffer is free until the ring is opened
  auto head = RecoverHead(s_card, geometry, s_blocks, keepScanning);
  if (interrupted) {
    if (!readCardDetect()) {
      forgetCard();
    }
    return;  // If it is still Recovering, storageStep() handles the request, then inserts the card again
  }
  if (!head || !s_dumps.Open(s_card, geometry)) {
    OS_LOGE(TAG, "Failed to read the SD card");
    shutDownCard(State::Unusable);
    return;
  }
  if (head->scanned) {
    OS_LOGW(TAG, "SD card log ring recovered");
  }

  // The boot counter carries on when the card that was removed is put back during the same boot, unless another hub has
  // used it in between.
  const bool carriesOn = reason == MountReason::Reinserted && s_mountedThisBoot && geometry.epoch == s_lastEpoch && !head->empty && head->boot == s_lastBoot;
  const uint32_t boot  = carriesOn ? s_lastBoot : head->empty ? 0 : head->boot + 1;

  s_geometry = geometry;
  s_cardId   = s_card.Id();
  s_ring.Open(s_card, geometry, *head, boot);

  uint64_t now    = static_cast<uint64_t>(OpenShock::millis());
  uint8_t data[4] = {static_cast<uint8_t>(reason), 0, 0, 0};
  addRecord([&] { return s_ring.Add(RecordType::Mount, data, now); });
  if (!carriesOn) {
    addBootRecord(now);
  }
  if (s_haveTime) {
    addTimeSync(s_syncUnixUs + (static_cast<int64_t>(now) - s_syncUptimeMs) * 1000, TimeSource::Backend, now);
  }
  if (!flushRing()) {
    return;
  }

  s_mountedThisBoot = true;
  s_lastEpoch       = geometry.epoch;
  s_lastBoot        = boot;
  setState(State::Mounted);
  OS_LOGI(TAG, "SD card mounted: %lu ring blocks, next block %llu, boot %lu", static_cast<unsigned long>(geometry.ringBlocks), static_cast<unsigned long long>(s_ring.NextSeq()), static_cast<unsigned long>(boot));

  copyCoredump();
  publishInfo();
}

// Insertion: initialise, classify, and mount only a card we formatted.
static void insert(MountReason reason)
{
  s_mountReason = reason;
  if (!s_card.Init()) {
    shutDownCard(State::Unusable);
    return;
  }
  if (s_card.SectorCount() < kMinCardSectors) {
    OS_LOGW(TAG, "SD card is smaller than 1 GiB, not using it");
    shutDownCard(State::Unusable);
    return;
  }

  Classification cls = Classify(s_card);
  switch (cls.cardClass) {
    case CardClass::Ours:
      mount(cls.geometry, reason);
      break;
    case CardClass::Blank:
    case CardClass::Foreign:
      // Left initialised for a format; never written until then.
      setState(State::NeedsFormat);
      OS_LOGW(TAG, "SD card (%lu MiB, %s) is not an OpenShock card; format it with `sd format --confirm` to use it", static_cast<unsigned long>(s_card.SectorCount() / 2048), cls.cardClass == CardClass::Blank ? "blank" : "foreign");
      break;
    case CardClass::IoError:
      OS_LOGE(TAG, "Failed to read the SD card");
      shutDownCard(State::Unusable);
      break;
  }
}

static bool format()
{
  if (s_state.load() == State::NoCard) {
    return false;
  }

  closeStores();
  if (!s_card.Ready() && !s_card.Init()) {
    shutDownCard(State::Unusable);
    return false;
  }

  FormatInfo info {};
  do {
    info.epoch = esp_random();
  } while (info.epoch == 0 || info.epoch == UINT32_MAX);
  info.diskSignature = esp_random();
  time_t now         = time(nullptr);
  info.formatUnixS   = now > 1'600'000'000 ? static_cast<uint64_t>(now) : 0;  // Only a clock that was ever set
  esp_efuse_mac_get_default(info.mac);
  info.fwVersion = Constants::FW_VERSION;
  info.board     = Board::Name();

  OS_LOGW(TAG, "Formatting the SD card (%lu MiB)", static_cast<unsigned long>(s_card.SectorCount() / 2048));
  if (!Format(s_card, info)) {
    OS_LOGE(TAG, "Formatting the SD card failed");
    shutDownCard(State::Unusable);
    return false;
  }

  Classification cls = Classify(s_card);
  if (cls.cardClass != CardClass::Ours) {
    OS_LOGE(TAG, "Formatted SD card does not read back as formatted");
    shutDownCard(State::Unusable);
    return false;
  }

  mount(cls.geometry, MountReason::Reinserted);
  return s_state.load() == State::Mounted;
}

// @param flushErrors Whether an error record goes to the card right away.
static void processItem(const uint8_t* item, std::size_t size, bool flushErrors)
{
  QueuedHeader header;
  if (size < sizeof(header)) {
    return;
  }
  std::memcpy(&header, item, sizeof(header));

  addDroppedIfAny(header.uptimeMs);

  if (header.kind == QueuedKind::TimeSync && size >= sizeof(header) + sizeof(QueuedTimeSync)) {
    QueuedTimeSync sync;
    std::memcpy(&sync, item + sizeof(header), sizeof(sync));
    s_haveTime     = true;
    s_syncUnixUs   = sync.unixUs;
    s_syncUptimeMs = static_cast<int64_t>(header.uptimeMs);
    if (!addTimeSync(sync.unixUs, static_cast<TimeSource>(sync.source), header.uptimeMs)) {
      countDrops(1, size);
    }
    return;
  }

  if (header.kind != QueuedKind::Log || size < sizeof(header) + header.tagLen) {
    return;
  }
  std::string_view tag(reinterpret_cast<const char*>(item + sizeof(header)), header.tagLen);
  std::string_view message(reinterpret_cast<const char*>(item + sizeof(header) + header.tagLen), size - sizeof(header) - header.tagLen);
  if (!addRecord([&] { return s_ring.AddLog(header.level, tag, message, header.uptimeMs); })) {
    countDrops(1, size);
    return;
  }

  // Errors go to the card right away: they are what a crash investigation needs most.
  if (header.level == 1 && flushErrors) {
    flushRing();
  }
}

// Moves the records that are queued right now into blocks, and those that fill up to the card. Records that arrive
// meanwhile stay queued, so this ends however fast they come. The caller flushes. False if the card was lost.
// @param deadlineMs Uptime to stop at even if records are left.
static bool drainQueue(int64_t deadlineMs)
{
  UBaseType_t waiting = 0;
  vRingbufferGetInfo(s_queue, nullptr, nullptr, nullptr, nullptr, &waiting);

  while (waiting-- > 0 && s_ring.IsOpen() && OpenShock::millis() < deadlineMs) {
    std::size_t size = 0;
    auto* item       = static_cast<uint8_t*>(xRingbufferReceive(s_queue, &size, 0));
    if (item == nullptr) {
      break;
    }
    processItem(item, size, false);
    vRingbufferReturnItem(s_queue, item);
  }
  if (s_ring.IsOpen()) {
    addDroppedIfAny(static_cast<uint64_t>(OpenShock::millis()));
  }
  return s_ring.IsOpen();
}

static bool eject()
{
  if (s_state.load() == State::Recovering) {
    shutDownCard(State::Ejected);  // Nothing was written yet
    return true;
  }
  if (s_state.load() != State::Mounted || !drainQueue(INT64_MAX)) {
    return false;
  }

  uint64_t now = static_cast<uint64_t>(OpenShock::millis());
  if (!addRecord([&] { return s_ring.Add(RecordType::Unmount, {}, now); }) || !flushRing()) {
    return false;
  }
  shutDownCard(State::Ejected);
  OS_LOGI(TAG, "SD card can be removed");
  return true;
}

// Debounced card detect: a level must hold for 50 ms to count.
static void pollCardDetect()
{
  static bool s_lastRaw       = false;
  static int64_t s_rawSinceMs = 0;

  bool raw    = readCardDetect();
  int64_t now = OpenShock::millis();
  if (raw != s_lastRaw) {
    s_lastRaw    = raw;
    s_rawSinceMs = now;
    return;
  }
  if (raw == s_cardPresent || now - s_rawSinceMs < kDebounceMs) {
    return;
  }

  s_cardPresent = raw;
  if (raw) {
    OS_LOGI(TAG, "SD card inserted");
    insert(MountReason::Reinserted);
  } else {
    // Surprise removal: stop at once. Queued records stay queued; what the block buffer held is gone, and counted.
    if (s_state.load() != State::Ejected) {
      OS_LOGW(TAG, "SD card removed without ejecting it first");
    }
    shutDownCard(State::NoCard);
  }
}

static void handleRequest()
{
  uint32_t request = s_request.exchange(RequestNone);
  if (request == RequestNone) {
    return;
  }

  bool result = false;
  switch (request & 0xFF) {
    case RequestFormat:
      result = format();
      break;
    case RequestEject:
      result = eject();
      break;
    case RequestFlush:
      result = s_state.load() == State::Mounted && drainQueue(OpenShock::millis() + kShutdownDrainMs) && flushRing();
      break;
    default:
      break;
  }

  s_completion.store((request & ~0xFFu) | (result ? 1 : 0));
  xSemaphoreGive(s_requestDone);
}

static void storageStep()
{
  handleRequest();
  pollCardDetect();

  if (s_state.load() == State::Recovering) {
    insert(s_mountReason);  // A request interrupted the scan and left the card in place
    return;
  }
  if (s_state.load() != State::Mounted) {
    // Records stay queued until a card is mounted; the producers count what no longer fits.
    TaskUtils::WaitForNotify(kPollTicks);
    return;
  }

  std::size_t size = 0;
  auto* item       = static_cast<uint8_t*>(xRingbufferReceive(s_queue, &size, kPollTicks));
  if (item != nullptr) {
    processItem(item, size, true);
    vRingbufferReturnItem(s_queue, item);
  }

  if (s_state.load() != State::Mounted) {
    return;
  }

  int64_t now = OpenShock::millis();
  if (s_haveTime && now - s_lastSyncWrittenMs >= kTimeSyncIntervalMs) {
    addTimeSync(s_syncUnixUs + (now - s_syncUptimeMs) * 1000, TimeSource::Backend, static_cast<uint64_t>(now));
  }
  if (s_ring.HasPending() && now - static_cast<int64_t>(s_ring.OldestPendingUptimeMs()) >= kFlushIntervalMs) {
    flushRing();
  }
  publishInfo();
}

// The mount at boot, and the coredump copy, run on the storage task rather than in Init(): with a damaged card or a large
// dump they take a while, and nothing at startup depends on them.
static void mountAtBoot()
{
  s_cardPresent = readCardDetect();
  if (s_cardPresent) {
    insert(MountReason::Boot);
  } else {
    OS_LOGI(TAG, "No SD card inserted");
  }
}

static void storageTask(void*)
{
  mountAtBoot();
  for (;;) {
    storageStep();
  }
}

static bool submit(Request type, int64_t timeoutMs)
{
  const int64_t deadline = OpenShock::millis() + timeoutMs;
  auto ticksLeft         = [deadline] {
    return pdMS_TO_TICKS(std::max<int64_t>(deadline - OpenShock::millis(), 0));
  };

  if (s_task == nullptr || xSemaphoreTake(s_requestMutex, ticksLeft()) != pdTRUE) {
    return false;
  }

  s_lastRequestId        = (s_lastRequestId + 1) & 0xFFFFFF;
  const uint32_t request = s_lastRequestId << 8 | type;
  s_request.store(request);
  TaskUtils::Notify(s_task);

  // The semaphore may still hold, or yet receive, the completion of an earlier request that timed out
  bool done = false;
  while (!done && xSemaphoreTake(s_requestDone, ticksLeft()) == pdTRUE) {
    done = s_completion.load() >> 8 == s_lastRequestId;
  }
  bool result = done && (s_completion.load() & 1) != 0;
  if (!done) {
    // Withdraw it if the task has not started on it: nobody expects a card to be formatted after hearing it failed
    uint32_t expected = request;
    s_request.compare_exchange_strong(expected, RequestNone);
  }

  xSemaphoreGive(s_requestMutex);
  return result;
}

bool SdCard::Format()
{
  return submit(RequestFormat, kFormatTimeoutMs);
}

bool SdCard::Eject()
{
  return submit(RequestEject, kEjectTimeoutMs);
}

static void shutdownHandler()
{
  submit(RequestFlush, kShutdownFlushMs);
}

SdCard::Info SdCard::GetInfo()
{
  Info info {};
  {
    ScopedLock lock(&s_infoMutex);
    info = s_info;
  }
  info.droppedRecords = s_droppedRecordsTotal.load();
  info.droppedBytes   = s_droppedBytesTotal.load();
  return info;
}

void Detail::SdCardInit()
{
  static_assert(CONFIG_OPENSHOCK_DIAG_SDCARD_CD_GPIO >= 0, "The SD card needs a card-detect pin (CONFIG_OPENSHOCK_DIAG_SDCARD_CD_GPIO)");

  if (!SdHostCard::PinsConfigured()) {
    OS_LOGE(TAG, "SD card support is built in but its pins are not configured");
    return;
  }

  s_queue        = xRingbufferCreate(CONFIG_OPENSHOCK_DIAG_SDCARD_QUEUE_SIZE, RINGBUF_TYPE_NOSPLIT);
  s_requestMutex = xSemaphoreCreateMutex();
  s_requestDone  = xSemaphoreCreateBinary();
  if (s_queue == nullptr || s_requestMutex == nullptr || s_requestDone == nullptr) {
    OS_LOGE(TAG, "Out of memory for the SD card log queue");
    return;
  }

  gpio_config_t cd = {};
  cd.pin_bit_mask  = 1ULL << CONFIG_OPENSHOCK_DIAG_SDCARD_CD_GPIO;
  cd.mode          = GPIO_MODE_INPUT;
#if CONFIG_OPENSHOCK_DIAG_SDCARD_CD_ACTIVE_LOW
  cd.pull_up_en = GPIO_PULLUP_ENABLE;
#else
  cd.pull_down_en = GPIO_PULLDOWN_ENABLE;
#endif
  gpio_config(&cd);

  // Configured from here on, so the coredump waits for the card. The storage task mounts it.
  setState(State::NoCard);

  if (TaskUtils::TaskCreateUniversal(storageTask, "SdStorage", 8192, nullptr, 1, &s_task, tskNO_AFFINITY) != pdPASS) {
    OS_LOGE(TAG, "Failed to start the SD card storage task");
    setState(State::Failed);
    return;
  }

  esp_register_shutdown_handler(&shutdownHandler);
}
