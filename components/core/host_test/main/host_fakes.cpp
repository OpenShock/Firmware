#include <freertos/FreeRTOS.h>

#include "host_fakes.h"

#include "CommandHandler.h"
#include "estop/EStopManager.h"
#include "GatewayConnectionManager.h"
#include "LanConfig.h"
#include "util/TaskUtils.h"

#include <esp_netif.h>
#include <lwip/sockets.h>

#include <atomic>
#include <cstring>

struct esp_netif_t { };

namespace {
  esp_netif_t s_iface;
  std::atomic<uint32_t> s_address = 0;
  std::atomic<int> s_triggers     = 0;
  std::atomic<int> s_commands     = 0;
  std::atomic<bool> s_gateway     = false;
  std::atomic<bool> s_revoke      = false;
  OpenShock::Config::LanConfig s_config;  // Guarded by a critical section
}  // namespace

void Hub::SetAddress(const char* address)
{
  s_address = address ? inet_addr(address) : 0;
}
void Hub::SetKey(const std::string& key)
{
  vTaskSuspendAll();
  s_config = {.apiKeyEnabled = !key.empty(), .apiKey = key};
  xTaskResumeAll();
}
int Hub::EStopTriggers()
{
  return s_triggers;
}
void Hub::RevokeKeyOnNextEStop()
{
  s_revoke = true;
}
int Hub::Commands()
{
  return s_commands;
}
void Hub::SetGatewayConnected(bool connected)
{
  s_gateway = connected;
}

OpenShock::Config::LanConfig OpenShock::Config::GetLanConfig()
{
  vTaskSuspendAll();
  auto config = s_config;
  xTaskResumeAll();
  return config;
}

esp_netif_t* esp_netif_get_handle_from_ifkey(const char* key)
{
  return strcmp(key, "ETH_DEF") == 0 ? &s_iface : nullptr;
}
bool esp_netif_is_netif_up(esp_netif_t*)
{
  return s_address != 0;
}
esp_err_t esp_netif_get_ip_info(esp_netif_t*, esp_netif_ip_info_t* info)
{
  info->ip.addr = s_address;
  return ESP_OK;
}
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t*, char* name)
{
  strcpy(name, "lo");
  return ESP_OK;
}

bool OpenShock::EStopManager::IsEStopped()
{
  return false;
}
void OpenShock::EStopManager::SoftwareTrigger()
{
  ++s_triggers;
  if (s_revoke.exchange(false)) Hub::SetKey("");
}
bool OpenShock::CommandHandler::Ok()
{
  return true;
}
bool OpenShock::CommandHandler::HandleCommand(ShockerModelType, uint16_t, ShockerCommandType, uint8_t, uint16_t)
{
  ++s_commands;
  return true;
}
bool OpenShock::GatewayConnectionManager::IsConnected()
{
  return s_gateway;
}
BaseType_t OpenShock::TaskUtils::TaskCreateExpensive(TaskFunction_t code, const char* const name, const uint32_t, void* const parameters, UBaseType_t priority, TaskHandle_t* const created)
{
  return xTaskCreate(code, name, 65'536, parameters, priority, created);  // x86-64 frames need more than the device's
}
