#include "partition_layout/Replace.h"

#include <memory>
#include <new>

using namespace OpenShock;

namespace {
  constexpr int kWriteAttempts = 3;
  constexpr int kReadAttempts  = 3;

  // False when no read went through: nothing is known about the table then.
  bool readTable(PartitionTable::TableFlash& flash, PartitionTable::Bytes& out)
  {
    for (int attempt = 0; attempt < kReadAttempts; ++attempt) {
      if (attempt > 0) {
        flash.Wait();
      }
      if (flash.Read(out)) {
        return true;
      }
    }
    return false;
  }

  // Writes `table` and tells whether it is on flash. `known` is whether `scratch` holds what is there now.
  bool writeTable(PartitionTable::TableFlash& flash, const PartitionTable::Bytes& table, PartitionTable::Bytes& scratch, bool& known)
  {
    const bool written = flash.Write(table);
    known              = readTable(flash, scratch);
    return known ? scratch == table : written;
  }
}  // namespace

PartitionTable::ReplaceResult PartitionTable::Replace(TableFlash& flash, const Bytes& next, const Bytes& live, Bytes& scratch)
{
  {
    std::unique_ptr<Table> parsed(new (std::nothrow) Table);
    if (parsed == nullptr || !Parse(next, *parsed) || !Parse(live, *parsed)) {
      return ReplaceResult::Untouched;
    }
  }
  if (!readTable(flash, scratch) || scratch != live) {
    return ReplaceResult::Untouched;
  }

  bool known = true;
  for (int attempt = 0; attempt < kWriteAttempts; ++attempt) {
    if (writeTable(flash, next, scratch, known)) {
      return ReplaceResult::Written;
    }
  }

  // A write that failed before its erase left the old table where it was: then there is nothing to put back
  while (!known || scratch != live) {
    if (writeTable(flash, live, scratch, known)) {
      break;
    }
    // Whatever is on flash now may not parse: restarting would brick the hub. Keep trying.
    flash.Wait();
  }
  return ReplaceResult::Restored;
}
