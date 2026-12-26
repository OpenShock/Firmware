// The parser and the in-place retype against the 1.x table every fielded hub carries and a corpus of broken copies.
#include "unity.h"

#include "Hashing.h"
#include "partition_layout/PartitionTable.h"

#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace OpenShock;
namespace PT = OpenShock::PartitionTable;

namespace {
  struct Row {
    const char* label;
    uint8_t type;
    uint8_t subtype;
    uint32_t offset;
    uint32_t size;
  };

  // partitions/legacy/ota_4mb_v1.csv
  const std::vector<Row> kV1 = {
    {     "nvs", PT::kTypeData,    PT::kSubtypeDataNvs, 0x009000, 0x005000},
    { "otadata", PT::kTypeData,                   0x00, 0x00E000, 0x002000},
    {    "app0",  PT::kTypeApp,                   0x10, 0x010000, 0x1A0000},
    {    "app1",  PT::kTypeApp,                   0x11, 0x1B0000, 0x1A0000},
    {  "config", PT::kTypeData, PT::kSubtypeDataSpiffs, 0x350000, 0x003000},
    { "static0", PT::kTypeData, PT::kSubtypeDataSpiffs, 0x353000, 0x09D000},
    {"coredump", PT::kTypeData,                   0x03, 0x3F0000, 0x010000},
  };

  void Put32(uint8_t* p, uint32_t value)
  {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(value >> (8 * i));
  }

  // The bytes gen_esp32part.py writes for `rows`: the entries, the MD5 entry, 0xFF to the end.
  PT::Bytes Build(const std::vector<Row>& rows)
  {
    PT::Bytes bytes;
    bytes.fill(0xFF);
    std::size_t pos = 0;
    for (const Row& row : rows) {
      uint8_t* p = bytes.data() + pos;
      p[0]       = PT::kMagic & 0xFF;
      p[1]       = PT::kMagic >> 8;
      p[2]       = row.type;
      p[3]       = row.subtype;
      Put32(p + 4, row.offset);
      Put32(p + 8, row.size);
      memset(p + 12, 0, PT::kLabelSize);
      memcpy(p + 12, row.label, strlen(row.label));
      Put32(p + 28, 0);
      pos += PT::kEntrySize;
    }
    bytes[pos]     = PT::kMd5Magic & 0xFF;
    bytes[pos + 1] = PT::kMd5Magic >> 8;
    MD5::Digest digest {};
    TEST_ASSERT_TRUE(MD5::compute(bytes.data(), pos, digest));
    memcpy(bytes.data() + pos + 16, digest.data(), digest.size());
    return bytes;
  }

  PT::Table ParseOk(std::span<const uint8_t> bytes)
  {
    PT::Table table {};
    auto result = PT::Parse(bytes, table);
    TEST_ASSERT_TRUE_MESSAGE(result.has_value(), result ? "" : PT::ParseErrorName(result.error()));
    return table;
  }

  void ExpectParseError(std::span<const uint8_t> bytes, PT::ParseError expected)
  {
    PT::Table table {};
    auto result = PT::Parse(bytes, table);
    TEST_ASSERT_FALSE_MESSAGE(result.has_value(), "parsed a broken table");
    TEST_ASSERT_EQUAL_STRING(PT::ParseErrorName(expected), PT::ParseErrorName(result.error()));
  }

  void ExpectRetypeError(PT::Bytes bytes, std::string_view label, std::string_view newLabel, PT::RetypeError expected)
  {
    const PT::Bytes before = bytes;
    auto result            = PT::Retype(bytes, label, PT::kTypeData, PT::kSubtypeDataNvs, newLabel);
    TEST_ASSERT_FALSE_MESSAGE(result.has_value(), "retyped what it should not have");
    TEST_ASSERT_EQUAL_STRING(PT::RetypeErrorName(expected), PT::RetypeErrorName(result.error()));
    TEST_ASSERT_TRUE_MESSAGE(bytes == before, "a refused retype changed the table");
  }
}  // namespace

TEST_CASE("The 1.x table parses with its MD5", "[partition_table]")
{
  PT::Table v1 = ParseOk(Build(kV1));
  TEST_ASSERT_EQUAL_size_t(7, v1.count);
  TEST_ASSERT_EQUAL_STRING("nvs", v1.entries[0].label);
  TEST_ASSERT_EQUAL_HEX32(0x9000, v1.entries[0].offset);
  TEST_ASSERT_EQUAL_HEX32(0x5000, v1.entries[0].size);
  TEST_ASSERT_EQUAL_UINT8(PT::kTypeData, v1.entries[0].type);
  TEST_ASSERT_EQUAL_UINT8(PT::kSubtypeDataNvs, v1.entries[0].subtype);
  const PT::Entry* config = v1.Find("config");
  TEST_ASSERT_NOT_NULL(config);
  TEST_ASSERT_EQUAL_UINT8(PT::kSubtypeDataSpiffs, config->subtype);
  TEST_ASSERT_EQUAL_HEX32(0x350000, config->offset);
  TEST_ASSERT_NULL(v1.Find("cfg"));
}

TEST_CASE("A table without an MD5 entry, or with a wrong one, is refused", "[partition_table][corrupt]")
{
  const PT::Bytes good     = Build(kV1);
  const std::size_t md5Pos = kV1.size() * PT::kEntrySize;

  PT::Bytes bytes = good;
  bytes[16] ^= 0x01;  // a byte inside the first entry: the MD5 no longer matches
  ExpectParseError(bytes, PT::ParseError::Md5Mismatch);

  bytes = good;
  memset(bytes.data() + md5Pos, 0xFF, PT::kEntrySize);  // the MD5 entry erased
  ExpectParseError(bytes, PT::ParseError::NoMd5);

  bytes = good;
  bytes[md5Pos + 16] ^= 0x01;  // the digest itself
  ExpectParseError(bytes, PT::ParseError::Md5Mismatch);

  bytes                              = good;
  bytes[md5Pos + PT::kEntrySize + 5] = 0x00;  // garbage after the MD5 entry
  ExpectParseError(bytes, PT::ParseError::Trailing);

  bytes = good;
  memcpy(bytes.data() + md5Pos + PT::kEntrySize, bytes.data(), PT::kEntrySize);  // an entry after the MD5 entry
  ExpectParseError(bytes, PT::ParseError::Trailing);

  PT::Bytes erased;
  erased.fill(0xFF);
  ExpectParseError(erased, PT::ParseError::NoEntries);
  ExpectParseError(std::vector<uint8_t>(10, 0xFF), PT::ParseError::TooShort);
  ExpectParseError(std::span<const uint8_t>(good).first(3 * PT::kEntrySize), PT::ParseError::NoMd5);
}

TEST_CASE("Only the first 0xC00 bytes are the table; whatever follows is ignored", "[partition_table]")
{
  // A read that takes more than the table (the next sector, say): the bytes past kMaxLen are not even looked at,
  // so they need not be erased
  const PT::Bytes good = Build(kV1);
  std::vector<uint8_t> longer(PT::kMaxLen + 0x400, 0x5A);
  memcpy(longer.data(), good.data(), good.size());
  PT::Table table = ParseOk(longer);
  TEST_ASSERT_EQUAL_size_t(kV1.size(), table.count);
  TEST_ASSERT_NOT_NULL(table.Find("static0"));
}

TEST_CASE("A table with no room left for the MD5 entry is refused", "[partition_table][corrupt]")
{
  // kMaxEntries entries fill every slot but the last; one more leaves the MD5 entry nowhere to go
  PT::Bytes bytes;
  bytes.fill(0xFF);
  for (std::size_t i = 0; i <= PT::kMaxEntries; ++i) {
    uint8_t* p = bytes.data() + i * PT::kEntrySize;
    memset(p, 0, PT::kEntrySize);
    p[0] = PT::kMagic & 0xFF;
    p[1] = PT::kMagic >> 8;
    p[2] = PT::kTypeData;
    p[3] = PT::kSubtypeDataNvs;
    Put32(p + 4, 0x9000 + static_cast<uint32_t>(i) * 0x1000);
    Put32(p + 8, 0x1000);
    p[12] = 'p';
  }
  ExpectParseError(bytes, PT::ParseError::TooManyEntries);
}

TEST_CASE("Retyping static0 as www is byte for byte what the packer would write", "[partition_table][retype]")
{
  // The one retype the www migration does: static0 (data/spiffs) becomes www (type 0x40, subtype 0x00), in place
  PT::Bytes bytes = Build(kV1);
  TEST_ASSERT_TRUE(PT::Retype(bytes, "static0", 0x40, 0x00, "www").has_value());

  std::vector<Row> expected = kV1;
  expected[5]               = {"www", 0x40, 0x00, 0x353000, 0x09D000};
  TEST_ASSERT_EQUAL_UINT8_ARRAY(Build(expected).data(), bytes.data(), PT::kMaxLen);

  PT::Table table = ParseOk(bytes);
  TEST_ASSERT_NULL(table.Find("static0"));
  const PT::Entry* www = table.Find("www");
  TEST_ASSERT_NOT_NULL(www);
  TEST_ASSERT_EQUAL_UINT8(0x40, www->type);
  TEST_ASSERT_EQUAL_UINT8(0x00, www->subtype);
  TEST_ASSERT_EQUAL_HEX32(0x353000, www->offset);
  TEST_ASSERT_EQUAL_HEX32(0x09D000, www->size);
}

TEST_CASE("Retype keeps the label when the new one is the same", "[partition_table][retype]")
{
  // The entry's own label is not "taken": only the type and subtype change
  PT::Bytes bytes = Build(kV1);
  TEST_ASSERT_TRUE(PT::Retype(bytes, "config", PT::kTypeData, PT::kSubtypeDataNvs, "config").has_value());

  std::vector<Row> expected = kV1;
  expected[4]               = {"config", PT::kTypeData, PT::kSubtypeDataNvs, 0x350000, 0x003000};
  TEST_ASSERT_EQUAL_UINT8_ARRAY(Build(expected).data(), bytes.data(), PT::kMaxLen);
  TEST_ASSERT_EQUAL_UINT8(PT::kSubtypeDataNvs, ParseOk(bytes).Find("config")->subtype);
}

TEST_CASE("Retype changes one entry's type, subtype and label and re-seals the MD5", "[partition_table][retype]")
{
  PT::Bytes bytes = Build(kV1);
  TEST_ASSERT_TRUE(PT::Retype(bytes, "config", PT::kTypeData, PT::kSubtypeDataNvs, "cfg").has_value());

  // What gen_esp32part.py would write for the retyped table, byte for byte
  std::vector<Row> expected = kV1;
  expected[4]               = {"cfg", PT::kTypeData, PT::kSubtypeDataNvs, 0x350000, 0x003000};
  TEST_ASSERT_EQUAL_UINT8_ARRAY(Build(expected).data(), bytes.data(), PT::kMaxLen);

  PT::Table table = ParseOk(bytes);
  TEST_ASSERT_NULL(table.Find("config"));
  const PT::Entry* cfg = table.Find("cfg");
  TEST_ASSERT_NOT_NULL(cfg);
  TEST_ASSERT_EQUAL_UINT8(PT::kSubtypeDataNvs, cfg->subtype);
  TEST_ASSERT_EQUAL_HEX32(0x350000, cfg->offset);
  TEST_ASSERT_EQUAL_HEX32(0x3000, cfg->size);
}

namespace {
  // The table gen_esp32part.py builds from one of the repository's CSVs, which give every offset
  PT::Bytes BuildCsv(const std::string& name)
  {
    static const std::map<std::string, uint8_t> kTypes = {
      { "app",  PT::kTypeApp},
      {"data", PT::kTypeData}
    };
    static const std::map<std::string, uint8_t> kSubtypes = {
      {   "nvs",    PT::kSubtypeDataNvs},
      {   "ota",                   0x00},
      { "ota_0",                   0x10},
      { "ota_1",                   0x11},
      {"spiffs", PT::kSubtypeDataSpiffs},
      {"coredump",                 0x03}
    };
    std::ifstream file(std::string(PARTITIONS_DIR "/") + name);
    TEST_ASSERT_TRUE_MESSAGE(file.good(), name.c_str());

    std::vector<std::vector<std::string>> lines;
    for (std::string line; std::getline(file, line);) {
      if (line.empty() || line[0] == '#' || line[0] == '\r') continue;
      auto& fields = lines.emplace_back();
      std::stringstream stream(line);
      for (std::string field; std::getline(stream, field, ',');) {
        std::erase_if(field, [](char c) { return c == ' ' || c == '\r'; });
        fields.push_back(field);
      }
    }
    auto number = [](const std::map<std::string, uint8_t>& names, const std::string& field) {
      auto it = names.find(field);
      return it != names.end() ? it->second : static_cast<uint8_t>(std::stoul(field, nullptr, 0));
    };
    std::vector<Row> rows;
    for (const auto& f : lines) {
      rows.push_back({f[0].c_str(), number(kTypes, f[1]), number(kSubtypes, f[2]), static_cast<uint32_t>(std::stoul(f[3], nullptr, 0)), static_cast<uint32_t>(std::stoul(f[4], nullptr, 0))});
    }
    return Build(rows);
  }
}  // namespace

TEST_CASE("The two retypes turn the 1.x table into the one 2.x is built with", "[partition_table][retype]")
{
  TEST_ASSERT_EQUAL_UINT8_ARRAY(BuildCsv("legacy/ota_4mb_v1.csv").data(), Build(kV1).data(), PT::kMaxLen);

  // In either order
  for (bool cfgFirst : {true, false}) {
    PT::Bytes bytes = BuildCsv("legacy/ota_4mb_v1.csv");
    for (bool cfg : {cfgFirst, !cfgFirst}) {
      TEST_ASSERT_TRUE((cfg ? PT::Retype(bytes, "config", PT::kTypeData, PT::kSubtypeDataNvs, "cfg") : PT::Retype(bytes, "static0", 0x40, 0x00, "www")).has_value());
    }
    TEST_ASSERT_EQUAL_UINT8_ARRAY(BuildCsv("ota_4mb.csv").data(), bytes.data(), PT::kMaxLen);
  }
}

TEST_CASE("Retype refuses what it cannot do and leaves the table alone", "[partition_table][retype]")
{
  const PT::Bytes good = Build(kV1);
  ExpectRetypeError(good, "nope", "cfg", PT::RetypeError::NoSuchEntry);
  ExpectRetypeError(good, "config", "static0", PT::RetypeError::LabelTaken);

  PT::Bytes broken = good;
  broken[16] ^= 0x01;
  ExpectRetypeError(broken, "config", "cfg", PT::RetypeError::Unparsable);
}

TEST_CASE("Retype takes a label of the full 16 bytes and refuses a longer one", "[partition_table][retype]")
{
  PT::Bytes bytes = Build(kV1);
  TEST_ASSERT_TRUE(PT::Retype(bytes, "config", PT::kTypeData, PT::kSubtypeDataNvs, "sixteen-chars-xx").has_value());
  TEST_ASSERT_NOT_NULL(ParseOk(bytes).Find("sixteen-chars-xx"));

  ExpectRetypeError(Build(kV1), "config", "seventeen-chars-x", PT::RetypeError::LabelTooLong);
}
