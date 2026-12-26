#pragma once

#include <freertos/FreeRTOS.h>

#include "captiveportal/WsOutbox.h"
#include "enums/WebSocketMessageType.h"
#include "OpenShock.h"
#include "SimpleMutex.h"

#include <esp_http_server.h>

#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace OpenShock::CaptivePortal {
  /// @brief The portal's /ws route: client table, fragment reassembly, local message dispatch and the outbound queue.
  class WebSocketEndpoint {
    DISABLE_COPY(WebSocketEndpoint);
    DISABLE_MOVE(WebSocketEndpoint);

  public:
    WebSocketEndpoint();

    /// @brief Attaches to a started server. Stop the server before destroying this: its session callbacks land here.
    void registerHandler(httpd_handle_t server);

    /// @brief Schedules a drain if sends or closes are waiting and none is pending: retries what httpd's work mailbox
    ///        refused. Called from the manager's tick.
    void retryDrain();

    // WS sends invoked from arbitrary tasks (WiFiManager, GatewayConnectionManager,
    // the captive-portal manager task). httpd frames may only be written from the
    // httpd task, so these copy the payload into a bounded queue that the httpd task
    // drains. Return false when the message was dropped.
    bool sendMessageTXT(uint8_t socketId, std::string_view data);
    bool sendMessageBIN(uint8_t socketId, std::span<const uint8_t> data);
    bool broadcastMessageTXT(std::string_view data);
    bool broadcastMessageBIN(std::span<const uint8_t> data);
    bool hasClients();

  private:
    // A fragmented message in progress on a client
    struct Reassembly {
      bool active               = false;
      WebSocketMessageType type = WebSocketMessageType::Binary;
      std::vector<uint8_t> data;
    };

    static esp_err_t wsPreHandshake(httpd_req_t* req);
    static esp_err_t wsPostHandshake(httpd_req_t* req);
    static esp_err_t wsHandler(httpd_req_t* req);

    void onWsClose(int fd);
    esp_err_t onWsFrame(int fd, httpd_ws_type_t opcode, bool final, std::span<const uint8_t> payload);
    void dispatchWsMessage(uint8_t socketId, WebSocketMessageType type, std::span<const uint8_t> payload);
    [[nodiscard]] bool handleWebSocketClientConnected(httpd_req_t* req, uint8_t socketId);
    void handleWebSocketClientDisconnected(uint8_t socketId);

    bool queueSend(uint8_t socketId, bool binary, std::span<const uint8_t> data);  // WsOutbox::kNoClient to broadcast
    static void wsDrainWork(void* arg);
    void scheduleDrain();
    void drainSends();
    void requestCloses();

    // Per-session free callback fired by httpd on socket close/LRU/timeout.
    static void wsSessCtxFree(void* ctx);

    httpd_handle_t m_server = nullptr;

    Reassembly m_reassembly[CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS];  // By client id. httpd task only.

    // The clients and the sends waiting for the httpd task. httpd's own work mailbox is only a few slots deep (and
    // shared with its control messages), so it carries at most one pending drain request ("doorbell") instead of one
    // per message.
    SimpleMutex m_outboxMutex;
    WsOutbox m_outbox;
    std::atomic<bool> m_drainQueued = false;
  };
}  // namespace OpenShock::CaptivePortal
