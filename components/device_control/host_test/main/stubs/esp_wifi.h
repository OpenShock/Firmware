#pragma once

// Host-test stub: the WiFi events VisualStateManager handles. The real header needs the WiFi driver's component.
#include <esp_event.h>

ESP_EVENT_DECLARE_BASE(WIFI_EVENT);

enum {
  WIFI_EVENT_SCAN_DONE,
  WIFI_EVENT_STA_STOP,
  WIFI_EVENT_STA_CONNECTED,
  WIFI_EVENT_STA_DISCONNECTED,
};
