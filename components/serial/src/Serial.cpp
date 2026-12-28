#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "serial/Serial.h"

#include <sdkconfig.h>

#include <esp_err.h>
#include <esp_rom_serial_output.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>

// Select the console backend from the configured primary console.
#if defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)
#define OS_CONSOLE_USJ 1
#include <driver/usb_serial_jtag.h>
#include <driver/usb_serial_jtag_vfs.h>
#elif defined(CONFIG_ESP_CONSOLE_USB_CDC)
// ROM USB-OTG CDC console (ESP32-S2, which has no USB-Serial-JTAG). Driven through
// the low-level console API rather than the cdcacm VFS, which would rewrite the
// "\r\n" our log lines already carry into "\r\r\n"; UART and USJ write raw too.
#define OS_CONSOLE_CDC 1
#include <esp_private/usb_console.h>
#elif defined(CONFIG_ESP_CONSOLE_UART) || defined(CONFIG_ESP_CONSOLE_UART_DEFAULT) || defined(CONFIG_ESP_CONSOLE_UART_CUSTOM)
#define OS_CONSOLE_UART 1
#include <driver/uart.h>
#include <driver/uart_vfs.h>
#endif

using namespace OpenShock;

#if defined(OS_CONSOLE_USJ) || defined(OS_CONSOLE_CDC)
// How long a USB console write may wait for the host to drain it. Once one wait runs out the host is presumed absent
// (a headless hub on USB power) and later writes don't wait at all until one goes through again, so a log line costs
// nothing instead of 50 ms held under s_writeMutex. Same idea as ESP-IDF's USJ VFS (tx_tried_blocking).
static constexpr TickType_t k_usbWriteTimeout = pdMS_TO_TICKS(50);
static std::atomic<bool> s_usbHostStalled     = false;
#endif

// Bounds how long a writer queues behind another; the line is dropped instead of stalling the caller (which may be
// the event loop or the websocket task) without limit.
static constexpr TickType_t k_writeLockTimeout = pdMS_TO_TICKS(500);

// Published with release ordering after s_writeMutex is created, so a writer on another core that sees it set also
// sees the mutex.
static std::atomic<bool> s_initialized = false;

// Serializes writers (the logger and the console) so one Write() never
// interleaves with another, even when it is split into several driver calls.
static StaticSemaphore_t s_writeMutexStorage;
static SemaphoreHandle_t s_writeMutex = nullptr;

// Byte-for-byte write to the ROM serial output. Used before the driver is
// installed (early-boot logging) or when no console driver is configured. This
// is a raw serial write, not C stdio.
static void romWrite(const uint8_t* data, std::size_t len)
{
  for (std::size_t i = 0; i < len; i++) {
    esp_rom_output_putc(static_cast<char>(data[i]));
  }
}

bool Serial::Init()
{
  if (s_initialized) {
    return true;
  }

#if defined(OS_CONSOLE_USJ)
  // A larger TX ring absorbs bursts while the host reads; RX stays small (console commands)
  usb_serial_jtag_driver_config_t cfg = {.tx_buffer_size = CONFIG_OPENSHOCK_SERIAL_USJ_TX_BUFFER_SIZE, .rx_buffer_size = CONFIG_OPENSHOCK_SERIAL_RX_BUFFER_SIZE};

  esp_err_t err = usb_serial_jtag_driver_install(&cfg);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    return false;
  }
  usb_serial_jtag_vfs_use_driver();
#elif defined(OS_CONSOLE_UART)
  // With a TX ring buffer, uart_write_bytes returns once the bytes are queued instead of waiting ~9 ms per 100-byte
  // line at 115200 baud, so logging no longer stalls the caller (event loop, httpd, ...). OS_PANIC waits 5 s before
  // restarting, which lets the buffer drain; only OS_PANIC_INSTANT can lose its last line.
  esp_err_t err = uart_driver_install(static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM), CONFIG_OPENSHOCK_SERIAL_RX_BUFFER_SIZE, CONFIG_OPENSHOCK_SERIAL_UART_TX_BUFFER_SIZE, 0, nullptr, 0);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    return false;
  }
  uart_vfs_dev_use_driver(CONFIG_ESP_CONSOLE_UART_NUM);
#endif
  // OS_CONSOLE_CDC: the startup code already brought the ROM CDC console up.

  s_writeMutex = xSemaphoreCreateMutexStatic(&s_writeMutexStorage);

  // OpenShock's own output goes through Write(); keep stdout unbuffered so anything
  // still printing through C stdio (e.g. ESP-IDF's logs) isn't held back either.
  std::setvbuf(stdout, nullptr, _IONBF, 0);

  s_initialized.store(true, std::memory_order_release);
  return true;
}

int Serial::Read(uint8_t* buffer, std::size_t len)
{
  if (buffer == nullptr || len == 0) {
    return 0;
  }

#if defined(OS_CONSOLE_USJ)
  int read = usb_serial_jtag_read_bytes(buffer, static_cast<uint32_t>(len), 0);
#elif defined(OS_CONSOLE_UART)
  int read = uart_read_bytes(static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM), buffer, static_cast<uint32_t>(len), 0);
#elif defined(OS_CONSOLE_CDC)
  int read = static_cast<int>(esp_usb_console_read_buf(reinterpret_cast<char*>(buffer), len));
#else
  int read = 0;
#endif

  return read < 0 ? 0 : read;
}

// Writes to the installed console driver. Called with s_writeMutex held.
static int driverWrite(const uint8_t* data, std::size_t len)
{
#if defined(OS_CONSOLE_USJ)
  if (!usb_serial_jtag_is_connected()) {
    return 0;  // Nobody is listening; don't fill the ring and then wait on it
  }

  // The driver queues each call into its TX ring buffer as a single item and rejects
  // anything larger than the buffer outright, so feed it buffer-sized chunks. The timeout covers the whole write, not
  // each chunk, so a slowly drained long message can't hold s_writeMutex for longer than that.
  TickType_t timeout = s_usbHostStalled.load(std::memory_order_relaxed) ? 0 : k_usbWriteTimeout;
  TickType_t started = xTaskGetTickCount();
  std::size_t sent   = 0;
  while (sent < len) {
    TickType_t elapsed = xTaskGetTickCount() - started;  // Unsigned: wrap-safe
    std::size_t chunk  = std::min(len - sent, static_cast<std::size_t>(CONFIG_OPENSHOCK_SERIAL_USJ_TX_BUFFER_SIZE));
    int n              = usb_serial_jtag_write_bytes(data + sent, chunk, elapsed < timeout ? timeout - elapsed : 0);
    if (n <= 0) {
      s_usbHostStalled.store(true, std::memory_order_relaxed);
      break;
    }
    sent += static_cast<std::size_t>(n);
  }
  if (sent == len) {
    s_usbHostStalled.store(false, std::memory_order_relaxed);
  }
  return static_cast<int>(sent);
#elif defined(OS_CONSOLE_UART)
  return uart_write_bytes(static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM), data, len);
#elif defined(OS_CONSOLE_CDC)
  // write_buf never blocks: it takes what fits in its TX buffer and returns 0 while the
  // host isn't draining it. Retry for up to k_usbWriteTimeout (as the USJ path waits), then flush so
  // prompts without a trailing newline go out too.
  // Elapsed-time check: comparing against an absolute deadline breaks when the tick counter wraps.
  TickType_t timeout = s_usbHostStalled.load(std::memory_order_relaxed) ? 0 : k_usbWriteTimeout;
  std::size_t sent   = 0;
  TickType_t started = xTaskGetTickCount();
  while (sent < len) {
    ssize_t n = esp_usb_console_write_buf(reinterpret_cast<const char*>(data + sent), len - sent);
    if (n < 0) {
      break;
    }
    if (n == 0) {
      if (xTaskGetTickCount() - started >= timeout) {
        s_usbHostStalled.store(true, std::memory_order_relaxed);
        break;
      }
      vTaskDelay(1);
      continue;
    }
    sent += static_cast<std::size_t>(n);
  }
  if (sent == len) {
    s_usbHostStalled.store(false, std::memory_order_relaxed);
  }
  esp_usb_console_flush();
  return static_cast<int>(sent);
#else
  romWrite(data, len);
  return static_cast<int>(len);
#endif
}

int Serial::VWritef(const char* format, va_list args)
{
  char stackBuf[256];

  // vsnprintf consumes the va_list, and a long line needs a second pass
  va_list retryArgs;
  va_copy(retryArgs, args);

  int len = vsnprintf(stackBuf, sizeof(stackBuf), format, args);
  if (len <= 0 || static_cast<std::size_t>(len) < sizeof(stackBuf)) {
    va_end(retryArgs);
    return len <= 0 ? len : Write(reinterpret_cast<const uint8_t*>(stackBuf), static_cast<std::size_t>(len));
  }

  char* heapBuf = static_cast<char*>(malloc(static_cast<std::size_t>(len) + 1));
  if (heapBuf == nullptr) {
    va_end(retryArgs);
    return Write(reinterpret_cast<const uint8_t*>(stackBuf), sizeof(stackBuf) - 1);
  }

  vsnprintf(heapBuf, static_cast<std::size_t>(len) + 1, format, retryArgs);
  va_end(retryArgs);

  int written = Write(reinterpret_cast<const uint8_t*>(heapBuf), static_cast<std::size_t>(len));
  free(heapBuf);
  return written;
}

int Serial::Write(const uint8_t* data, std::size_t len)
{
  if (data == nullptr || len == 0) {
    return 0;
  }

  if (!s_initialized.load(std::memory_order_acquire)) {
    romWrite(data, len);
    return static_cast<int>(len);
  }

  if (xSemaphoreTake(s_writeMutex, k_writeLockTimeout) != pdTRUE) {
    return 0;  // Dropped: another writer is stuck on the console
  }
  int written = driverWrite(data, len);
  xSemaphoreGive(s_writeMutex);

  return written < 0 ? 0 : written;
}

bool Serial::Flush(uint32_t timeoutMs)
{
  if (!s_initialized.load(std::memory_order_acquire)) {
    return true;  // The ROM output is synchronous
  }

  // Held while draining, so other tasks' log lines can't keep refilling the buffer. The timeout covers both waits.
  TickType_t timeout = pdMS_TO_TICKS(timeoutMs);
  TickType_t started = xTaskGetTickCount();
  if (xSemaphoreTake(s_writeMutex, timeout) != pdTRUE) {
    return false;
  }
  TickType_t elapsed   = xTaskGetTickCount() - started;  // Unsigned: wrap-safe
  TickType_t remaining = elapsed < timeout ? timeout - elapsed : 0;

#if defined(OS_CONSOLE_USJ)
  bool drained = usb_serial_jtag_is_connected() && !s_usbHostStalled.load(std::memory_order_relaxed) && usb_serial_jtag_wait_tx_done(remaining) == ESP_OK;
#elif defined(OS_CONSOLE_UART)
  bool drained = uart_wait_tx_done(static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM), remaining) == ESP_OK;
#elif defined(OS_CONSOLE_CDC)
  // The console reports neither how much is left nor when the host took it. At most one 64-byte packet is held back, so
  // keep offering it for a moment, which is plenty for a host that is reading.
  static constexpr TickType_t k_cdcDrainTime = pdMS_TO_TICKS(20);
  bool drained                               = !s_usbHostStalled.load(std::memory_order_relaxed);
  for (TickType_t left = drained ? std::min(remaining, k_cdcDrainTime) : 0; left > 0; left--) {
    esp_usb_console_flush();
    vTaskDelay(1);
  }
#else
  (void)remaining;
  bool drained = true;
#endif

  xSemaphoreGive(s_writeMutex);
  return drained;
}
