#pragma once

// How a partition table on flash is replaced by another, apart from the flash access itself (LiveTable.cpp), so the
// host tests can fail every step of it.

#include "partition_layout/PartitionTable.h"

#include <cstdint>

namespace OpenShock::PartitionTable {
  enum class ReplaceResult : uint8_t {
    Written,    // `next` is on flash
    Restored,   // `next` would not stick; `live` is on flash
    Untouched,  // could not even start: the table on flash was never touched
  };

  class TableFlash {
  public:
    virtual bool Read(Bytes& out)          = 0;
    virtual bool Write(const Bytes& table) = 0;  // erases and writes the sector; true when the write was verified
    virtual void Wait()                    = 0;  // between attempts at something that failed

  protected:
    ~TableFlash() = default;
  };

  /// @brief Writes `next` over the table on `flash`, whose exact bytes are `live`. `scratch` is the read-back buffer,
  ///        the caller's so that nothing has to be allocated once the table has been erased.
  ///
  /// Nothing is written unless the table reads as `live` and both tables parse. Every erase opens a window in which a
  /// power cut bricks the hub, so the table is erased again only when it reads as something other than it should, or
  /// when neither the write nor any read went through. After a few attempts `live` is written back, for as long as it
  /// takes: this never returns while no table that parses is on flash.
  [[nodiscard]] ReplaceResult Replace(TableFlash& flash, const Bytes& next, const Bytes& live, Bytes& scratch);
}  // namespace OpenShock::PartitionTable
