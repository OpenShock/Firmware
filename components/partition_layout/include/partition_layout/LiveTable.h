#pragma once

// The device side of PartitionTable.h: the table this hub's flash holds right now, and the one dangerous write the
// firmware ever makes. Not built for the host tests.

#include "partition_layout/PartitionTable.h"
#include "partition_layout/Replace.h"

namespace OpenShock::PartitionTable {
  /// @brief The raw table at 0x8000; false when the flash read fails.
  bool ReadLiveBytes(Bytes& out);

  /// @brief Writes `next` over the table at 0x8000, whose exact bytes are `live`, and reads it back.
  ///
  /// The caller quiesces first (no NVS, nothing else using the partition API) and restarts after Written: the running
  /// firmware keeps the table it loaded at boot until then. How failures are handled is Replace.h's.
  [[nodiscard]] ReplaceResult Replace(const Bytes& next, const Bytes& live);
}  // namespace OpenShock::PartitionTable
