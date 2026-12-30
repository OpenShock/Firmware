#pragma once

// Host-test stand-in for bootloader_support's header, which has no linux port. fakes.cpp checks what Fake::MakeApp
// builds: the magic byte, the length of the one segment and the SHA-256 appended to the image.
#include <esp_err.h>

#include <stdint.h>

#define ESP_ERR_IMAGE_BASE       0x2000
#define ESP_ERR_IMAGE_FLASH_FAIL (ESP_ERR_IMAGE_BASE + 1)
#define ESP_ERR_IMAGE_INVALID    (ESP_ERR_IMAGE_BASE + 2)

typedef struct {
  uint32_t offset;
  uint32_t size;
} esp_partition_pos_t;

typedef enum {
  ESP_IMAGE_VERIFY,
} esp_image_load_mode_t;

typedef struct {
  uint32_t image_len;
} esp_image_metadata_t;

extern "C" esp_err_t esp_image_verify(esp_image_load_mode_t mode, const esp_partition_pos_t* part, esp_image_metadata_t* data);
