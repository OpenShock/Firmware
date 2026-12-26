#pragma once

using esp_reset_reason_t = int;
using shutdown_handler_t = void (*)();

inline esp_reset_reason_t esp_reset_reason()
{
  return 4;  // ESP_RST_PANIC
}
inline const char* esp_get_idf_version()
{
  return "v6.1";
}
int esp_register_shutdown_handler(shutdown_handler_t handler);
