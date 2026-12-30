#pragma once

#include <freertos/FreeRTOS.h>

#include "enums/WebSocketMessageType.h"
#include "OpenShock.h"
#include "SimpleMutex.h"

#include <esp_http_server.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <span>
#include <string_view>
#include <vector>

namespace OpenShock::CaptivePortal {
  /// @brief The portal's /ws route: client table, fragment reassembly, local message dispatch and the outbound queue.
  class WebSocketEndpoint {
    DISABLE_COPY(WebSocketEndpoint);
    DISABLE_MOVE(WebSocketEndpoint);

  public:
    WebSocketEndpoint() = default;

    /// @brief Attaches to a started server. Stop the server before destroying this: its session callbacks land here.
    void registerHandler(httpd_handle_t server);

    /// @brief Schedules a drain if sends (or failed clients) are waiting and none is pending: retries a doorbell
    ///        httpd's work mailbox refused. Called from the manager's tick.
    void retryDrain();

    /// @brief Drops what is queued and stops sending, so that httpd_stop waits for one send at most. Any task.
    void beginStop();

    // WS sends invoked from arbitrary tasks (WiFiManager, GatewayConnectionManager,
    // the captive-portal manager task). httpd frames may only be written from the
    // httpd task, so these copy the payload into a bounded queue that the httpd task
    // drains. Return false when the message was dropped.
    bool sendMessageTXT(uint8_t socketId, std::string_view data);
    bool sendMessageBIN(uint8_t socketId, std::span<const uint8_t> data);
    bool broadcastMessageTXT(std::string_view data);
    bool broadcastMessageBIN(std::span<const uint8_t> data);
    bool broadcastLedStatus(uint64_t noticeId, std::span<const uint8_t> data);
    /// @brief Whether a client is connected, not counting one that a send failed for and that is being closed.
    bool hasClients();

  private:
    struct WsClient {
      bool used;
      bool dead;                       // A send failed: nothing more is sent to it, and it is to be closed
      bool closeQueued;                // httpd has accepted the close; only meaningful while dead
      int fd;
      uint32_t session;                // Unique to this connection: fds and slots are reused, this is not. Never 0.
      uint64_t ledNoticeAtConnect;
      bool reasmActive;                // a fragmented message is in progress
      WebSocketMessageType reasmType;  // opcode of an in-progress fragmented message
      std::vector<uint8_t> reasm;      // reassembly buffer for continuation frames
    };

    static esp_err_t wsPreHandshake(httpd_req_t* req);
    static esp_err_t wsPostHandshake(httpd_req_t* req);
    static esp_err_t wsHandler(httpd_req_t* req);

    uint8_t onWsOpen(int fd);
    void onWsClose(int fd);
    // An error closes the session
    esp_err_t onWsFrame(int fd, httpd_ws_type_t opcode, bool final, std::span<const uint8_t> payload);
    void dispatchWsMessage(uint8_t socketId, WebSocketMessageType type, std::span<const uint8_t> payload);
    bool handleWebSocketClientConnected(httpd_req_t* req, uint8_t socketId);  // False when the greeting did not go out
    void handleWebSocketClientDisconnected(uint8_t socketId);

    uint32_t sessionForId(uint8_t socketId);  // 0 if there is no live client with this id
    int idForFd(int fd);                      // -1 if not found
    bool isFull();

    bool queueSend(uint32_t session, bool binary, std::span<const uint8_t> data, uint64_t ledNoticeId = 0);
    static void wsDrainWork(void* arg);
    void scheduleDrain();
    void drainSends();
    void closeDeadClients();

    // Per-session free callback fired by httpd on socket close/LRU/timeout.
    static void wsSessCtxFree(void* ctx);

    httpd_handle_t m_server = nullptr;

    WsClient m_clients[CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS] {};
    uint32_t m_lastSession = 0;  // Guarded by m_clientsMutex
    SimpleMutex m_clientsMutex;

    // Received frame payloads, reused across frames: only wsHandler, on the single httpd task, touches it. Grows to
    // the largest frame seen, at most CONFIG_OPENSHOCK_LOCAL_MAX_MESSAGE_SIZE, and lives as long as the portal.
    std::vector<uint8_t> m_rxBuf;

    struct WsSend {
      uint32_t session;                                            // kBroadcast for every client
      bool binary;
      uint32_t delivered[CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS] {};  // Last session served in each reusable slot
      uint64_t ledNoticeId;                                        // Zero for ordinary messages
      std::vector<uint8_t> data;
    };
    static constexpr uint32_t kBroadcast = 0;

    bool deliver(WsSend& send, TickType_t start);  // False if a later drain should resume this send

    // Sends waiting for the httpd task. httpd's own work mailbox is only a few slots deep (and shared with its
    // control messages), so it carries at most one pending drain request ("doorbell") instead of one per message.
    SimpleMutex m_sendMutex;
    std::deque<WsSend> m_sendQueue;
    std::atomic<bool> m_drainQueued = false;
    std::atomic<bool> m_stopping    = false;
  };
}  // namespace OpenShock::CaptivePortal
