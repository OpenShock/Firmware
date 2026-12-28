#include "sdcard/SdLayout.h"

#include "Checksum.h"

#include <algorithm>
#include <array>
#include <cstring>

using namespace OpenShock;
using namespace OpenShock::Diagnostics::SdCard;

static constexpr std::size_t kCrcCoverage   = kSectorSize - sizeof(uint32_t);  // Every sector CRC covers 0x000 to 0x1FB
static constexpr uint32_t kProbeCount       = 64;
static constexpr uint32_t kCheckBlocks      = 64;                              // Blocks read right after the head to confirm it
static constexpr uint32_t kMinScanSamples   = 8192;                            // A ring of this many windows or fewer is scanned completely
static constexpr std::size_t kMaxTagLen     = 32;
static constexpr std::size_t kMinCutMessage = 32;                              // Below this a cut message goes to a fresh block instead

uint32_t OpenShock::Diagnostics::SdCard::SectorCrc(const void* sector)
{
  return OpenShock::Checksum::Crc32(std::span<const uint8_t>(static_cast<const uint8_t*>(sector), kCrcCoverage));
}

template<typename T>
static void sealSector(T& sector)
{
  sector.crc32 = SectorCrc(&sector);
}

template<std::size_t N>
static void copyString(char (&dst)[N], std::string_view src)
{
  std::memset(dst, 0, N);
  std::memcpy(dst, src.data(), std::min(src.size(), N - 1));
}

std::optional<Geometry> OpenShock::Diagnostics::SdCard::PlanGeometry(uint32_t cardSectors, uint32_t epoch)
{
  if (cardSectors < kMinCardSectors) {
    return std::nullopt;
  }

  uint32_t logSectors = cardSectors - kLogPartitionLba;
  logSectors -= logSectors % kAlignSectors;

  return Geometry {
    .cardSectors = cardSectors,
    .epoch       = epoch,
    .logSectors  = logSectors,
    .ringBlocks  = (logSectors - kRingDataStart) & ~7u,
  };
}

// ---------------------------------------------------------------------------------------------------------------------
// Format and classification

static MbrPartitionEntry makeEntry(uint8_t type, uint32_t start, uint32_t sectors)
{
  return MbrPartitionEntry {
    .status   = 0x00,
    .chsFirst = {0xFE, 0xFF, 0xFF},
    .type     = type,
    .chsLast  = {0xFE, 0xFF, 0xFF},
    .lbaStart = start,
    .sectors  = sectors,
  };
}

static Superblock makeSuperblock(const FormatInfo& info, const Geometry& geometry, bool log)
{
  Superblock sb {};
  std::memcpy(sb.magic, log ? kLogSuperblockMagic : kDumpSuperblockMagic, sizeof(sb.magic));
  sb.version          = kLayoutVersion;
  sb.flags            = 0;
  sb.epoch            = geometry.epoch;
  sb.unitSectors      = log ? 1 : kSlotSectors;
  sb.dataStart        = log ? kRingDataStart : kDumpDataStart;
  sb.unitCount        = log ? geometry.ringBlocks : kSlotCount;
  sb.partitionLba     = log ? kLogPartitionLba : kDumpPartitionLba;
  sb.partitionSectors = log ? geometry.logSectors : kDumpPartitionSectors;
  sb.cardSectors      = geometry.cardSectors;
  sb.formatUnixS      = info.formatUnixS;
  std::memcpy(sb.mac, info.mac, sizeof(sb.mac));
  copyString(sb.fwVersion, info.fwVersion);
  copyString(sb.board, info.board);
  sealSector(sb);
  return sb;
}

static bool writeVerified(BlockDevice& device, uint32_t lba, const void* data)
{
  std::array<uint8_t, kSectorSize> readBack;
  return device.WriteSector(lba, static_cast<const uint8_t*>(data)) && device.ReadSector(lba, readBack.data()) && std::memcmp(readBack.data(), data, kSectorSize) == 0;
}

bool OpenShock::Diagnostics::SdCard::Format(BlockDevice& device, const FormatInfo& info)
{
  if (info.epoch == 0 || info.epoch == UINT32_MAX) {
    return false;
  }

  auto geometry = PlanGeometry(device.SectorCount(), info.epoch);
  if (!geometry) {
    return false;
  }

  // Reserved sectors: D+2..D+2,047 and L+2..L+7.
  std::array<uint8_t, kSectorSize> zero {};
  for (uint32_t lba = kDumpPartitionLba + 2; lba < kDumpPartitionLba + kDumpDataStart; lba++) {
    if (!writeVerified(device, lba, zero.data())) {
      return false;
    }
  }
  for (uint32_t lba = kLogPartitionLba + 2; lba < kLogPartitionLba + kRingDataStart; lba++) {
    if (!writeVerified(device, lba, zero.data())) {
      return false;
    }
  }

  // Backup before primary, dump before log, MBR last: an interrupted format leaves no valid MBR, or superblock copies
  // that disagree, and the card classifies as foreign.
  Superblock dumpSb = makeSuperblock(info, *geometry, false);
  Superblock logSb  = makeSuperblock(info, *geometry, true);
  if (!writeVerified(device, kDumpPartitionLba + 1, &dumpSb) || !writeVerified(device, kDumpPartitionLba, &dumpSb) || !writeVerified(device, kLogPartitionLba + 1, &logSb) || !writeVerified(device, kLogPartitionLba, &logSb)) {
    return false;
  }

  std::array<uint8_t, kSectorSize> mbr {};
  uint32_t signature = info.diskSignature;
  std::memcpy(mbr.data() + kMbrSignatureOffset, &signature, sizeof(signature));
  MbrPartitionEntry entries[2] = {
    makeEntry(kDumpPartitionType, kDumpPartitionLba, kDumpPartitionSectors),
    makeEntry(kLogPartitionType, kLogPartitionLba, geometry->logSectors),
  };
  std::memcpy(mbr.data() + kMbrEntriesOffset, entries, sizeof(entries));
  mbr[kMbrBootSigOffset]     = 0x55;
  mbr[kMbrBootSigOffset + 1] = 0xAA;

  return writeVerified(device, 0, mbr.data());
}

enum class ReadResult : uint8_t {
  Valid,
  Invalid,
  IoError,
};

static ReadResult readSuperblock(BlockDevice& device, uint32_t lba, const char (&magic)[8], const MbrPartitionEntry& entry, Superblock& sb)
{
  if (!device.ReadSector(lba, reinterpret_cast<uint8_t*>(&sb))) {
    return ReadResult::IoError;
  }

  bool valid = std::memcmp(sb.magic, magic, sizeof(sb.magic)) == 0 && sb.version == kLayoutVersion && sb.crc32 == SectorCrc(&sb) && sb.partitionLba == entry.lbaStart && sb.partitionSectors == entry.sectors && sb.cardSectors == device.SectorCount();
  return valid ? ReadResult::Valid : ReadResult::Invalid;
}

// Both copies of a partition's superblock: identical if both are valid, otherwise whichever one is.
static ReadResult readSuperblockPair(BlockDevice& device, const char (&magic)[8], const MbrPartitionEntry& entry, Superblock& out)
{
  Superblock primary, backup;
  ReadResult a = readSuperblock(device, entry.lbaStart, magic, entry, primary);
  ReadResult b = readSuperblock(device, entry.lbaStart + 1, magic, entry, backup);
  if (a == ReadResult::IoError || b == ReadResult::IoError) {
    return ReadResult::IoError;
  }

  if (a == ReadResult::Valid && b == ReadResult::Valid) {
    if (std::memcmp(&primary, &backup, sizeof(Superblock)) != 0) {
      return ReadResult::Invalid;  // An interrupted format
    }
    out = primary;
    return ReadResult::Valid;
  }
  if (a == ReadResult::Valid) {
    out = primary;
    return ReadResult::Valid;
  }
  if (b == ReadResult::Valid) {
    out = backup;
    return ReadResult::Valid;
  }
  return ReadResult::Invalid;
}

Classification OpenShock::Diagnostics::SdCard::Classify(BlockDevice& device)
{
  Classification result {CardClass::Foreign, {}};

  std::array<uint8_t, kSectorSize> mbr;
  if (!device.ReadSector(0, mbr.data())) {
    result.cardClass = CardClass::IoError;
    return result;
  }

  if (std::all_of(mbr.begin(), mbr.end(), [](uint8_t b) { return b == 0x00; }) || std::all_of(mbr.begin(), mbr.end(), [](uint8_t b) { return b == 0xFF; })) {
    result.cardClass = CardClass::Blank;
    return result;
  }

  if (mbr[kMbrBootSigOffset] != 0x55 || mbr[kMbrBootSigOffset + 1] != 0xAA) {
    return result;
  }

  MbrPartitionEntry entries[4];
  std::memcpy(entries, mbr.data() + kMbrEntriesOffset, sizeof(entries));
  const MbrPartitionEntry& dump = entries[0];
  const MbrPartitionEntry& log  = entries[1];

  auto expected = PlanGeometry(device.SectorCount(), 0);
  if (!expected) {
    return result;
  }
  if (dump.type != kDumpPartitionType || dump.lbaStart != kDumpPartitionLba || dump.sectors != kDumpPartitionSectors) {
    return result;
  }
  if (log.type != kLogPartitionType || log.lbaStart != kLogPartitionLba || log.sectors == 0 || static_cast<uint64_t>(log.lbaStart) + log.sectors > device.SectorCount()) {
    return result;
  }
  const uint8_t* unused = mbr.data() + kMbrEntriesOffset + 2 * sizeof(MbrPartitionEntry);
  if (std::any_of(unused, unused + 2 * sizeof(MbrPartitionEntry), [](uint8_t b) { return b != 0; })) {
    return result;
  }

  Superblock dumpSb, logSb;
  ReadResult dumpRead = readSuperblockPair(device, kDumpSuperblockMagic, dump, dumpSb);
  ReadResult logRead  = readSuperblockPair(device, kLogSuperblockMagic, log, logSb);
  if (dumpRead == ReadResult::IoError || logRead == ReadResult::IoError) {
    result.cardClass = CardClass::IoError;
    return result;
  }
  if (dumpRead != ReadResult::Valid || logRead != ReadResult::Valid || dumpSb.epoch != logSb.epoch || logSb.epoch == 0 || logSb.epoch == UINT32_MAX) {
    return result;
  }

  // The unit fields have exactly one valid value each in this version; anything else is a layout this firmware doesn't
  // know, and it never writes to one of those.
  uint32_t ringBlocks = (log.sectors - kRingDataStart) & ~7u;
  if (dumpSb.unitSectors != kSlotSectors || dumpSb.dataStart != kDumpDataStart || dumpSb.unitCount != kSlotCount || logSb.unitSectors != 1 || logSb.dataStart != kRingDataStart || logSb.unitCount != ringBlocks || ringBlocks == 0) {
    return result;
  }

  result.cardClass = CardClass::Ours;
  result.geometry  = Geometry {
     .cardSectors = device.SectorCount(),
     .epoch       = logSb.epoch,
     .logSectors  = log.sectors,
     .ringBlocks  = ringBlocks,
  };
  return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Ring head recovery

namespace {
  // The parts of a valid block that head recovery needs.
  struct BlockRef {
    uint64_t seq;
    uint32_t boot;
  };

  // Reads windows of ring blocks through the caller's buffer.
  class RingReader {
  public:
    RingReader(BlockDevice& device, const Geometry& geometry, std::span<LogBlock> scratch)
      : m_device(device)
      , m_geometry(geometry)
      , m_scratch(scratch.first(kRecoveryWindow))
    {
    }

    // Reads up to `limit` blocks from `position`, stopping at the window size and the end of the ring. 0 on a read error.
    uint32_t Read(uint32_t position, uint32_t limit = kRecoveryWindow)
    {
      uint32_t count = std::min({limit, static_cast<uint32_t>(kRecoveryWindow), m_geometry.ringBlocks - position});
      if (!m_device.ReadSectors(m_geometry.RingLba(position), reinterpret_cast<uint8_t*>(m_scratch.data()), count)) {
        return 0;
      }
      m_position = position;
      return count;
    }

    // Block `index` of the last window, nullopt if it is not valid.
    std::optional<BlockRef> At(uint32_t index) const
    {
      const LogBlock& block = m_scratch[index];
      // The CRC last: it is by far the most expensive check
      if (block.magic != kBlockMagic || block.epoch != m_geometry.epoch || block.payloadLen > kBlockPayloadSize || block.seq % m_geometry.ringBlocks != m_position + index || block.crc32 != SectorCrc(&block)) {
        return std::nullopt;
      }
      return BlockRef {block.seq, block.boot};
    }

    // The newest valid block of the last window.
    std::optional<BlockRef> Newest(uint32_t count) const
    {
      std::optional<BlockRef> newest;
      for (uint32_t i = 0; i < count; i++) {
        auto block = At(i);
        if (block && (!newest || block->seq > newest->seq)) {
          newest = block;
        }
      }
      return newest;
    }

  private:
    BlockDevice& m_device;
    const Geometry& m_geometry;
    std::span<LogBlock> m_scratch;
    uint32_t m_position = 0;
  };

  enum class HeadCheck : uint8_t {
    Confirmed,
    Damaged,  // There may be newer blocks past it
    IoError,
  };
}  // namespace

// Step 1 to 3 of "Head recovery": the newest block, unless damage misled the search. That can only make it stop short,
// because a valid block of the newest lap proves that the head is not before it. False on a read error.
static bool searchHead(RingReader& reader, uint32_t n, std::optional<BlockRef>& head)
{
  // Everything up to the head is of one lap, which the first window shows. If all of it is torn or damaged, the end of
  // the ring stands in: the head is there when the writer had just started a new lap.
  uint32_t count = reader.Read(0);
  if (count == 0) {
    return false;
  }
  head = reader.Newest(count);
  if (!head) {
    count = reader.Read(n - std::min<uint32_t>(n, kRecoveryWindow));
    if (count == 0) {
      return false;
    }
    head = reader.Newest(count);
    if (!head) {
      return true;
    }
  }

  const uint64_t lap = head->seq / n;
  uint32_t lo = static_cast<uint32_t>(head->seq % n), hi = n;  // lo is of the newest lap; hi is past the end or not known to be
  while (hi - lo > 1) {
    // A whole window per step, so that a few damaged blocks don't decide the direction
    uint32_t mid = lo + (hi - lo) / 2;
    count        = reader.Read(mid, hi - mid);
    if (count == 0) {
      return false;
    }

    bool decided = false;  // A window without any valid block counts as past the head
    for (uint32_t i = 0; i < count; i++) {
      auto block = reader.At(i);
      if (!block) {
        continue;
      }
      decided = true;
      if (block->seq / n != lap) {
        hi = mid + i;
        break;
      }
      lo   = mid + i;
      head = block;
    }
    if (!decided) {
      hi = mid;
    }
  }
  return true;
}

// Step 4: looks for newer blocks past `head`, or for any block at all when the ring seems empty. One that turns up becomes
// `head`, for the scan to go on from.
static HeadCheck checkHead(RingReader& reader, uint32_t n, std::optional<BlockRef>& head)
{
  const uint32_t first  = head ? static_cast<uint32_t>(head->seq % n) + 1 : 0;  // n: the ring's end
  const uint32_t closeN = std::min(kCheckBlocks, n - (head ? 1 : 0));

  for (uint32_t distance = 0; distance < closeN;) {
    uint32_t count = reader.Read(static_cast<uint32_t>((static_cast<uint64_t>(first) + distance) % n), closeN - distance);
    if (count == 0) {
      return HeadCheck::IoError;
    }
    for (uint32_t i = 0; i < count; i++) {
      if (auto block = reader.At(i)) {
        // An older block was never overwritten, so the writer has not got this far.
        if (head && block->seq < head->seq) {
          return HeadCheck::Confirmed;
        }
        head = block;
        return HeadCheck::Damaged;
      }
    }
    distance += count;
  }

  if (head && head->seq + 1 >= n) {
    // The previous lap wrote every block after the head. A torn write invalidates only the few it covered.
    return closeN == n - 1 ? HeadCheck::Confirmed : HeadCheck::Damaged;
  }

  // First lap: blocks after the head have never been written. Sample them, further apart the further out.
  uint64_t distance = kCheckBlocks;
  while (first + distance < n) {
    uint32_t count = reader.Read(static_cast<uint32_t>(first + distance));
    if (count == 0) {
      return HeadCheck::IoError;
    }
    if (auto block = reader.Newest(count)) {
      head = block;
      return HeadCheck::Damaged;
    }
    distance += std::max<uint64_t>(kRecoveryWindow, std::min<uint64_t>(distance / 4, n / kProbeCount));
  }
  return HeadCheck::Confirmed;
}

// Step 5: the newest of evenly spaced samples, and from there on block by block to the head. False on a read error or when
// `onScan` gave up.
static bool scanHead(RingReader& reader, uint32_t n, Util::FunctionRef<bool()> onScan, std::optional<BlockRef>& head)
{
  // Small rings are read completely. On large ones the spacing grows until sampling costs about as much as reading on.
  uint64_t stride = kRecoveryWindow;
  while (n / stride > std::max<uint64_t>(kMinScanSamples, 2 * stride / kRecoveryWindow)) {
    stride *= 2;
  }

  for (uint64_t position = 0; position < n; position += stride) {
    uint32_t count = onScan() ? reader.Read(static_cast<uint32_t>(position)) : 0;
    if (count == 0) {
      return false;
    }
    auto block = reader.Newest(count);
    if (block && (!head || block->seq > head->seq)) {
      head = block;
    }
  }
  if (!head || stride == kRecoveryWindow) {
    return true;
  }

  // The next sample is past the head, or damaged. Only an older block, or a gap longer than a damaged sample accounts for,
  // ends the walk.
  const uint32_t start = static_cast<uint32_t>(head->seq % n) + 1;
  uint64_t invalidRun  = 0;
  for (uint32_t distance = 0; distance < n - 1 && invalidRun < 2 * stride;) {
    uint32_t count = onScan() ? reader.Read(static_cast<uint32_t>((static_cast<uint64_t>(start) + distance) % n), n - 1 - distance) : 0;
    if (count == 0) {
      return false;
    }
    for (uint32_t i = 0; i < count; i++) {
      auto block = reader.At(i);
      if (!block) {
        invalidRun++;
      } else if (block->seq < head->seq) {
        return true;
      } else {
        head       = block;
        invalidRun = 0;
      }
    }
    distance += count;
  }
  return true;
}

std::optional<RingHead> OpenShock::Diagnostics::SdCard::RecoverHead(BlockDevice& device, const Geometry& geometry, std::span<LogBlock> scratch, Util::FunctionRef<bool()> onScan)
{
  if (scratch.size() < kRecoveryWindow) {
    return std::nullopt;
  }

  const uint32_t n = geometry.ringBlocks;
  RingReader reader(device, geometry, scratch);

  std::optional<BlockRef> head;
  if (!searchHead(reader, n, head)) {
    return std::nullopt;
  }

  bool scanned = false;
  switch (checkHead(reader, n, head)) {
    case HeadCheck::Confirmed:
      break;
    case HeadCheck::Damaged:
      scanned = true;
      if (!scanHead(reader, n, onScan, head)) {
        return std::nullopt;
      }
      break;
    case HeadCheck::IoError:
      return std::nullopt;
  }

  if (!head) {
    return RingHead {.empty = true, .seq = 0, .boot = 0, .scanned = scanned};
  }
  return RingHead {.empty = false, .seq = head->seq, .boot = head->boot, .scanned = scanned};
}

// ---------------------------------------------------------------------------------------------------------------------
// Ring writer

LogRing::LogRing(std::span<LogBlock> buffer) noexcept
  : m_blocks(buffer)
{
}

void LogRing::Open(BlockDevice& device, const Geometry& geometry, const RingHead& head, uint32_t boot)
{
  m_device   = &device;
  m_geometry = geometry;
  m_nextSeq  = head.empty ? 0 : head.seq + 1;
  m_boot     = boot;
  m_sealed   = 0;
  m_fill     = 0;

  m_unwritten = {};
}

void LogRing::Close()
{
  m_device    = nullptr;
  m_sealed    = 0;
  m_fill      = 0;
  m_unwritten = {};
}

void LogRing::countUnwritten(std::size_t bytes)
{
  m_unwritten.records++;
  m_unwritten.bytes += static_cast<uint32_t>(bytes);
}

uint32_t LogRing::deltaMs(uint64_t uptimeMs) const
{
  uint64_t base = m_blocks[m_sealed].uptimeMs;
  return uptimeMs > base ? static_cast<uint32_t>(std::min<uint64_t>(uptimeMs - base, UINT32_MAX)) : 0;
}

std::size_t LogRing::room(uint64_t uptimeMs, bool newBlock)
{
  if (newBlock && m_fill != 0) {
    m_blocks[m_sealed].payloadLen = static_cast<uint16_t>(m_fill);
    m_sealed++;
    m_fill = 0;
  }
  if (m_fill == 0) {
    if (m_sealed >= m_blocks.size()) {
      return 0;
    }
    std::memset(&m_blocks[m_sealed], 0, sizeof(LogBlock));
    m_blocks[m_sealed].uptimeMs = uptimeMs;
  }
  return kBlockPayloadSize - m_fill;
}

uint8_t* LogRing::reserve(RecordType type, uint8_t flags, std::size_t len)
{
  uint8_t* record = m_blocks[m_sealed].payload + m_fill;
  record[0]       = static_cast<uint8_t>(type);
  record[1]       = flags;
  uint16_t len16  = static_cast<uint16_t>(len);
  std::memcpy(record + 2, &len16, sizeof(len16));
  m_fill += kRecordHeaderSize + len;
  return record + kRecordHeaderSize;
}

bool LogRing::Add(RecordType type, std::span<const uint8_t> data, uint64_t uptimeMs, uint8_t flags)
{
  std::size_t need = kRecordHeaderSize + data.size();
  if (need > kBlockPayloadSize) {
    return true;  // Can never fit; the fixed-size record types are all far smaller
  }

  std::size_t space = room(uptimeMs, false);
  if (space < need) {
    space = room(uptimeMs, true);
  }
  if (space < need) {
    return false;
  }

  std::memcpy(reserve(type, flags, data.size()), data.data(), data.size());
  if (type == RecordType::Dropped && data.size() >= 8) {
    uint32_t counts[2];
    std::memcpy(counts, data.data(), sizeof(counts));
    m_unwritten.reportedRecords += counts[0];
    m_unwritten.reportedBytes += counts[1];
  }
  return true;
}

bool LogRing::AddLog(uint8_t level, std::string_view tag, std::string_view message, uint64_t uptimeMs)
{
  tag                    = tag.substr(0, kMaxTagLen);
  const std::size_t base = kRecordHeaderSize + 4 + 1 + 1 + tag.size();  // header, delta_ms, level, tag_len, tag
  const std::size_t full = base + message.size();

  uint8_t flags     = 0;
  std::size_t space = room(uptimeMs, false);
  if (space < full) {
    if (full <= kBlockPayloadSize) {
      space = room(uptimeMs, true);
    } else {
      // Too long for any block: cut to what is left here if that is worth it, otherwise to an empty block.
      if (space < base + kMinCutMessage) {
        space = room(uptimeMs, true);
      }
      flags = kRecordFlagTruncated;
    }
  }
  if (space < base) {
    return false;
  }

  std::size_t messageLen = std::min(message.size(), space - base);
  if (messageLen < message.size()) {
    // Cut on a UTF-8 character boundary
    while (messageLen > 0 && (static_cast<uint8_t>(message[messageLen]) & 0xC0) == 0x80) {
      messageLen--;
    }
    flags = kRecordFlagTruncated;
  }

  uint32_t delta = deltaMs(uptimeMs);
  uint8_t* data  = reserve(RecordType::Log, flags, base - kRecordHeaderSize + messageLen);
  std::memcpy(data, &delta, sizeof(delta));
  data[4] = level;
  data[5] = static_cast<uint8_t>(tag.size());
  std::memcpy(data + 6, tag.data(), tag.size());
  std::memcpy(data + 6 + tag.size(), message.data(), messageLen);
  countUnwritten(base + messageLen);
  return true;
}

bool LogRing::AddTimeSync(int64_t unixUs, TimeSource source, uint64_t uptimeMs)
{
  static constexpr std::size_t kLen = 16;
  std::size_t space                 = room(uptimeMs, false);
  if (space < kRecordHeaderSize + kLen) {
    space = room(uptimeMs, true);
  }
  if (space < kRecordHeaderSize + kLen) {
    return false;
  }

  uint32_t delta = deltaMs(uptimeMs);
  uint8_t* data  = reserve(RecordType::TimeSync, 0, kLen);
  std::memset(data, 0, kLen);
  std::memcpy(data, &delta, sizeof(delta));
  std::memcpy(data + 4, &unixUs, sizeof(unixUs));
  data[12] = static_cast<uint8_t>(source);
  countUnwritten(kRecordHeaderSize + kLen);
  return true;
}

bool LogRing::Flush()
{
  if (m_device == nullptr) {
    return false;
  }

  if (m_fill != 0) {
    m_blocks[m_sealed].payloadLen = static_cast<uint16_t>(m_fill);
    m_sealed++;
    m_fill = 0;
  }
  if (m_sealed == 0) {
    return true;
  }

  const uint32_t n = m_geometry.ringBlocks;
  for (uint32_t i = 0; i < m_sealed; i++) {
    LogBlock& block = m_blocks[i];
    block.magic     = kBlockMagic;
    block.epoch     = m_geometry.epoch;
    block.seq       = m_nextSeq + i;
    block.boot      = m_boot;
    block.flags     = 0;
    sealSector(block);
  }

  // One write, or two where the run crosses the end of the ring.
  uint32_t position   = static_cast<uint32_t>(m_nextSeq % n);
  uint32_t first      = std::min(m_sealed, n - position);
  const uint8_t* data = reinterpret_cast<const uint8_t*>(m_blocks.data());
  if (!m_device->WriteSectors(m_geometry.RingLba(position), data, first)) {
    return false;
  }
  if (first < m_sealed && !m_device->WriteSectors(m_geometry.RingLba(0), data + first * kSectorSize, m_sealed - first)) {
    return false;
  }

  m_nextSeq += m_sealed;
  m_sealed    = 0;
  m_unwritten = {};
  return true;
}

FlushResult OpenShock::Diagnostics::SdCard::FlushOrReconnect(LogRing& ring, BlockDevice& device, const Geometry& geometry, const CardId& id, Util::FunctionRef<bool()> reconnect)
{
  if (ring.Flush()) {
    return FlushResult::Ok;
  }
  if (!reconnect()) {
    return FlushResult::Failed;
  }

  if (device.Id() != id) {
    return FlushResult::DifferentCard;
  }
  Classification cls = Classify(device);
  if (cls.cardClass == CardClass::IoError) {
    return FlushResult::Failed;
  }
  if (cls.cardClass != CardClass::Ours || cls.geometry != geometry) {
    return FlushResult::DifferentCard;
  }
  return ring.Flush() ? FlushResult::Ok : FlushResult::Failed;
}

// ---------------------------------------------------------------------------------------------------------------------
// Dump slots

bool DumpStore::Open(BlockDevice& device, const Geometry& geometry)
{
  m_device   = &device;
  m_geometry = geometry;
  m_head.reset();

  for (uint32_t slot = 0; slot < kSlotCount; slot++) {
    SlotHeader header;
    if (!device.ReadSector(Geometry::SlotLba(slot), reinterpret_cast<uint8_t*>(&header))) {
      m_device = nullptr;
      return false;
    }
    bool valid = header.magic == kSlotMagic && header.epoch == geometry.epoch && header.crc32 == SectorCrc(&header) && header.seq % kSlotCount == slot;
    if (valid && (!m_head || header.seq > m_head->seq)) {
      m_head = header;
    }
  }

  return true;
}

std::optional<uint32_t> DumpStore::Checksum(uint32_t size, ObjectReader reader, std::span<uint8_t> scratch)
{
  uint32_t crc = 0;
  for (uint32_t offset = 0; offset < size;) {
    std::size_t len = std::min<std::size_t>(scratch.size(), size - offset);
    if (!reader(offset, scratch.data(), len)) {
      return std::nullopt;
    }
    crc = OpenShock::Checksum::Crc32(scratch.first(len), crc);
    offset += static_cast<uint32_t>(len);
  }
  return crc;
}

std::optional<uint32_t> DumpStore::storedChecksum(uint32_t slot, uint32_t size, std::span<uint8_t> scratch)
{
  const uint32_t dataLba = Geometry::SlotLba(slot) + 1;
  auto readSlot          = [&](uint32_t offset, uint8_t* out, std::size_t len) {
    // Whole sectors into `out`, which is always the start of the sector-aligned scratch
    return m_device->ReadSectors(dataLba + offset / kSectorSize, out, static_cast<uint32_t>((len + kSectorSize - 1) / kSectorSize));
  };
  return Checksum(size, readSlot, scratch.first(scratch.size() - scratch.size() % kSectorSize));
}

bool DumpStore::HeadHolds(uint32_t size, uint32_t dataCrc32, std::span<const uint8_t, 32> appElfSha256, std::span<uint8_t> scratch)
{
  if (m_device == nullptr || !m_head || scratch.size() < kSectorSize || size > kSlotDataBytes) {
    return false;
  }
  if (m_head->size != size || m_head->dataCrc32 != dataCrc32 || std::memcmp(m_head->appElfSha256, appElfSha256.data(), appElfSha256.size()) != 0) {
    return false;
  }
  return storedChecksum(static_cast<uint32_t>(m_head->seq % kSlotCount), size, scratch) == dataCrc32;
}

std::optional<SlotHeader> DumpStore::Store(SlotHeader header, uint32_t size, ObjectReader reader, std::span<uint8_t> scratch)
{
  const std::size_t chunk = scratch.size() - scratch.size() % kSectorSize;
  if (m_device == nullptr || size > kSlotDataBytes || chunk == 0) {
    return std::nullopt;
  }

  const uint64_t seq  = NextSeq();
  const uint32_t slot = static_cast<uint32_t>(seq % kSlotCount);
  const uint32_t lba  = Geometry::SlotLba(slot);

  // A zeroed header first invalidates the object the slot held.
  std::memset(scratch.data(), 0, kSectorSize);
  if (!m_device->WriteSector(lba, scratch.data())) {
    return std::nullopt;
  }

  uint32_t crc = 0;
  for (uint32_t offset = 0; offset < size;) {
    std::size_t len     = std::min<std::size_t>(chunk, size - offset);
    std::size_t sectors = (len + kSectorSize - 1) / kSectorSize;
    std::memset(scratch.data(), 0, sectors * kSectorSize);
    if (!reader(offset, scratch.data(), len)) {
      return std::nullopt;
    }
    crc = OpenShock::Checksum::Crc32(scratch.first(len), crc);
    if (!m_device->WriteSectors(lba + 1 + offset / kSectorSize, scratch.data(), static_cast<uint32_t>(sectors))) {
      return std::nullopt;
    }
    offset += static_cast<uint32_t>(len);
  }

  // Before the commit, so that a valid header never sits in front of data that didn't make it.
  if (storedChecksum(slot, size, scratch) != crc) {
    return std::nullopt;
  }

  header.magic     = kSlotMagic;
  header.epoch     = m_geometry.epoch;
  header.seq       = seq;
  header.size      = size;
  header.dataCrc32 = crc;
  std::memset(header.reserved0, 0, sizeof(header.reserved0));
  std::memset(header.reserved1, 0, sizeof(header.reserved1));
  sealSector(header);

  // The commit.
  if (!writeVerified(*m_device, lba, &header)) {
    // Take the header back if the card still lets us. HeadHolds() checks the data in case it doesn't.
    std::memset(scratch.data(), 0, kSectorSize);
    m_device->WriteSector(lba, scratch.data());
    return std::nullopt;
  }

  m_head = header;
  return header;
}
