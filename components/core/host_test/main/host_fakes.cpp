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

struct esp_netif_t {
  std::atomic<bool> up          = false;
  std::atomic<uint32_t> address = 0;
};

namespace {
  esp_netif_t s_eth;
  esp_netif_t s_wifi;
  std::atomic<int> s_triggers  = 0;
  std::atomic<int> s_commands  = 0;
  std::atomic<bool> s_gateway  = false;
  std::atomic<bool> s_estopped = false;
  std::atomic<bool> s_revoke   = false;
  std::atomic<bool> s_armPulse = false;
  std::atomic<bool> s_pulse    = false;
  OpenShock::Config::LanConfig s_config;  // Guarded by a critical section

  void setAddress(esp_netif_t& iface, const char* address)
  {
    iface.address = address ? inet_addr(address) : 0;
    iface.up      = address != nullptr;
  }
}  // namespace

void Hub::SetAddress(const char* address)
{
  setAddress(s_eth, address);
}
void Hub::SetWiFiAddress(const char* address)
{
  setAddress(s_wifi, address);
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
void Hub::SetEStopped(bool stopped)
{
  s_estopped = stopped;
}
void Hub::SetGatewayConnected(bool connected)
{
  s_gateway = connected;
}
void Hub::PulseGatewayOnNextEStop()
{
  s_armPulse = true;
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
  if (strcmp(key, "ETH_DEF") == 0) return &s_eth;
  return strcmp(key, "WIFI_STA_DEF") == 0 ? &s_wifi : nullptr;
}
bool esp_netif_is_netif_up(esp_netif_t* iface)
{
  return iface->up;
}
esp_err_t esp_netif_get_ip_info(esp_netif_t* iface, esp_netif_ip_info_t* info)
{
  info->ip.addr = iface->address;
  return ESP_OK;
}
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t*, char* name)
{
  strcpy(name, "lo");
  return ESP_OK;
}

bool OpenShock::EStopManager::IsEStopped()
{
  return s_estopped;
}
void OpenShock::EStopManager::SoftwareTrigger()
{
  ++s_triggers;
  if (s_revoke.exchange(false)) Hub::SetKey("");
  if (s_armPulse.exchange(false)) s_pulse = true;
}
bool OpenShock::CommandHandler::Ok()
{
  return true;
}
bool OpenShock::CommandHandler::HandleCommand(ShockerModelType, uint16_t, ShockerCommandType, uint8_t, uint16_t)
{
  if (s_estopped) return false;
  ++s_commands;
  return true;
}
bool OpenShock::GatewayConnectionManager::IsConnected()
{
  return s_pulse.exchange(false) || s_gateway;
}
BaseType_t OpenShock::TaskUtils::TaskCreateExpensive(TaskFunction_t code, const char* const name, const uint32_t, void* const parameters, UBaseType_t priority, TaskHandle_t* const created)
{
  return xTaskCreate(code, name, 65'536, parameters, priority, created);  // x86-64 frames need more than the device's
}
