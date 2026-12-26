#pragma once

// Stand-in for the part of esp_netif LanServer uses. host_fakes.cpp implements it over the loopback interface.
#include <esp_err.h>

#include <cstdint>

struct esp_netif_t;
struct esp_ip4_addr_t {
  uint32_t addr;
};
struct esp_netif_ip_info_t {
  esp_ip4_addr_t ip;
};

esp_netif_t* esp_netif_get_handle_from_ifkey(const char* key);
bool esp_netif_is_netif_up(esp_netif_t* iface);
esp_err_t esp_netif_get_ip_info(esp_netif_t* iface, esp_netif_ip_info_t* info);
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t* iface, char* name);
