#pragma once

#include "OpenShock.h"
#include "util/FunctionRef.h"

#include <esp_partition.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace OpenShock {
  namespace detail {
    struct LfsState;  // defined in LfsPartition.cpp; keeps lfs.h out of public headers
  }

  // Mounts a littlefs filesystem directly over a raw esp_partition using the vendored
  // littlefs core, no VFS registration. Behind the 1.x config import and the captive
  // portal's StaticFileServer (both read-only).
  //
  // Not thread-safe: callers that share a partition across tasks must serialize access
  // themselves.
  class LfsPartition {
    DISABLE_COPY(LfsPartition);
    DISABLE_MOVE(LfsPartition);

  public:
    LfsPartition();
    ~LfsPartition();

    // Mount `partition`. When `writable` is false, prog/erase are refused and wear
    // leveling is disabled (correct for a pre-built, read-only image). When `writable`
    // is true and the mount fails, the partition is formatted first if `formatOnFail`.
    bool mount(const esp_partition_t* partition, bool writable, bool formatOnFail = false);
    void unmount();
    bool isMounted() const { return m_mounted; }
    // The partition this is mounted on, or null when not mounted.
    const esp_partition_t* partition() const;

    // True if `path` names anything, file or directory.
    bool exists(const char* path);

    // The size of the regular file at `path`; empty if there is none (a directory does not count).
    std::optional<std::size_t> fileSize(const char* path);

    // Stream a file to `sink` in chunks. Returns false if the file is missing/unreadable
    // or if `sink` returns false (which aborts the stream).
    bool readStream(const char* path, Util::FunctionRef<bool(std::span<const uint8_t>)> sink);

    // Why a whole-file read came back without the file. Only littlefs itself saying that there is no such file is
    // NotFound: an I/O error, a failed allocation or a corrupt directory is Error, and says nothing about the file.
    enum class ReadResult : uint8_t {
      Ok,
      NotFound,
      Error,
    };

    // Read a whole file into `out`; `out` is cleared unless the result is Ok.
    [[nodiscard]] ReadResult readFile(const char* path, std::vector<uint8_t>& out);

    // readFile() for callers that do not care why it failed.
    bool readAll(const char* path, std::vector<uint8_t>& out) { return readFile(path, out) == ReadResult::Ok; }

    // Atomically replace `path` with `data` (write to a temp file, then rename).
    // Writable mounts only.
    bool writeAll(const char* path, std::span<const uint8_t> data);

    // Delete `path`. Writable mounts only.
    bool remove(const char* path);

  private:
    detail::LfsState* m_state;
    bool m_mounted;
  };
}  // namespace OpenShock
