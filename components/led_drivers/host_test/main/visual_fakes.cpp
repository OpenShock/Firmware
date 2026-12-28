#include "visual_fakes.h"

#include "events/Events.h"
#include "unity.h"

#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>

#include <algorithm>
#include <utility>

using namespace OpenShock;

FakeSystem Fake;
FakeLed FakeMono;
FakeLed FakeRgb;
Config::LedConfig Config::TestLedConfig;
bool Config::FailLedConfigSave = false;

esp_event_base_t const OPENSHOCK_EVENTS = "OPENSHOCK_EVENTS";
esp_event_base_t const WIFI_EVENT       = "WIFI_EVENT";
esp_event_base_t const IP_EVENT         = "IP_EVENT";

esp_err_t esp_event_post(esp_event_base_t, int32_t id, const void* data, size_t size, TickType_t timeout)
{
  TEST_ASSERT_EQUAL(0, timeout);  // Posts come from the event loop's own handlers, which must not wait for it
  if (Fake.failPosts) {
    return ESP_FAIL;
  }
  const auto* bytes = static_cast<const uint8_t*>(data);
  Fake.posts.push_back({id, std::vector<uint8_t>(bytes, bytes + size)});
  return ESP_OK;
}
esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t, esp_event_handler_t handler, void*)
{
  if (base == OPENSHOCK_EVENTS) {
    Fake.handlers.event = handler;
  } else if (base == WIFI_EVENT) {
    Fake.handlers.wifi = handler;
  }
  return ESP_OK;
}
int64_t esp_timer_get_time()
{
  return Fake.now;
}
esp_err_t esp_timer_create(const esp_timer_create_args_t*, esp_timer_handle_t* out)
{
  static int timer;
  *out = &timer;
  return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t, uint64_t)
{
  Fake.timerArmed = true;
  return ESP_OK;
}
esp_err_t esp_timer_stop(esp_timer_handle_t)
{
  Fake.timerArmed = false;
  return ESP_OK;
}

int FakeSystem::takePosts(int32_t id)
{
  return static_cast<int>(std::erase_if(posts, [id](const Post& post) { return post.id == id; }));
}

bool FakeSystem::takeNoticeData(std::vector<uint8_t>& data)
{
  auto it = std::ranges::find(posts, static_cast<int32_t>(OPENSHOCK_EVENT_LED_STATUS_CHANGED), &Post::id);
  if (it == posts.end()) {
    return false;
  }
  data = std::move(it->data);
  posts.erase(it);
  return true;
}

BootedOn::BootedOn(BoardDescriptor board, const Config::LedConfig& config)
  : m_system(std::exchange(Fake, {}))
  , m_mono(std::exchange(FakeMono, {}))
  , m_rgb(std::exchange(FakeRgb, {}))
  , m_board(std::exchange(Board::TestBoard, board))
  , m_config(std::exchange(Config::TestLedConfig, config))
{
}

BootedOn::~BootedOn()
{
  Fake                  = std::move(m_system);
  FakeMono              = m_mono;
  FakeRgb               = m_rgb;
  Board::TestBoard      = m_board;
  Config::TestLedConfig = m_config;
}
