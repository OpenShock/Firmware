#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>

// Low-level serial transport for the device console (UART0 or USB-Serial-JTAG,
// selected by the ESP-IDF console sdkconfig). This is a foundation-layer
// component: it owns the raw byte I/O to the port and depends on nothing above
// the IDF drivers, so `logging` can write through it without a dependency cycle.
namespace OpenShock::Serial {
  /**
   * @brief Installs the console driver (UART0 / USB-Serial-JTAG) and routes stdout
   *        through it, unbuffered.
   *        Idempotent.
   *
   * @return true on success, false if the driver could not be installed.
   */
  [[nodiscard]] bool Init();

  /**
   * @brief Non-blocking read of up to @p len bytes from the console.
   *
   * @param buffer Destination buffer.
   * @param len    Maximum number of bytes to read.
   * @return Number of bytes read (0 if none available).
   */
  int Read(uint8_t* buffer, std::size_t len);

  /**
   * @brief Writes @p len raw bytes to the console. Before Init() the bytes go
   *        straight to the ROM serial output (early-boot logging), never C stdio.
   *        After Init() concurrent calls are serialized, so each call's bytes go
   *        out contiguously. Not callable from an ISR.
   *
   * @param data Source buffer.
   * @param len  Number of bytes to write.
   * @return Number of bytes written.
   */
  int Write(const uint8_t* data, std::size_t len);

  /**
   * @brief printf-style Write(). Formats into a stack buffer, and only for long output (e.g. a config dump) into a
   *        heap buffer; if that allocation fails the output is truncated rather than dropped.
   *
   * @return Number of bytes written, or a negative value if formatting failed.
   */
  int VWritef(const char* format, va_list args) __attribute__((format(printf, 1, 0)));

  /**
   * @brief Waits until everything written so far has left the transmit buffer, for at most @p timeoutMs. Call it before
   *        a restart that follows a line someone is waiting for: Write() only queues, and a restart drops the queue.
   *        Returns right away when no USB host is reading.
   *
   * @return Whether the buffer drained in time.
   */
  bool Flush(uint32_t timeoutMs = 500);
}  // namespace OpenShock::Serial
