// The storage task of SdStorage.cpp, driven step by step on a card in memory. It is included rather than linked: its
// state and the steps of its task are file-local.
#include "../../src/sdcard/SdStorage.cpp"

#include "fake_idf.h"
#include "sd_test_support.h"

#include <string>
#include <vector>

using SdTest::MemoryDevice;

const char* const OpenShock::Constants::FW_VERSION = "1.6.0-test";

// ---------------------------------------------------------------------------------------------------------------------
// The rest of diagnostics

static std::vector<uint8_t> s_flashDump;  // Empty: no coredump
static int s_delivered = 0;

std::expected<Coredump::Image, Coredump::FindError> Coredump::Find()
{
  if (s_flashDump.empty()) {
    return std::unexpected(FindError::NotStored);
  }
  return Image {.address = 0, .size = s_flashDump.size()};
}
bool Coredump::Read(const Image&, uint32_t offset, uint8_t* out, std::size_t len)
{
  std::memcpy(out, s_flashDump.data() + offset, len);
  return true;
}
std::optional<Coredump::Summary> Coredump::GetSummary()
{
  return Summary {.elfSha256 = "a1b2c3d4", .excPc = 0x400D1234, .excTask = "loopTask"};
}
void Detail::LockCoredump()
{
}
void Detail::UnlockCoredump()
{
}
void Detail::MarkCoredumpDelivered(CoredumpSink)
{
  s_delivered++;
  s_flashDump.clear();
}

// ---------------------------------------------------------------------------------------------------------------------

namespace {
  void insertCard(MemoryDevice& card)
  {
    SdHostCard::s_slot  = &card;
    FakeIdf::cardDetect = true;
  }

  void removeCard()
  {
    SdHostCard::s_slot  = nullptr;
    FakeIdf::cardDetect = false;
  }

  void run(int64_t ms)
  {
    for (int64_t end = FakeIdf::nowMs + ms; FakeIdf::nowMs < end;) {
      int64_t before = FakeIdf::nowMs;
      storageStep();
      if (FakeIdf::nowMs == before) {
        FakeIdf::nowMs++;
      }
    }
  }

  // A hub that has just been powered on, with an empty slot.
  void powerOn()
  {
    s_flashDump.clear();
    s_delivered = 0;
    removeCard();
    FakeIdf::runTask = storageStep;
    if (s_task != nullptr) {
      run(200);  // Card detect settles on "no card"
    }
    s_dumps           = DumpStore();
    s_mountedThisBoot = false;
    s_lastEpoch       = 0;
    s_lastBoot        = 0;
    s_haveTime        = false;
    s_droppedRecords.store(0);
    s_droppedBytes.store(0);
    s_droppedRecordsTotal.store(0);
    s_droppedBytesTotal.store(0);
    s_request.store(RequestNone);
    s_state.store(State::Disabled);
  }

  // ... with a card in it, up to the point where the storage task has dealt with it.
  void bootWith(MemoryDevice& card, const std::vector<uint8_t>& coredump = {})
  {
    powerOn();
    s_flashDump = coredump;
    insertCard(card);
    Detail::SdCardInit();
    mountAtBoot();
  }

  void formatCard(MemoryDevice& card, uint32_t epoch = SdTest::kTestEpoch)
  {
    TEST_ASSERT_TRUE(SdCard::Format(card, SdTest::testFormatInfo(epoch)));
  }

  void enqueue(const std::string& message, char level = 'I')
  {
    Detail::SdCardEnqueueLog(level, "test", 4, message.data(), message.size());
  }

  State state()
  {
    return SdCard::GetInfo().state;
  }

  // Everything in the ring of a card that has not wrapped.
  std::vector<SdTest::Record> recordsOf(MemoryDevice& card)
  {
    Geometry g = Classify(card).geometry;
    std::vector<SdTest::Record> records;
    for (uint32_t position = 0;; position++) {
      LogBlock block = SdTest::readBlock(card, g, position);
      if (block.magic != kBlockMagic || block.epoch != g.epoch) {
        return records;
      }
      TEST_ASSERT_EQUAL_HEX32(SectorCrc(&block), block.crc32);
      for (auto& record : SdTest::parseRecords(block)) {
        records.push_back(std::move(record));
      }
    }
  }

  std::size_t countOf(MemoryDevice& card, RecordType type)
  {
    auto records = recordsOf(card);
    return static_cast<std::size_t>(std::count_if(records.begin(), records.end(), [type](const SdTest::Record& r) { return r.type == type; }));
  }

  uint32_t reportedDrops(MemoryDevice& card)
  {
    uint32_t total = 0;
    for (const auto& r : recordsOf(card)) {
      if (r.type == RecordType::Dropped) {
        uint32_t records;
        std::memcpy(&records, r.data.data(), sizeof(records));
        total += records;
      }
    }
    return total;
  }

  // Someone's FAT32 card
  void makeForeign(MemoryDevice& card)
  {
    SdTest::Sector mbr {};
    MbrPartitionEntry entry {};
    entry.type     = 0x0C;
    entry.lbaStart = 8192;
    entry.sectors  = kMinCardSectors - 8192;
    std::memcpy(mbr.data() + kMbrEntriesOffset, &entry, sizeof(entry));
    mbr[kMbrBootSigOffset]     = 0x55;
    mbr[kMbrBootSigOffset + 1] = 0xAA;
    card.WriteSector(0, mbr.data());
    card.writes = 0;
  }

  // Leaves a ring of 200 blocks whose first 100 are gone, which takes a scan to recover.
  void makeDamaged(MemoryDevice& card)
  {
    formatCard(card);
    Geometry g = Classify(card).geometry;
    LogBlock buffer[1];
    LogRing ring(buffer);
    ring.Open(card, g, RingHead {.empty = true, .seq = 0, .boot = 0, .scanned = false}, 7);
    for (int i = 0; i < 200; i++) {
      ring.AddLog(3, "old", "block", 0);
      TEST_ASSERT_TRUE(ring.Flush());
    }
    for (uint32_t p = 0; p < 100; p++) {
      card.Corrupt(g.RingLba(p));
    }
    card.reads = card.writes = 0;
  }

  // Runs `action` once, in the middle of the scan of a damaged ring.
  void duringScan(MemoryDevice& card, std::function<void()> action)
  {
    card.onRead = [&card, action, done = false]() mutable {
      if (!done && s_state.load() == State::Recovering && card.reads > 400) {
        done = true;
        action();
      }
    };
  }
}  // namespace

TEST_CASE("Init leaves the card to the storage task", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  card.reads = card.writes = 0;

  powerOn();
  insertCard(card);
  Detail::SdCardInit();
  TEST_ASSERT_EQUAL(0, card.reads + card.writes);
  TEST_ASSERT_TRUE(Detail::SdCardConfigured());  // The coredump waits for it all the same

  mountAtBoot();
  auto info = SdCard::GetInfo();
  TEST_ASSERT_EQUAL(State::Mounted, info.state);
  TEST_ASSERT_EQUAL_UINT32(kMinCardSectors, info.cardSectors);
  TEST_ASSERT_EQUAL_HEX32(SdTest::kTestEpoch, info.epoch);
  TEST_ASSERT_EQUAL_UINT64(1, info.nextSeq);
}

TEST_CASE("Eject writes every queued record before UNMOUNT", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  bootWith(card);

  for (int i = 0; i < 60; i++) {
    enqueue("record " + std::to_string(i) + std::string(100, '.'), i % 7 == 0 ? 'E' : 'I');
  }
  TEST_ASSERT_TRUE(SdCard::Eject());
  TEST_ASSERT_EQUAL(State::Ejected, state());

  TEST_ASSERT_EQUAL(60, countOf(card, RecordType::Log));
  TEST_ASSERT_EQUAL(RecordType::Unmount, recordsOf(card).back().type);
  TEST_ASSERT_EQUAL_UINT32(0, SdCard::GetInfo().droppedRecords);
}

TEST_CASE("A restart writes queued records within the shutdown limit", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  bootWith(card);

  for (int i = 0; i < 60; i++) {
    enqueue("record " + std::to_string(i));
  }
  FakeIdf::shutdownHandler();
  TEST_ASSERT_EQUAL(60, countOf(card, RecordType::Log));

  // A slow card gets what fits, and does not hold up the restart
  for (int i = 0; i < 100; i++) {
    enqueue(std::string(130, 'x'));
  }
  card.onWrite = [] {
    FakeIdf::nowMs += 60;
  };
  int64_t start = FakeIdf::nowMs;
  FakeIdf::shutdownHandler();
  TEST_ASSERT_LESS_OR_EQUAL(200, FakeIdf::nowMs - start);
  TEST_ASSERT_GREATER_THAN(60, countOf(card, RecordType::Log));
  TEST_ASSERT_LESS_THAN(160, countOf(card, RecordType::Log));
}

TEST_CASE("A foreign card swapped in during a write is not written to", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  bootWith(card);

  MemoryDevice foreign(kMinCardSectors, 0x00, 2);
  makeForeign(foreign);
  SdHostCard::s_slot = &foreign;  // Card detect never shows a change
  enqueue("for the old card", 'E');
  run(1000);

  TEST_ASSERT_EQUAL(0, foreign.writes);
  TEST_ASSERT_EQUAL(State::NeedsFormat, state());
  TEST_ASSERT_EQUAL_UINT32(1, SdCard::GetInfo().droppedRecords);
}

TEST_CASE("One of our cards swapped in during a write goes through an insertion", "[sdstorage]")
{
  for (uint32_t epoch : {SdTest::kTestEpoch, 0x12345678u}) {  // A clone of the first card, and another one
    MemoryDevice card(kMinCardSectors);
    formatCard(card);
    bootWith(card);

    MemoryDevice other(kMinCardSectors, 0x00, 2);
    formatCard(other, epoch);
    SdHostCard::s_slot = &other;
    enqueue("lost", 'E');
    run(1000);
    enqueue("kept", 'E');
    run(1000);

    TEST_ASSERT_EQUAL(State::Mounted, state());
    TEST_ASSERT_EQUAL_UINT32(1, reportedDrops(other));
    TEST_ASSERT_EQUAL(RecordType::Mount, recordsOf(other).front().type);
    TEST_ASSERT_EQUAL(1, countOf(other, RecordType::Boot));
    TEST_ASSERT_EQUAL(1, countOf(other, RecordType::Log));
  }
}

TEST_CASE("A write that fails once is retried on the same card", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  bootWith(card);

  card.onWrite = [&card, first = true]() mutable {
    card.failWrites = first;
    first           = false;
  };
  enqueue("survives", 'E');
  run(100);
  TEST_ASSERT_EQUAL(State::Mounted, state());
  TEST_ASSERT_EQUAL(1, countOf(card, RecordType::Log));
  TEST_ASSERT_EQUAL_UINT32(0, SdCard::GetInfo().droppedRecords);
}

TEST_CASE("Records lost with a failing card are counted, and reported once a card works", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  bootWith(card);

  // Overflow the queue first, so that a DROPPED record is among what gets lost
  std::size_t sent = 0;
  while (s_droppedRecordsTotal.load() < 5) {
    enqueue(std::string(200, 'x'));
    sent++;
  }
  card.failWrites = true;
  while (s_state.load() == State::Mounted) {
    storageStep();
  }
  TEST_ASSERT_EQUAL(State::Failed, state());
  const uint32_t lost = SdCard::GetInfo().droppedRecords;
  TEST_ASSERT_GREATER_THAN(5, lost);

  removeCard();
  run(200);
  card.failWrites = false;
  insertCard(card);
  run(3000);
  TEST_ASSERT_EQUAL(State::Mounted, state());
  TEST_ASSERT_EQUAL_UINT32(lost, SdCard::GetInfo().droppedRecords);
  TEST_ASSERT_EQUAL_UINT32(lost, reportedDrops(card));
  TEST_ASSERT_EQUAL(sent, countOf(card, RecordType::Log) + lost);
}

TEST_CASE("A surprise removal counts what the block buffer held", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  bootWith(card);
  enqueue("one");
  enqueue("two");
  storageStep();
  storageStep();
  removeCard();
  run(500);
  TEST_ASSERT_EQUAL(State::NoCard, state());
  TEST_ASSERT_EQUAL_UINT32(2, SdCard::GetInfo().droppedRecords);
}

TEST_CASE("The boot number carries on only if no other hub used the card", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  bootWith(card);
  TEST_ASSERT_EQUAL_UINT32(0, SdCard::GetInfo().boot);

  removeCard();
  run(200);
  insertCard(card);
  run(200);
  TEST_ASSERT_EQUAL(State::Mounted, state());
  TEST_ASSERT_EQUAL_UINT32(0, SdCard::GetInfo().boot);
  TEST_ASSERT_EQUAL(1, countOf(card, RecordType::Boot));

  removeCard();
  run(200);
  {
    // Another hub: boot 1
    Geometry g = Classify(card).geometry;
    LogBlock buffer[kRecoveryWindow];
    auto head = RecoverHead(card, g, buffer, [] { return true; });
    LogRing ring(buffer);
    ring.Open(card, g, *head, head->boot + 1);
    ring.AddLog(3, "other", "hub", 0);
    TEST_ASSERT_TRUE(ring.Flush());
  }
  insertCard(card);
  run(200);
  TEST_ASSERT_EQUAL_UINT32(2, SdCard::GetInfo().boot);
  TEST_ASSERT_EQUAL(2, countOf(card, RecordType::Boot));
}

TEST_CASE("Removing the card stops a ring scan", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  makeDamaged(card);
  duringScan(card, removeCard);
  bootWith(card);
  TEST_ASSERT_EQUAL(State::NoCard, state());
  TEST_ASSERT_LESS_THAN(500, card.reads);

  insertCard(card);
  run(200);
  TEST_ASSERT_EQUAL(State::Mounted, state());
  TEST_ASSERT_EQUAL_UINT64(201, SdCard::GetInfo().nextSeq);
  TEST_ASSERT_EQUAL_UINT32(8, SdCard::GetInfo().boot);
}

TEST_CASE("A ring scan gives way to requests", "[sdstorage]")
{
  MemoryDevice ejected(kMinCardSectors);
  makeDamaged(ejected);
  duringScan(ejected, [] { s_request.store(1u << 8 | RequestEject); });
  bootWith(ejected);
  TEST_ASSERT_EQUAL(State::Recovering, state());
  storageStep();
  TEST_ASSERT_EQUAL(State::Ejected, state());
  TEST_ASSERT_EQUAL(0, ejected.writes);

  MemoryDevice formatted(kMinCardSectors);
  makeDamaged(formatted);
  duringScan(formatted, [] { s_request.store(1u << 8 | RequestFormat); });
  bootWith(formatted);
  storageStep();
  TEST_ASSERT_EQUAL(State::Mounted, state());
  TEST_ASSERT_EQUAL_UINT64(1, SdCard::GetInfo().nextSeq);

  // One that leaves the card alone only delays the scan, as does one that is withdrawn right away
  MemoryDevice withdrawn(kMinCardSectors);
  makeDamaged(withdrawn);
  duringScan(withdrawn, [] { s_request.store(1u << 8 | RequestFormat); });
  bootWith(withdrawn);
  s_request.store(RequestNone);
  storageStep();
  TEST_ASSERT_EQUAL(State::Mounted, state());
  TEST_ASSERT_EQUAL_UINT64(201, SdCard::GetInfo().nextSeq);

  MemoryDevice flushed(kMinCardSectors);
  makeDamaged(flushed);
  duringScan(flushed, [] { s_request.store(1u << 8 | RequestFlush); });
  bootWith(flushed);
  storageStep();
  TEST_ASSERT_EQUAL(State::Mounted, state());
  TEST_ASSERT_EQUAL_UINT64(201, SdCard::GetInfo().nextSeq);
}

TEST_CASE("A request that timed out neither runs later nor answers for the next one", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  bootWith(card);

  // Never started: withdrawn
  FakeIdf::runTask = nullptr;
  TEST_ASSERT_FALSE(SdCard::Format());
  FakeIdf::runTask = storageStep;
  run(200);
  TEST_ASSERT_EQUAL_HEX32(SdTest::kTestEpoch, SdCard::GetInfo().epoch);

  // Finished too late: the eject succeeds, but its completion must not pass for that of the format, which fails
  enqueue("slow");
  card.onWrite = [] {
    FakeIdf::nowMs += 6000;
  };
  TEST_ASSERT_FALSE(SdCard::Eject());
  TEST_ASSERT_EQUAL(State::Ejected, state());
  card.onWrite    = nullptr;
  card.failWrites = true;
  TEST_ASSERT_FALSE(SdCard::Format());
  TEST_ASSERT_EQUAL(State::Unusable, state());

  card.failWrites = false;
  TEST_ASSERT_TRUE(SdCard::Format());
}

TEST_CASE("The coredump leaves flash only once the card holds an intact copy", "[sdstorage]")
{
  const std::vector<uint8_t> dump(10'000, 0x5A);
  MemoryDevice card(kMinCardSectors);
  formatCard(card);

  card.badSector = Geometry::SlotLba(0) + 5;
  bootWith(card, dump);
  TEST_ASSERT_EQUAL(State::Mounted, state());
  TEST_ASSERT_EQUAL(0, s_delivered);
  bootWith(card, dump);  // The remount does not mistake the failed copy for a good one either
  TEST_ASSERT_EQUAL(0, s_delivered);

  card.badSector.reset();
  bootWith(card, dump);
  TEST_ASSERT_EQUAL(1, s_delivered);
  TEST_ASSERT_EQUAL_UINT64(1, SdCard::GetInfo().nextDumpSeq);

  bootWith(card, dump);  // Already there: recorded again, not stored again
  TEST_ASSERT_EQUAL(1, s_delivered);
  TEST_ASSERT_EQUAL_UINT64(1, SdCard::GetInfo().nextDumpSeq);

  card.Corrupt(Geometry::SlotLba(0) + 3);  // A valid header in front of damaged data
  bootWith(card, dump);
  TEST_ASSERT_EQUAL(1, s_delivered);
  TEST_ASSERT_EQUAL_UINT64(2, SdCard::GetInfo().nextDumpSeq);
}

TEST_CASE("A coredump is not delivered when its log record can't be written", "[sdstorage]")
{
  MemoryDevice card(kMinCardSectors);
  formatCard(card);
  card.writes  = 0;
  card.onWrite = [&card] {
    if (card.writes >= 5) {  // After the mount's records and the three writes of the dump: DUMP_STORED
      card.failWrites = true;
    }
  };
  bootWith(card, std::vector<uint8_t>(600, 0x11));
  TEST_ASSERT_EQUAL(State::Failed, state());
  TEST_ASSERT_EQUAL(0, s_delivered);
}
