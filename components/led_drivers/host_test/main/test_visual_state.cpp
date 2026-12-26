#include <freertos/FreeRTOS.h>  // Before SimpleMutex.h, which needs it included first

#include "unity.h"

#include "enums/GatewayClientState.h"
#include "estop/EStopState.h"
#include "events/Events.h"
#include "led_drivers/FakeLed.h"
#include "visual/LedConfig.h"
#include "visual/VisualStateManager.h"

#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/task.h>

#include <atomic>
#include <vector>

using namespace OpenShock;

FakeLed FakeMono;
FakeLed FakeRgb;
Config::LedConfig Config::TestLedConfig;
bool Config::FailLedConfigSave = false;

esp_event_base_t const OPENSHOCK_EVENTS = "OPENSHOCK_EVENTS";
esp_event_base_t const WIFI_EVENT       = "WIFI_EVENT";
esp_event_base_t const IP_EVENT         = "IP_EVENT";

static std::vector<int32_t> s_posts;
static bool s_failPosts                   = false;
static esp_event_handler_t s_eventHandler = nullptr;
static bool s_timerArmed                  = false;
static int64_t s_now                      = 0;

esp_err_t esp_event_post(esp_event_base_t, int32_t id, const void*, size_t, TickType_t timeout)
{
  TEST_ASSERT_EQUAL(0, timeout);  // Posts come from the event loop's own handlers, which must not wait for it
  if (s_failPosts) {
    return ESP_FAIL;
  }
  s_posts.push_back(id);
  return ESP_OK;
}
esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t, esp_event_handler_t handler, void*)
{
  if (base == OPENSHOCK_EVENTS) {
    s_eventHandler = handler;
  }
  return ESP_OK;
}
int64_t esp_timer_get_time()
{
  return s_now;
}
esp_err_t esp_timer_create(const esp_timer_create_args_t*, esp_timer_handle_t* out)
{
  static int timer;
  *out = &timer;
  return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t, uint64_t)
{
  s_timerArmed = true;
  return ESP_OK;
}
esp_err_t esp_timer_stop(esp_timer_handle_t)
{
  s_timerArmed = false;
  return ESP_OK;
}

static void setEStop(EStopState state)
{
  s_eventHandler(nullptr, OPENSHOCK_EVENTS, OPENSHOCK_EVENT_ESTOP_STATE_CHANGED, &state);
}

static void init()
{
  static bool done = false;
  if (!done) {
    TEST_ASSERT_TRUE(VisualStateManager::Init());
    done = true;
  }
  s_failPosts               = false;
  Config::FailLedConfigSave = false;
  VisualStateManager::ReleaseLedOverrides(1);
  setEStop(EStopState::Idle);
  s_posts.clear();
}

static VisualStateManager::LedDraftBrightness draft(uint16_t value)
{
  VisualStateManager::LedDraftBrightness brightness;
  brightness.rgb = {.critical = value, .normal = value};
  return brightness;
}

TEST_CASE("Streamed drafts don't restart a critical pattern", "[led][visual]")
{
  init();
  for (EStopState state : {EStopState::Active, EStopState::ActiveClearing, EStopState::AwaitingRelease}) {
    setEStop(state);
    const int rgbStarts  = FakeRgb.starts;
    const int monoStarts = FakeMono.starts;
    for (uint16_t i = 0; i < 50; ++i) {
      s_now += 40'000;
      VisualStateManager::SetLedDraft(1, i, draft(i * 100));
    }
    TEST_ASSERT_EQUAL(rgbStarts, FakeRgb.starts);
    TEST_ASSERT_EQUAL(monoStarts, FakeMono.starts);
    TEST_ASSERT_EQUAL(3000, FakeRgb.brightness);  // The saved one, not the draft
  }

  // The draft applies once the hub's state is no longer critical
  setEStop(EStopState::Idle);
  TEST_ASSERT_EQUAL(4900, FakeRgb.brightness);
  const int starts = FakeRgb.starts;
  VisualStateManager::SetLedDraft(1, 60, draft(5000));
  TEST_ASSERT_EQUAL(starts + 1, FakeRgb.starts);
}

TEST_CASE("A saved critical brightness applies during a critical state", "[led][visual]")
{
  init();
  setEStop(EStopState::Active);
  const uint16_t before = Config::TestLedConfig.Brightness(LedType::Rgb, LedSignal::Critical);
  TEST_ASSERT_TRUE(VisualStateManager::SetLedBrightness(LedType::Rgb, LedSignal::Critical, 3500));
  TEST_ASSERT_EQUAL(3500, FakeRgb.brightness);
  TEST_ASSERT_TRUE(VisualStateManager::SetLedBrightness(LedType::Rgb, LedSignal::Critical, before));

  Config::FailLedConfigSave = true;
  TEST_ASSERT_FALSE(VisualStateManager::SetLedBrightness(LedType::Rgb, LedSignal::Critical, 3500));
  TEST_ASSERT_EQUAL(before, FakeRgb.brightness);
  TEST_ASSERT_EQUAL(before, VisualStateManager::GetLedBrightness(LedType::Rgb, LedSignal::Critical));
}

TEST_CASE("A settings change the event queue had no room for is posted later", "[led][visual]")
{
  init();
  s_failPosts = true;
  TEST_ASSERT_TRUE(VisualStateManager::SetLedMode(LedMode::CriticalOnly));
  TEST_ASSERT_TRUE(FakeRgb.asleep);
  TEST_ASSERT_TRUE(s_timerArmed);
  s_failPosts = false;
  s_eventHandler(nullptr, OPENSHOCK_EVENTS, OPENSHOCK_EVENT_LED_OVERRIDE_DUE, nullptr);
  TEST_ASSERT_EQUAL(1, std::erase(s_posts, OPENSHOCK_EVENT_LED_CONFIG_CHANGED));
  s_eventHandler(nullptr, OPENSHOCK_EVENTS, OPENSHOCK_EVENT_LED_OVERRIDE_DUE, nullptr);
  TEST_ASSERT_EQUAL(0, std::erase(s_posts, OPENSHOCK_EVENT_LED_CONFIG_CHANGED));
  TEST_ASSERT_TRUE(VisualStateManager::SetLedMode(LedMode::All));
}

TEST_CASE("Asking for a preview again plays it from the start", "[led][visual]")
{
  init();
  VisualStateManager::PreviewLedPattern(1, 1, VisualStateManager::LedPattern::CriticalError);
  const int starts = FakeRgb.starts;
  VisualStateManager::PreviewLedPattern(1, 2, VisualStateManager::LedPattern::CriticalError);
  TEST_ASSERT_EQUAL(starts + 1, FakeRgb.starts);
}

TEST_CASE("The LED test gives way to an E-Stop and shows its step again once that clears", "[led][visual]")
{
  init();
  static std::atomic<bool> finished = false;
  TEST_ASSERT_EQUAL(pdPASS, xTaskCreate([](void*) {
    VisualStateManager::RunLedTest();
    finished = true;
    vTaskDelete(nullptr);
  }, "LedTest", 16384, nullptr, 1, nullptr));
  // Into the test's solid red, the first step with a one-state RGB pattern
  for (int i = 0; i < 600 && !(FakeRgb.length == 1 && !FakeRgb.asleep); ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  const void* step = FakeRgb.pattern;
  TEST_ASSERT_EQUAL(100'000, FakeRgb.firstMs);

  setEStop(EStopState::Active);
  TEST_ASSERT_EQUAL(500, FakeRgb.firstMs);
  TEST_ASSERT_EQUAL(500, FakeMono.firstMs);
  TEST_ASSERT_EQUAL(3000, FakeRgb.brightness);
  TEST_ASSERT_TRUE(VisualStateManager::GetLedStatus().showing == VisualStateManager::LedShowing::Live);

  setEStop(EStopState::Idle);
  TEST_ASSERT_TRUE(step == FakeRgb.pattern);
  TEST_ASSERT_EQUAL(65535, FakeRgb.brightness);
  TEST_ASSERT_TRUE(FakeMono.asleep);

  for (int i = 0; i < 400 && !finished; ++i) {
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  TEST_ASSERT_TRUE(finished);
  TEST_ASSERT_EQUAL(4000, FakeRgb.brightness);  // Back to the live state
}
