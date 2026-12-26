// Capture, consent and the upload task, against the real config store.
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "unity.h"

#include "BackendConfig.h"
#include "config/Store.h"
#include "diagnostics/Diagnostics.h"
#include "diagnostics/DiagnosticsConfig.h"
#include "fakes.h"
#include "Internal.h"
#include "Temporal.h"

#include <esp_log.h>
#include <nvs_flash.h>

#include <cstdio>
#include <string>

using namespace OpenShock;

namespace {
  constexpr int64_t kHourMs = 60 * 60 * 1000;

  // A software restart: retained memory and flash keep their contents.
  void Reboot()
  {
    Diagnostics::Detail::ForgetCoredump();  // Plain RAM on the device
    esp_log_set_vprintf(&vprintf);
    Config::Init();
    TEST_ASSERT_TRUE(Diagnostics::Init());
  }

  // One pass of the main loop a second later, waiting for the upload task it may have started.
  void Tick(int64_t ms = 1000)
  {
    g_fakeMillis += ms;
    Diagnostics::Update([] { return true; });
    while (Diagnostics::GetStatus().uploadRunning) {
      vTaskDelay(1);
    }
  }

  // A hub past its first boot, with nothing captured, both uploads off, and no wait left from an earlier test.
  void Start()
  {
    Fakes::g = {};
    nvs_flash_deinit_partition("cfg");
    TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_erase_partition("cfg"));
    Reboot();
    TEST_ASSERT_TRUE(Config::GetDiagnosticsCaptureOwner() == Config::DiagnosticsCaptureOwner::Current);
    g_fakeMillis += 2 * kHourMs;
    Tick();
    TEST_ASSERT_EQUAL_UINT64(0, Diagnostics::GetStatus().pendingLogBytes);
    TEST_ASSERT_EQUAL_size_t(0, Fakes::g.requests.size());
  }

  std::string Sent()
  {
    std::string all;
    for (const auto& request : Fakes::g.requests) {
      all += request.body;
    }
    return all;
  }

  void AssertSent(const char* text)
  {
    TEST_ASSERT_NOT_EQUAL_MESSAGE(std::string::npos, Sent().find(text), text);
  }
  void AssertNotSent(const char* text)
  {
    TEST_ASSERT_EQUAL_MESSAGE(std::string::npos, Sent().find(text), text);
  }
}  // namespace

TEST_CASE("Errors are kept for a later opt-in, other lines only at their level", "[upload]")
{
  Start();
  Fakes::Log('E', "early error");
  Fakes::Log('I', "early info");
  Tick();
  TEST_ASSERT_EQUAL_size_t(0, Fakes::g.requests.size());

  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Info));
  Tick();
  Fakes::Log('I', "late info");
  Tick(kHourMs);
  AssertSent("early error");
  AssertSent("late info");
  AssertNotSent("early info");
  TEST_ASSERT_EQUAL_UINT64(0, Diagnostics::GetStatus().pendingLogBytes);
}

TEST_CASE("Lines captured under a higher level are never uploaded under a lower one", "[upload][consent]")
{
  Start();
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Verbose));
  Tick();
  Fakes::g.httpFails = true;
  Fakes::Log('V', "verbose line");

  // verbose -> none -> error, with a pass of the main loop in between
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::None));
  Tick();
  TEST_ASSERT_EQUAL_UINT64(0, Diagnostics::GetStatus().pendingLogBytes);
  Fakes::g.httpFails = false;
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Error));
  Fakes::Log('E', "first error");
  Tick(kHourMs);
  AssertSent("first error");
  AssertNotSent("verbose line");

  // ... and without one: the ring only ever sees verbose -> error
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Verbose));
  Tick();
  Fakes::Log('V', "verbose line");
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::None));
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Error));
  Tick(kHourMs);
  AssertNotSent("verbose line");
}

TEST_CASE("Consent lowered just before a restart still purges the retained lines", "[upload][consent]")
{
  Start();
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Verbose));
  Tick();
  Fakes::Log('V', "verbose line");
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Error));
  Reboot();
  Tick(kHourMs);
  AssertNotSent("verbose line");
}

TEST_CASE("Retained lines survive a restart when consent didn't change", "[upload][consent]")
{
  Start();
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Debug));
  Tick();
  Fakes::Log('D', "before the crash");
  Reboot();
  Tick(kHourMs);
  AssertSent("before the crash");
}

TEST_CASE("Lowering the level cancels a log upload in flight", "[upload][consent]")
{
  Start();
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Verbose));
  Tick();
  Fakes::Log('V', std::string(200, 'x').c_str());
  Fakes::g.beforeChunk = [](std::size_t offset) {
    if (offset > 0) {
      Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Error);
    }
  };
  Tick(kHourMs);
  TEST_ASSERT_EQUAL_size_t(1, Fakes::g.requests.size());
  TEST_ASSERT_FALSE(Fakes::g.requests[0].completed);
  TEST_ASSERT_EQUAL_size_t(64, Fakes::g.requests[0].body.size());
  TEST_ASSERT_EQUAL_STRING("log upload cancelled", Diagnostics::GetStatus().lastUploadResult);

  // Nothing of it is left to send, and a line logged since is
  Fakes::g.requests.clear();
  Fakes::g.beforeChunk = nullptr;
  Tick();
  Fakes::Log('E', "new error");
  Tick(kHourMs);
  AssertSent("new error");
  AssertNotSent("xxx");
}

TEST_CASE("A factory reset leaves nothing of the previous owner to upload", "[upload][consent]")
{
  Start();
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Verbose));
  Tick();
  Fakes::Log('V', "previous owner");
  Fakes::Log('E', "previous owner");
  Fakes::g.dump = "previous owner's memory";
  Diagnostics::Detail::RememberCoredumpUploaded(1, 2);

  Config::FactoryReset();
  Fakes::Log('E', "previous owner");  // Still running until the restart
  Reboot();
  TEST_ASSERT_TRUE(Fakes::g.dump.empty());
  TEST_ASSERT_FALSE(Diagnostics::GetStatus().coredumpStored);
  TEST_ASSERT_FALSE(Diagnostics::Detail::CoredumpUploadedBefore(1, 2));

  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Verbose));
  TEST_ASSERT_TRUE(Config::SetDiagnosticsCoredumpUpload(true));
  Tick(kHourMs);
  TEST_ASSERT_EQUAL_STRING("", Sent().c_str());

  // The new owner's own crash is delivered as usual, also after more restarts
  Fakes::g.dump = "new owner's memory";
  Reboot();
  Tick(kHourMs);
  AssertSent("new owner's memory");
  TEST_ASSERT_TRUE(Fakes::g.dump.empty());
}

TEST_CASE("Importing a config is not a change of owner", "[upload][consent]")
{
  Start();
  Fakes::Log('E', "kept error");
  TEST_ASSERT_TRUE(Config::SaveFromJSON(R"({"diagnostics":{"logUploadLevel":"error"}})"));
  Reboot();
  Tick(kHourMs);
  AssertSent("kept error");
}

TEST_CASE("The hub token only goes to the linked backend", "[upload]")
{
  Start();
  TEST_ASSERT_TRUE(Config::SetBackendConfig({"api.example.org", "tok_SENTINEL"}));
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Error));
  Tick();
  Fakes::Log('E', "one");
  Tick(kHourMs);
  TEST_ASSERT_EQUAL_size_t(1, Fakes::g.requests.size());
  TEST_ASSERT_FALSE(Fakes::g.requests[0].headers.contains("DeviceToken"));

  TEST_ASSERT_TRUE(Config::SetBackendConfig({CONFIG_OPENSHOCK_DIAG_UPLOAD_DOMAIN, "tok_SENTINEL"}));
  Fakes::Log('E', "two");
  Tick(kHourMs);
  TEST_ASSERT_EQUAL_size_t(2, Fakes::g.requests.size());
  TEST_ASSERT_EQUAL_STRING("tok_SENTINEL", Fakes::g.requests[1].headers["DeviceToken"].c_str());
}

TEST_CASE("Failing to start the upload task backs off and keeps the crash context", "[upload][backoff]")
{
  Start();
  Fakes::Log('E', "crash context");
  TEST_ASSERT_TRUE(Config::SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel::Error));
  Fakes::g.taskCreateFails = true;
  uint64_t pending         = Diagnostics::GetStatus().pendingLogBytes;
  for (int i = 0; i < 60; i++) {
    Tick();
  }
  TEST_ASSERT_EQUAL_INT(1, Fakes::g.taskCreates);
  TEST_ASSERT_EQUAL_UINT64(pending, Diagnostics::GetStatus().pendingLogBytes);

  Fakes::g.taskCreateFails = false;
  Tick(kHourMs);
  AssertSent("crash context");
}

TEST_CASE("A crash dump that vanished is given up on after one attempt", "[upload][backoff]")
{
  Start();
  Fakes::g.dump = "dump";
  Reboot();
  TEST_ASSERT_TRUE(Diagnostics::GetStatus().coredumpStored);
  Fakes::g.dump.clear();
  TEST_ASSERT_TRUE(Config::SetDiagnosticsCoredumpUpload(true));
  for (int i = 0; i < 60; i++) {
    Tick();
  }
  TEST_ASSERT_EQUAL_INT(1, Fakes::g.taskCreates);
  TEST_ASSERT_FALSE(Diagnostics::GetStatus().coredumpStored);
}

TEST_CASE("A crash dump that can't be read is retried with a growing wait, not erased", "[upload][backoff]")
{
  Start();
  Fakes::g.dump = "dump";
  Reboot();
  Fakes::g.dumpCheckError = ESP_FAIL;
  TEST_ASSERT_TRUE(Config::SetDiagnosticsCoredumpUpload(true));
  for (int i = 0; i < 60; i++) {
    Tick();
  }
  TEST_ASSERT_EQUAL_INT(1, Fakes::g.taskCreates);
  TEST_ASSERT_EQUAL_INT(0, Fakes::g.dumpErases);

  Fakes::g.dumpCheckError = ESP_OK;
  Tick(kHourMs);
  AssertSent("dump");
}

TEST_CASE("Erasing the crash dump doesn't wait for a stalled upload", "[upload]")
{
  Start();
  Fakes::g.dump = std::string(1000, 'd');
  Reboot();
  TEST_ASSERT_TRUE(Config::SetDiagnosticsCoredumpUpload(true));

  static SemaphoreHandle_t stalled = xSemaphoreCreateBinary();
  static SemaphoreHandle_t resume  = xSemaphoreCreateBinary();
  Fakes::g.beforeChunk             = [](std::size_t offset) {
    if (offset == 64) {
      xSemaphoreGive(stalled);
      xSemaphoreTake(resume, portMAX_DELAY);
    }
  };

  g_fakeMillis += kHourMs;
  Diagnostics::Update([] { return true; });
  TEST_ASSERT_EQUAL(pdTRUE, xSemaphoreTake(stalled, pdMS_TO_TICKS(5000)));

  // On another task, so that a regression fails the test instead of hanging it
  static SemaphoreHandle_t erased = xSemaphoreCreateBinary();
  xTaskCreate([](void*) {
    if (Diagnostics::EraseCoredump()) {
      xSemaphoreGive(erased);
    }
    vTaskDelete(nullptr);
  }, "erase", 65536, nullptr, 1, nullptr);
  bool inTime = xSemaphoreTake(erased, pdMS_TO_TICKS(1000)) == pdTRUE;
  xSemaphoreGive(resume);
  Tick();
  TEST_ASSERT_TRUE_MESSAGE(inTime, "erase waited for the upload");

  TEST_ASSERT_EQUAL_size_t(1, Fakes::g.requests.size());
  TEST_ASSERT_FALSE(Fakes::g.requests[0].completed);
  TEST_ASSERT_EQUAL_size_t(64, Fakes::g.requests[0].body.size());
  TEST_ASSERT_FALSE(Diagnostics::GetStatus().coredumpStored);
  TEST_ASSERT_FALSE(Diagnostics::GetStatus().coredumpUploaded);
}
