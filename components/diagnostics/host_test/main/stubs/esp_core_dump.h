#pragma once

// The part of ESP-IDF's esp_core_dump.h Coredump.cpp uses (espcoredump has no linux port). Implemented in fakes.cpp.
#include <esp_err.h>

#include <cstddef>
#include <cstdint>

struct esp_core_dump_summary_t {
  uint32_t exc_pc;
  char exc_task[16];
  uint8_t app_elf_sha256[65];
};

esp_err_t esp_core_dump_image_get(std::size_t* address, std::size_t* size);
esp_err_t esp_core_dump_image_check();
esp_err_t esp_core_dump_image_erase();
esp_err_t esp_core_dump_get_panic_reason(char* buffer, std::size_t size);
esp_err_t esp_core_dump_get_summary(esp_core_dump_summary_t* summary);
