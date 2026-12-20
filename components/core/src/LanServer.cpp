#include <freertos/FreeRTOS.h>

#include "LanServer.h"
#include "CommandHandler.h"
#include "estop/EStopManager.h"
#include "GatewayConnectionManager.h"
#include "LanConfig.h"
#include "Logging.h"
#include "serialization/JsonSerial.h"
#include "util/HexUtils.h"
#include "util/TaskUtils.h"
#include <cstdio>
#include <cstring>
#include <esp_netif.h>
#include <esp_tls.h>
#include <lwip/sockets.h>
#include <memory>

using namespace OpenShock;
namespace {
  constexpr char TAG[] = "LanServer";
  struct Socket {
    int fd;
    ~Socket()
    {
      if (fd >= 0) close(fd);
    }
  };

  struct Network {
    uint32_t ip                           = 0;
    esp_netif_t* iface                    = nullptr;
    bool operator==(const Network&) const = default;
  };

  Network currentNetwork()
  {
    for (const char* key : {"ETH_DEF", "WIFI_STA_DEF"}) {
      auto* iface = esp_netif_get_handle_from_ifkey(key);
      esp_netif_ip_info_t info {};
      if (iface && esp_netif_is_netif_up(iface) && esp_netif_get_ip_info(iface, &info) == ESP_OK && info.ip.addr) return {info.ip.addr, iface};
    }
    return {};
  }

  bool sendLine(esp_tls_t* tls, std::string_view line)
  {
    while (!line.empty()) {
      auto n = esp_tls_conn_write(tls, line.data(), line.size());
      if (n <= 0) return false;
      line.remove_prefix(n);
    }
    return true;
  }

  int statusBits()
  {
    return (EStopManager::IsEStopped() ? 1 : 0) | (CommandHandler::Ok() ? 2 : 0) | (GatewayConnectionManager::IsConnected() ? 4 : 0);
  }
  bool status(esp_tls_t* tls, int flags)
  {
    char buf[96];
    snprintf(buf, sizeof(buf), "{\"estop\":%s,\"rfReady\":%s,\"gateway\":%s}\n", flags & 1 ? "true" : "false", flags & 2 ? "true" : "false", flags & 4 ? "true" : "false");
    return sendLine(tls, buf);
  }

  bool handle(esp_tls_t* tls, std::string_view line, bool& watch)
  {
    JSON::JsonDocument doc;
    constexpr auto invalid = "{\"error\":\"invalid request\"}\n";
    if (!doc.parse(line)) return sendLine(tls, invalid);
    char scratch[16];
    auto op = doc.root()["op"].tryGetStrView(scratch);
    if (!op) return sendLine(tls, invalid);
    if (*op == "watch" || *op == "status") {
      watch = *op == "watch";
      return status(tls, statusBits());
    }
    if (*op == "estop") {
      EStopManager::SoftwareTrigger();
      return sendLine(tls, "{\"accepted\":true}\n");
    }
    if (*op != "control") return sendLine(tls, invalid);
    auto cmd = Serialization::JsonSerial::ParseShockerCommand(doc.root());
    // The PET998DR termination fix is on a separate branch. Fail closed until verified.
    if (!cmd || cmd->model == ShockerModelType::Petrainer998DR || cmd->intensity > 100 || cmd->durationMs > 10000) return sendLine(tls, invalid);
    bool accepted = CommandHandler::HandleCommand(cmd->model, cmd->id, cmd->command, cmd->intensity, cmd->durationMs);
    return sendLine(tls, accepted ? "{\"accepted\":true}\n" : "{\"accepted\":false}\n");
  }

  bool ready(int fd)
  {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    timeval timeout {0, 250000};
    return select(fd + 1, &set, nullptr, nullptr, &timeout) > 0;
  }

  void session(int fd, Network network, const Config::LanConfig& settings)
  {
    timeval timeout {2, 0};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) || setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout))) return;
    uint8_t key[32];
    if (HexUtils::TryParseHex(settings.apiKey, key) != sizeof(key)) return;
    psk_hint_key_t psk {key, sizeof(key), "openshock"};
    esp_tls_cfg_server_t cfg {};
    cfg.psk_hint_key             = &psk;
    cfg.tls_version              = ESP_TLS_VER_TLS_1_2;
    cfg.tls_handshake_timeout_ms = 4000;
    std::unique_ptr<esp_tls_t, decltype(&esp_tls_server_session_delete)> tls(esp_tls_init(), esp_tls_server_session_delete);
    if (!tls || esp_tls_server_session_create(&cfg, fd, tls.get()) != 0) return;
    char line[512];
    size_t used    = 0;
    bool watch     = false;
    int last       = statusBits();
    auto lastInput = xTaskGetTickCount();
    while (currentNetwork() == network && xTaskGetTickCount() - lastInput < pdMS_TO_TICKS(60000)) {
      auto active = Config::GetLanConfig();
      if (!active.apiKeyEnabled || active.apiKey != settings.apiKey) return;
      int now = statusBits();
      if (watch && now != last && !status(tls.get(), now)) return;
      last = now;
      if (esp_tls_get_bytes_avail(tls.get()) <= 0 && !ready(fd)) continue;
      char input[256];
      auto n = esp_tls_conn_read(tls.get(), input, sizeof(input));
      if (n <= 0) return;
      for (int i = 0; i < n; i++) {
        if (input[i] == '\n') {
          if (!used || !handle(tls.get(), {line, used}, watch)) return;
          used      = 0;
          lastInput = xTaskGetTickCount();
          vTaskDelay(1);
        } else {
          if (used == sizeof(line) || input[i] == '\0') return;
          line[used++] = input[i];
        }
      }
    }
  }

  void run(Network network, const Config::LanConfig& settings)
  {
    Socket listener {socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    if (listener.fd < 0) return;
    sockaddr_in addr {};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = network.ip;
    addr.sin_port        = htons(8843);
    ifreq iface {};
    if (esp_netif_get_netif_impl_name(network.iface, iface.ifr_name) != ESP_OK || setsockopt(listener.fd, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof(iface)) || bind(listener.fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) || listen(listener.fd, 1))
      return;
    while (currentNetwork() == network) {
      auto active = Config::GetLanConfig();
      if (!active.apiKeyEnabled || active.apiKey != settings.apiKey) return;
      if (!ready(listener.fd)) continue;
      Socket client {accept(listener.fd, nullptr, nullptr)};
      if (client.fd >= 0) session(client.fd, network, settings);
      vTaskDelay(pdMS_TO_TICKS(100));
    }
  }

  void worker(void*)
  {
    for (;;) {
      auto settings = Config::GetLanConfig();
      auto network  = currentNetwork();
      if (settings.apiKeyEnabled && network.ip) run(network, settings);
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
  }
}  // namespace
void LanServer::Start()
{
  if (!Config::GetLanConfig().apiKeyEnabled) return;
  if (TaskUtils::TaskCreateExpensive(worker, "LanServer", 10240, nullptr, 1, nullptr) != pdPASS) OS_LOGE(TAG, "Unable to start LAN API");
}
