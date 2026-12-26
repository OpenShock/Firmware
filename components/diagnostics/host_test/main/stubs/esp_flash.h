#pragma once

#include <esp_err.h>

#include <cstddef>
#include <cstdint>

struct esp_flash_t;
esp_err_t esp_flash_read(esp_flash_t* chip, void* buffer, uint32_t address, uint32_t length);
