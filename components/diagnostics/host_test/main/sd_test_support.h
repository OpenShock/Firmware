#pragma once

// A card in memory, and what the SD card tests need to look at what was written to it.

#include "unity.h"

#include "sdcard/SdLayout.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace SdTest {
  using namespace OpenShock::Diagnostics::SdCard;

  using Sector = std::array<uint8_t, kSectorSize>;

  // A sparse card: sectors never written read as `fill`.
  class MemoryDevice final : public BlockDevice {
  public:
    explicit MemoryDevice(uint32_t sectors, uint8_t fill = 0x00, int serial = 1)
      : m_sectors(sectors)
      , m_fill(fill)
      , m_serial(serial)
    {
    }

    CardId Id() const override
    {
      CardId id;
      id.serial = m_serial;
      return id;
    }
    uint32_t SectorCount() const override { return m_sectors; }

    bool ReadSector(uint32_t lba, uint8_t* out) override { return ReadSectors(lba, out, 1); }
    bool WriteSector(uint32_t lba, const uint8_t* in) override { return WriteSectors(lba, in, 1); }

    bool ReadSectors(uint32_t lba, uint8_t* out, uint32_t count) override
    {
      reads++;
      if (onRead) {
        onRead();
      }
      if (failReads || lba >= m_sectors || count > m_sectors - lba) {
        return false;
      }
      for (uint32_t i = 0; i < count; i++) {
        auto it = data.find(lba + i);
        if (it == data.end()) {
          std::memset(out + i * kSectorSize, m_fill, kSectorSize);
        } else {
          std::memcpy(out + i * kSectorSize, it->second.data(), kSectorSize);
        }
      }
      return true;
    }

    bool WriteSectors(uint32_t lba, const uint8_t* in, uint32_t count) override
    {
      writes++;
      if (onWrite) {
        onWrite();
      }
      if (failWrites || lba >= m_sectors || count > m_sectors - lba) {
        return false;
      }
      for (uint32_t i = 0; i < count; i++) {
        std::memcpy(data[lba + i].data(), in + i * kSectorSize, kSectorSize);
        if (badSector == lba + i) {
          Corrupt(lba + i);
        }
      }
      return true;
    }

    void Corrupt(uint32_t lba) { data[lba][100] ^= 0xFF; }

    std::map<uint32_t, Sector> data;
    uint64_t reads  = 0;  // Operations, not sectors
    uint64_t writes = 0;
    bool failReads  = false;
    bool failWrites = false;
    std::optional<uint32_t> badSector;  // Stores something else than what is written to it
    std::function<void()> onRead;
    std::function<void()> onWrite;

  private:
    uint32_t m_sectors;
    uint8_t m_fill;
    int m_serial;
  };

  inline constexpr uint32_t kTestEpoch = 0x0BADC0DE;

  inline FormatInfo testFormatInfo(uint32_t epoch = kTestEpoch)
  {
    FormatInfo info {};
    info.epoch           = epoch;
    info.diskSignature   = 0x5EED1234;
    info.formatUnixS     = 1'790'000'000;
    const uint8_t mac[6] = {0x02, 0x00, 0x5E, 0x10, 0x20, 0x30};
    std::memcpy(info.mac, mac, sizeof(mac));
    info.fwVersion = "1.6.0-test";
    info.board     = "Host-Test-Board";
    return info;
  }

  inline LogBlock readBlock(MemoryDevice& device, const Geometry& geometry, uint32_t position)
  {
    LogBlock block;
    TEST_ASSERT_TRUE(device.ReadSector(geometry.RingLba(position), reinterpret_cast<uint8_t*>(&block)));
    return block;
  }

  struct Record {
    RecordType type;
    uint8_t flags;
    std::vector<uint8_t> data;
  };

  inline std::vector<Record> parseRecords(const LogBlock& block)
  {
    std::vector<Record> records;
    std::size_t pos = 0;
    while (pos + kRecordHeaderSize <= block.payloadLen) {
      uint16_t len;
      std::memcpy(&len, block.payload + pos + 2, 2);
      auto type = static_cast<RecordType>(block.payload[pos]);
      if (type == RecordType::Invalid || type == RecordType::End) {
        break;
      }
      const uint8_t* data = block.payload + pos + kRecordHeaderSize;
      records.push_back(Record {type, block.payload[pos + 1], std::vector<uint8_t>(data, data + len)});
      pos += kRecordHeaderSize + len;
    }
    TEST_ASSERT_EQUAL(block.payloadLen, pos);
    return records;
  }

  inline std::string logMessage(const Record& record)
  {
    uint8_t tagLen = record.data[5];
    return std::string(record.data.begin() + 6 + tagLen, record.data.end());
  }
}  // namespace SdTest
