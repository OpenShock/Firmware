// Replacing the table on flash, with its reads and writes failing: a table that parses must always be there when it
// returns, and no more erases than it takes, since each one is a window in which a power cut bricks the hub.
#include "unity.h"

#include "Hashing.h"
#include "partition_layout/Replace.h"

#include <cstring>
#include <deque>

using namespace OpenShock;
namespace PT = OpenShock::PartitionTable;

namespace {
  PT::Bytes MakeTable(const char* label)
  {
    PT::Bytes bytes;
    bytes.fill(0xFF);
    memset(bytes.data(), 0, PT::kEntrySize);
    bytes[0] = PT::kMagic & 0xFF;
    bytes[1] = PT::kMagic >> 8;
    bytes[2] = PT::kTypeData;
    memcpy(&bytes[12], label, strlen(label));
    bytes[32] = PT::kMd5Magic & 0xFF;
    bytes[33] = PT::kMd5Magic >> 8;
    MD5::Digest digest {};
    TEST_ASSERT_TRUE(MD5::compute(bytes.data(), PT::kEntrySize, digest));
    memcpy(&bytes[48], digest.data(), digest.size());
    return bytes;
  }

  enum class W {
    Ok,
    NotStarted,  // fails before the erase
    Erased,      // fails after it
    Silent,      // reports success, but something else is on flash
  };

  struct FakeFlash final : PT::TableFlash {
    PT::Bytes flash;
    std::deque<W> writes;    // what the next writes do; Ok after that
    std::deque<bool> reads;  // whether the next reads go through; they do after that
    int erases = 0;
    int waits  = 0;

    bool Read(PT::Bytes& out) override
    {
      if (!reads.empty()) {
        const bool ok = reads.front();
        reads.pop_front();
        if (!ok) return false;
      }
      out = flash;
      return true;
    }
    bool Write(const PT::Bytes& table) override
    {
      W result = W::Ok;
      if (!writes.empty()) {
        result = writes.front();
        writes.pop_front();
      }
      if (result == W::NotStarted) return false;
      ++erases;
      flash = table;
      if (result != W::Ok) flash.fill(0xFF);
      return result != W::Erased;
    }
    void Wait() override { ++waits; }
  };

  const char* Name(PT::ReplaceResult result)
  {
    return result == PT::ReplaceResult::Written ? "Written" : result == PT::ReplaceResult::Restored ? "Restored" : "Untouched";
  }

  struct Run {
    PT::Bytes live = MakeTable("config");
    PT::Bytes next = MakeTable("cfg");
    FakeFlash flash;
    PT::Bytes scratch;

    Run() { flash.flash = live; }

    void expect(PT::ReplaceResult expected, int erases)
    {
      const auto result = PT::Replace(flash, next, live, scratch);
      TEST_ASSERT_EQUAL_STRING(Name(expected), Name(result));
      TEST_ASSERT_TRUE(flash.flash == (result == PT::ReplaceResult::Written ? next : live));
      TEST_ASSERT_EQUAL_INT(erases, flash.erases);
    }
  };
}  // namespace

TEST_CASE("A table is replaced with one erase", "[partition_table][replace]")
{
  Run run;
  run.expect(PT::ReplaceResult::Written, 1);
}

TEST_CASE("Nothing is written over a table that is not the expected one, or cannot be read", "[partition_table][replace]")
{
  {
    Run run;
    run.flash.reads = {false, false, false};
    run.expect(PT::ReplaceResult::Untouched, 0);
  }
  {
    Run run;
    run.next[16] ^= 1;  // would not boot
    run.expect(PT::ReplaceResult::Untouched, 0);
  }
  Run run;
  run.flash.flash = MakeTable("other");
  TEST_ASSERT_EQUAL_STRING("Untouched", Name(PT::Replace(run.flash, run.next, run.live, run.scratch)));
  TEST_ASSERT_EQUAL_INT(0, run.flash.erases);
}

TEST_CASE("A failed read-back is read again, not erased again", "[partition_table][replace]")
{
  {
    Run run;
    run.flash.reads = {true, false, false};
    run.expect(PT::ReplaceResult::Written, 1);
  }
  // No read goes through at all: the write was verified by the OTA path
  Run run;
  run.flash.reads = {true, false, false, false};
  run.expect(PT::ReplaceResult::Written, 1);
}

TEST_CASE("A failed write is retried", "[partition_table][replace]")
{
  for (W failure : {W::Erased, W::Silent}) {
    Run run;
    run.flash.writes = {failure, failure};
    run.expect(PT::ReplaceResult::Written, 3);
  }
}

TEST_CASE("The old table is put back, for as long as it takes", "[partition_table][replace]")
{
  Run run;
  run.flash.writes = {W::Erased, W::Erased, W::Erased, W::Erased, W::Silent, W::Erased, W::NotStarted};
  run.expect(PT::ReplaceResult::Restored, 7);
  TEST_ASSERT_GREATER_THAN_INT(0, run.flash.waits);
}

TEST_CASE("An old table that was never erased is not rewritten", "[partition_table][replace]")
{
  Run run;
  run.flash.writes = {W::NotStarted, W::NotStarted, W::NotStarted};
  run.expect(PT::ReplaceResult::Restored, 0);
}
