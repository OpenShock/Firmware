#include <freertos/FreeRTOS.h>

#include "CommandHandler.h"
#include "estop/EStopManager.h"
#include "GatewayConnectionManager.h"
#include "LanConfig.h"
#include "LanServer.h"
#include "Logging.h"
#include "serialization/JsonSerial.h"
#include "util/HexUtils.h"
#include "util/TaskUtils.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <esp_netif.h>
#include <esp_tls.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <memory>

using namespace OpenShock;
namespace {
  constexpr char TAG[] = "LanServer";

  // The longest any wait or TLS call goes on before the route and the key are checked again.
  constexpr TickType_t kPollInterval = pdMS_TO_TICKS(250);
  // Absolute, from accept to the end of the TLS handshake. A peer can't extend it by sending more.
  constexpr TickType_t kAuthTimeout = pdMS_TO_TICKS(4000);
  constexpr TickType_t kSendTimeout = pdMS_TO_TICKS(2000);
  constexpr TickType_t kIdleTimeout = pdMS_TO_TICKS(60'000);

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

  /// @brief Whether the route is still the preferred one and the key is still the one this connection was set up with.
  bool stillValid(const Network& network, const Config::LanConfig& settings)
  {
    if (currentNetwork() != network) return false;
    auto active = Config::GetLanConfig();
    return active.apiKeyEnabled && active.apiKey == settings.apiKey;
  }

  bool setNonBlocking(int fd)
  {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
  }

  bool ready(int fd, bool forWrite = false, TickType_t limit = kPollInterval)
  {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    timeval timeout {0, static_cast<suseconds_t>(pdTICKS_TO_MS(std::min(limit, kPollInterval)) * 1000)};
    return select(fd + 1, forWrite ? nullptr : &set, forWrite ? &set : nullptr, nullptr, &timeout) > 0;
  }

  /// @brief One accepted client. Its socket is non-blocking, and no TLS call on it runs for longer than about
  ///        kPollInterval however the peer paces its bytes.
  struct Peer {
    Peer(int fd, const Network& network, const Config::LanConfig& settings)
      : net {.fd = fd}
      , network(network)
      , settings(settings)
      , tls(esp_tls_init(), esp_tls_server_session_delete)
    {
    }

    bool valid() const { return stillValid(network, settings); }
    void beginSlice() { sliceStart = xTaskGetTickCount(); }

    mbedtls_net_context net;
    const Network& network;
    const Config::LanConfig& settings;
    TickType_t sliceStart = 0;
    uint8_t head[5];  // A TLS record header
    size_t headUsed = 0;
    std::unique_ptr<esp_tls_t, decltype(&esp_tls_server_session_delete)> tls;
  };

  /// @brief mbedTLS receive callback.
  ///        - Reports WANT_READ once the slice is over. mbedTLS loops inside one call for as long as the peer keeps it
  ///          supplied (partial records, ignored alerts), so checking a deadline between calls alone isn't enough.
  ///        - Hands out a record header only when it is complete. With CONFIG_MBEDTLS_DYNAMIC_BUFFER, ESP-IDF fetches
  ///          the header into a stack buffer that is gone when the fetch is resumed, so a partial one would be lost.
  int receive(void* ctx, unsigned char* buf, size_t len)
  {
    auto& peer = *static_cast<Peer*>(ctx);
    if (xTaskGetTickCount() - peer.sliceStart >= kPollInterval) return MBEDTLS_ERR_SSL_WANT_READ;
    // Nothing can be waiting in head here: after WANT_READ mbedTLS repeats the same request.
    if (len > sizeof(peer.head)) return mbedtls_net_recv(&peer.net, buf, len);
    while (peer.headUsed < len) {
      int n = mbedtls_net_recv(&peer.net, peer.head + peer.headUsed, len - peer.headUsed);
      if (n <= 0) return n;
      peer.headUsed += n;
    }
    memcpy(buf, peer.head, len);
    peer.headUsed = 0;
    return static_cast<int>(len);
  }

  int transmit(void* ctx, const unsigned char* buf, size_t len)
  {
    return mbedtls_net_send(&static_cast<Peer*>(ctx)->net, buf, len);
  }

  bool wouldBlock(ssize_t ret)
  {
    return ret == ESP_TLS_ERR_SSL_WANT_READ || ret == ESP_TLS_ERR_SSL_WANT_WRITE;
  }

  /// @brief Runs the TLS handshake, which is also the authentication: only a client with the key can finish it.
  bool authenticate(Peer& peer, TickType_t accepted)
  {
    uint8_t key[32];
    if (!peer.tls || HexUtils::TryParseHex(peer.settings.apiKey, key) != sizeof(key)) return false;
    psk_hint_key_t psk {key, sizeof(key), "openshock"};
    esp_tls_cfg_server_t cfg {};
    cfg.psk_hint_key = &psk;
    cfg.tls_version  = ESP_TLS_VER_TLS_1_2;
    if (esp_tls_server_session_init(&cfg, peer.net.fd, peer.tls.get()) != ESP_OK) return false;
    auto* ssl = static_cast<mbedtls_ssl_context*>(esp_tls_get_ssl_context(peer.tls.get()));
    if (!ssl) return false;
    mbedtls_ssl_set_bio(ssl, &peer, transmit, receive, nullptr);

    for (;;) {
      peer.beginSlice();
      int ret      = esp_tls_server_session_continue_async(peer.tls.get());
      auto elapsed = xTaskGetTickCount() - accepted;
      if ((ret != 0 && !wouldBlock(ret)) || elapsed >= kAuthTimeout || !peer.valid()) return false;
      if (ret == 0) return true;
      ready(peer.net.fd, ret == ESP_TLS_ERR_SSL_WANT_WRITE, kAuthTimeout - elapsed);
      vTaskDelay(1);  // A peer that always has data ready must not starve lower priority tasks
    }
  }

  bool sendLine(Peer& peer, std::string_view line)
  {
    auto start = xTaskGetTickCount();
    while (!line.empty()) {
      peer.beginSlice();
      auto n = esp_tls_conn_write(peer.tls.get(), line.data(), line.size());
      if (n > 0) {
        line.remove_prefix(n);
        continue;
      }
      if (!wouldBlock(n) || xTaskGetTickCount() - start >= kSendTimeout || !peer.valid()) return false;
      ready(peer.net.fd, true);
      vTaskDelay(1);
    }
    return true;
  }

  int statusBits()
  {
    return (EStopManager::IsEStopped() ? 1 : 0) | (CommandHandler::Ok() ? 2 : 0) | (GatewayConnectionManager::IsConnected() ? 4 : 0);
  }
  bool status(Peer& peer, int flags)
  {
    char buf[96];
    snprintf(buf, sizeof(buf), "{\"estop\":%s,\"rfReady\":%s,\"gateway\":%s}\n", flags & 1 ? "true" : "false", flags & 2 ? "true" : "false", flags & 4 ? "true" : "false");
    return sendLine(peer, buf);
  }

  /// @param reported Set to the state the answer showed, so that a watching client hears of any later one
  bool handle(Peer& peer, std::string_view line, bool& watch, int& reported)
  {
    JSON::JsonDocument doc;
    constexpr auto invalid = "{\"error\":\"invalid request\"}\n";
    if (!doc.parse(line)) return sendLine(peer, invalid);
    char scratch[16];
    auto op = doc.root()["op"].tryGetStrView(scratch);
    if (!op) return sendLine(peer, invalid);
    if (*op == "watch" || *op == "status") {
      watch    = *op == "watch";
      reported = statusBits();
      return status(peer, reported);
    }
    if (*op == "estop") {
      EStopManager::SoftwareTrigger();
      return sendLine(peer, "{\"accepted\":true}\n");
    }
    if (*op != "control") return sendLine(peer, invalid);
    auto cmd = Serialization::JsonSerial::ParseShockerCommand(doc.root());
    // The PET998DR termination fix is on a separate branch. Fail closed until verified.
    if (!cmd || cmd->model == ShockerModelType::Petrainer998DR || cmd->intensity > 100 || cmd->durationMs > 10000) return sendLine(peer, invalid);
    bool accepted = CommandHandler::HandleCommand(cmd->model, cmd->id, cmd->command, cmd->intensity, cmd->durationMs);
    return sendLine(peer, accepted ? "{\"accepted\":true}\n" : "{\"accepted\":false}\n");
  }

  void session(int fd, const Network& network, const Config::LanConfig& settings)
  {
    auto accepted = xTaskGetTickCount();
    if (!setNonBlocking(fd)) return;
    Peer peer(fd, network, settings);
    if (!authenticate(peer, accepted)) return;
    char line[512];
    size_t used    = 0;
    bool watch     = false;
    int last       = statusBits();
    auto lastInput = xTaskGetTickCount();
    while (peer.valid() && xTaskGetTickCount() - lastInput < kIdleTimeout) {
      int now = statusBits();
      if (watch && now != last && !status(peer, now)) return;
      last = now;
      if (esp_tls_get_bytes_avail(peer.tls.get()) <= 0 && !ready(fd)) continue;
      char input[256];
      peer.beginSlice();
      auto n = esp_tls_conn_read(peer.tls.get(), input, sizeof(input));
      if (wouldBlock(n)) {
        vTaskDelay(1);
        continue;
      }
      if (n <= 0) return;
      for (int i = 0; i < n; i++) {
        if (input[i] == '\n') {
          // The key or the route may have changed while waiting for this request
          if (!used || !peer.valid() || !handle(peer, {line, used}, watch, last)) return;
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

  /// @brief Opens the listening socket. Returns the step that failed (with errno set), or nullptr on success.
  const char* openListener(int fd, const Network& network)
  {
    if (fd < 0) return "socket";
    sockaddr_in addr {};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = network.ip;
    addr.sin_port        = htons(8843);
    ifreq iface {};
    if (esp_netif_get_netif_impl_name(network.iface, iface.ifr_name) != ESP_OK) {
      errno = ENODEV;
      return "interface name";
    }
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof(iface))) return "SO_BINDTODEVICE";
    // Connections this side closed stay in TIME_WAIT for two minutes, and would keep the address in use that long
    int reuse = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse))) return "SO_REUSEADDR";
    // A client can be gone again between select and accept, which must not block
    if (!setNonBlocking(fd)) return "O_NONBLOCK";
    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr))) return "bind";
    if (listen(fd, 1)) return "listen";
    return nullptr;
  }

  void run(const Network& network, const Config::LanConfig& settings)
  {
    static int lastError = 0;  // Only the worker task runs this. Retried every second, so log a failure once.
    Socket listener {socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    if (const char* step = openListener(listener.fd, network)) {
      int error = errno;
      if (error != lastError) OS_LOGE(TAG, "Unable to listen, retrying: %s failed (errno %d)", step, error);
      lastError = error;
      return;
    }
    lastError = 0;
    while (stillValid(network, settings)) {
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
