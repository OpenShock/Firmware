#pragma once

struct esp_partition_t {
  int subtype;
};
#define ESP_PARTITION_SUBTYPE_APP_OTA_MIN 0x10

inline const esp_partition_t* esp_ota_get_running_partition()
{
  static const esp_partition_t s_partition {ESP_PARTITION_SUBTYPE_APP_OTA_MIN};
  return &s_partition;
}
