#pragma once

// esp_eth has no linux port. The events are all core's NetworkManager uses of it.
#include <esp_event.h>

ESP_EVENT_DECLARE_BASE(ETH_EVENT);

typedef enum {
  ETHERNET_EVENT_START,
  ETHERNET_EVENT_STOP,
  ETHERNET_EVENT_CONNECTED,
  ETHERNET_EVENT_DISCONNECTED,
} eth_event_t;
