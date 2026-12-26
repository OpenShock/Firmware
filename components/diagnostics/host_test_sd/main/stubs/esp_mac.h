#pragma once

#include <cstdint>
#include <cstring>

inline int esp_efuse_mac_get_default(uint8_t* mac)
{
  std::memset(mac, 0x22, 6);
  return 0;
}
