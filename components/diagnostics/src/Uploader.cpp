#include <freertos/FreeRTOS.h>

#include "Internal.h"

const char* const TAG = "DiagUpload";

#include "BackendConfig.h"
#include "BoardDescriptor.h"
#include "Coredump.h"
#include "diagnostics/Diagnostics.h"
#include "diagnostics/DiagnosticsConfig.h"
#include "http/HTTPRequestManager.h"
#include "Logging.h"
#include "OpenShock.h"

#include <esp_system.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <utility>

using namespace OpenShock;
using namespace OpenShock::Diagnostics;

// Upload endpoints, on CONFIG_OPENSHOCK_DIAG_UPLOAD_DOMAIN. When that is the backend the hub is linked to they take the
// hub token in the DeviceToken header, like the other /device endpoints; elsewhere they get no token.
static constexpr std::string_view kCoredumpPath = "/1/device/diagnostics/coredump";  // application/octet-stream: the raw ELF coredump
static constexpr std::string_view kLogsPath     = "/1/device/diagnostics/logs";      // text/plain: log lines, oldest first

static constexpr std::array<uint16_t, 4> kAcceptedCodes = {200, 201, 202, 204};
static constexpr uint32_t kCoredumpTimeoutMs            = 60'000;
static constexpr uint32_t kLogsTimeoutMs                = 20'000;

static bool sameDomain(std::string_view a, std::string_view b)
{
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
}

struct Target {
  std::string uri;
  std::map<std::string, std::string> headers;
};

// Where an upload goes, with the headers every upload carries: who is sending, and what it runs. The hub token goes
// along only when the upload domain is the backend the hub is linked to.
static std::optional<Target> uploadTarget(std::string_view path, const char* contentType, const char*& result)
{
  constexpr std::string_view domain = CONFIG_OPENSHOCK_DIAG_UPLOAD_DOMAIN;

  Target target;
  target.uri     = "https://" + std::string(domain) + std::string(path);
  target.headers = {
    {            "Content-Type",                                 contentType},
    {    "X-OpenShock-Firmware",                       Constants::FW_VERSION},
    {       "X-OpenShock-Board",                  std::string(Board::Name())},
    {        "X-OpenShock-Chip",                  std::string(Board::Chip())},
    {"X-OpenShock-Reset-Reason", Detail::ResetReasonName(esp_reset_reason())},
  };

  auto backend = Config::GetBackendConfig();
  if (sameDomain(domain, backend.domain) && !backend.authToken.empty()) {
    target.headers["DeviceToken"] = std::move(backend.authToken);
  }
  return target;
}

static bool uploadCoredump(const char*& result)
{
  auto target = uploadTarget(kCoredumpPath, "application/octet-stream", result);
  if (!target) {
    return false;
  }
  auto& headers = target->headers;

  Detail::LockCoredump();
  auto image = Coredump::Find();
  if (!image) {
    bool gone = image.error() == Coredump::FindError::NotStored;
    if (gone) {
      Detail::ForgetCoredump();  // Or it would stay due, and every attempt "succeed"
    } else {
      result = "crash dump unreadable";
    }
    Detail::UnlockCoredump();
    return gone;
  }
  // The dump names the build that crashed (its ELF SHA-256), which after an OTA update is not the running one.
  if (auto summary = Coredump::GetSummary()) {
    headers["X-OpenShock-Crash-Elf-Sha256"] = summary->elfSha256;
    headers["X-OpenShock-Crash-Task"]       = summary->excTask;
  }
  if (std::string reason = Coredump::PanicReason(); !reason.empty()) {
    headers["X-OpenShock-Panic-Reason"] = std::move(reason);
  }
  Detail::UnlockCoredump();

  // Locked per chunk, not for the request, which can take a minute: `diag erase` waits for the lock on the task that also
  // handles the console's stop commands. It goes ahead between two chunks, and the next one cancels the upload.
  bool cancelled = false;
  HTTP::Client client;
  auto response = client.Upload(target->uri, headers, image->size, [&image, &cancelled](std::size_t offset, uint8_t* buffer, std::size_t capacity) -> int {
    if (!Config::GetDiagnosticsConfig().coredumpUpload) {
      cancelled = true;
      return -1;
    }
    Detail::LockCoredump();
    cancelled = !Detail::CoredumpStored();
    bool ok   = !cancelled && Coredump::Read(*image, static_cast<uint32_t>(offset), buffer, capacity);
    Detail::UnlockCoredump();
    return ok ? static_cast<int>(capacity) : -1;
  }, kAcceptedCodes, kCoredumpTimeoutMs);

  if (cancelled) {
    result = "crash dump upload cancelled";
    return true;  // Erased, or no longer opted in: nothing left to retry
  }
  if (response.result != HTTP::RequestResult::Success) {
    OS_LOGW(TAG, "Crash dump upload failed: %s (%d)", response.ResultToString(), response.code);
    result = "crash dump upload failed";
    return false;
  }

  OS_LOGI(TAG, "Uploaded the crash dump (%zu bytes)", image->size);
  Detail::MarkCoredumpDelivered(Detail::SinkBackend);
  return true;
}

static bool uploadLogs(const char*& result)
{
  const std::size_t capacity = CONFIG_OPENSHOCK_DIAG_LOG_BUFFER_SIZE;
  std::unique_ptr<char[]> buffer(new (std::nothrow) char[capacity + 64]);
  if (buffer == nullptr) {
    result = "out of memory";
    return false;
  }

  // The opt-in may have changed since the last Update(): what a lowered level no longer covers goes first.
  Detail::RefreshUploadSettings();
  Detail::LogSnapshot log = Detail::PeekLog(buffer.get() + 64, capacity);
  if (log.len == 0) {
    return true;
  }

  // Lines lost to the ring overflowing are owned up to at the top of the upload.
  char* body       = buffer.get() + 64;
  std::size_t size = log.len;
  if (log.from > log.consumed) {
    int n = snprintf(buffer.get(), 64, "[... %llu bytes lost ...]\r\n", static_cast<unsigned long long>(log.from - log.consumed));
    n     = std::clamp(n, 0, 63);
    body -= n;
    std::memmove(body, buffer.get(), static_cast<std::size_t>(n));
    size += static_cast<std::size_t>(n);
  }

  auto target = uploadTarget(kLogsPath, "text/plain; charset=utf-8", result);
  if (!target) {
    return false;
  }

  bool cancelled = false;
  HTTP::Client client;
  auto response = client.Upload(target->uri, target->headers, size, [body, size, &log, &cancelled](std::size_t offset, uint8_t* out, std::size_t outCapacity) -> int {
    auto level = Config::GetDiagnosticsConfig().logUploadLevel;
    if (level == DiagnosticsLogLevel::None || std::to_underlying(level) < log.level) {
      cancelled = true;
      return -1;
    }
    std::size_t n = std::min(outCapacity, size - offset);
    std::memcpy(out, body + offset, n);
    return static_cast<int>(n);
  }, kAcceptedCodes, kLogsTimeoutMs);

  if (cancelled) {
    result = "log upload cancelled";
    return true;  // The level was lowered below what these lines were captured at; they are purged from the ring too
  }
  if (response.result != HTTP::RequestResult::Success) {
    OS_LOGW(TAG, "Log upload failed: %s (%d)", response.ResultToString(), response.code);
    result = "log upload failed";
    return false;
  }

  Detail::ConsumeLog(log.from + log.len);
  return true;
}

bool Detail::RunUploads(const char*& result)
{
  result  = "ok";
  bool ok = true;

  if (Config::GetDiagnosticsConfig().coredumpUpload && CoredumpAwaitingBackend()) {
    ok = uploadCoredump(result) && ok;
  }
  if (Config::GetDiagnosticsConfig().logUploadLevel != DiagnosticsLogLevel::None && GetStatus().pendingLogBytes > 0) {
    ok = uploadLogs(result) && ok;
  }

  return ok;
}
