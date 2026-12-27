#pragma once

// Host-test stand-in for app_update's header, which has no linux port. Only declared: nothing under test calls it.
#include <esp_err.h>
#include <esp_partition.h>
#include <esp_system.h>  // esp_restart(), which other headers bring in on the device

typedef enum {
  ESP_OTA_IMG_NEW            = 0x0U,
  ESP_OTA_IMG_PENDING_VERIFY = 0x1U,
  ESP_OTA_IMG_VALID          = 0x2U,
  ESP_OTA_IMG_INVALID        = 0x3U,
  ESP_OTA_IMG_ABORTED        = 0x4U,
  ESP_OTA_IMG_UNDEFINED      = 0xFFFFFFFFU,
} esp_ota_img_states_t;

#define ESP_ERR_OTA_BASE            0x1500
#define ESP_ERR_OTA_ROLLBACK_FAILED (ESP_ERR_OTA_BASE + 0x05)

extern "C" {
const esp_partition_t* esp_ota_get_running_partition(void);
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t* start_from);
esp_err_t esp_ota_get_state_partition(const esp_partition_t* partition, esp_ota_img_states_t* ota_state);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t* partition);
esp_err_t esp_ota_invalidate_inactive_ota_data_slot(void);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void);
}
