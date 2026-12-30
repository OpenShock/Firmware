#pragma once

// What VisualStateManager runs on in this suite: the ESP-IDF events and timer it calls, recorded here and stepped by
// the tests. The LED drivers are in fakes/led_drivers, the board and the LED settings in stubs.

#include "BoardDescriptor.h"
#include "led_drivers/FakeLed.h"
#include "visual/LedConfig.h"

#include <esp_event.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

struct FakeSystem {
  struct Post {
    int32_t id;
    std::vector<uint8_t> data;
  };
  struct Handlers {
    esp_event_handler_t event = nullptr;
    esp_event_handler_t wifi  = nullptr;
  };

  std::vector<Post> posts;
  bool failPosts = false;
  Handlers handlers;
  bool timerArmed = false;
  int64_t now     = 0;

  // Removes the posts of `id` and returns how many there were
  int takePosts(int32_t id);

  // The oldest OPENSHOCK_EVENT_LED_STATUS_CHANGED, removed; every other post before it is kept
  template<typename Notice>
  std::optional<Notice> takeNotice()
  {
    std::vector<uint8_t> data;
    if (!takeNoticeData(data) || data.size() != sizeof(Notice)) {
      return std::nullopt;
    }
    Notice notice;
    std::memcpy(&notice, data.data(), sizeof(notice));
    return notice;
  }

private:
  bool takeNoticeData(std::vector<uint8_t>& data);
};
extern FakeSystem Fake;

// A second VisualStateManager, with its own state, booted on another board: a test_visual_board_*.cpp compiles the
// source again under another namespace name. While a BootedOn is in scope the fakes are that hub's.
class BootedOn {
public:
  BootedOn(OpenShock::BoardDescriptor board, const OpenShock::Config::LedConfig& config = {});
  ~BootedOn();
  BootedOn(const BootedOn&)            = delete;
  BootedOn& operator=(const BootedOn&) = delete;

private:
  FakeSystem m_system;
  FakeLed m_mono;
  FakeLed m_rgb;
  OpenShock::BoardDescriptor m_board;
  OpenShock::Config::LedConfig m_config;
};
