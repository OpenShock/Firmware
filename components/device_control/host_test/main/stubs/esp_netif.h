#pragma once

// Host-test stub: the IP events VisualStateManager handles, and the lookup it tells the interfaces apart with (faked in
// host_fakes.cpp: any key gives its own handle).
#include <esp_event.h>

ESP_EVENT_DECLARE_BASE(IP_EVENT);

enum {
  IP_EVENT_STA_GOT_IP,
  IP_EVENT_STA_LOST_IP,
  IP_EVENT_GOT_IP6,
  IP_EVENT_ETH_GOT_IP,
  IP_EVENT_ETH_LOST_IP,
  IP_EVENT_PPP_GOT_IP,
  IP_EVENT_PPP_LOST_IP,
};

struct esp_netif_obj;
typedef struct esp_netif_obj esp_netif_t;

typedef struct {
  esp_netif_t* esp_netif;
} ip_event_got_ip6_t;

esp_netif_t* esp_netif_get_handle_from_ifkey(const char* if_key);
