#include <freertos/FreeRTOS.h>

#include "captiveportal/WebSocketEndpoint.h"

const char* const TAG = "CaptivePortalWs";

#include "captiveportal/HttpUtils.h"
#include "GatewayConnectionManager.h"
#include "Logging.h"
#include "message_handlers/WebSocket.h"
#include "rfc8908/RFC8908Handler.h"
#include "serialization/WSLocal.h"
#include "StringHelpers.h"
#include "visual/VisualStateManager.h"
#include "wifi/WiFiManager.h"
#include "wifi/WiFiScanManager.h"

#include <freertos/task.h>
#include <lwip/sockets.h>

#include <cerrno>
#include <string_view>
#include <utility>

// Without it httpd_uri_t has no ws_pre_handshake_cb. sdkconfig.defaults enables it, but an existing sdkconfig wins over
// the defaults, so a build directory configured before the option was added still has it off.
#if !CONFIG_HTTPD_WS_PRE_HANDSHAKE_CB_SUPPORT
#error "CONFIG_HTTPD_WS_PRE_HANDSHAKE_CB_SUPPORT is off: this build directory's sdkconfig predates it. Delete build/<board>/sdkconfig and rebuild."
#endif

using namespace OpenShock;

// The version of the local protocol, as a WebSocket subprotocol. The local schemas have no compatibility rules, so the
// page and the hub must agree on it exactly: a page left open across an update must not decode this hub's messages. Bump
// it here and in the frontend's WebSocketClient whenever a local message changes incompatibly.
static constexpr const char* kSubprotocol = "flatbuffers.v2";

// How long one write to a WebSocket client may block the httpd task. Well below the HTTP timeout: a client that has not
// drained its socket for this long is gone or asleep, and everyone else is waiting behind it.
static constexpr uint32_t kSendTimeoutMs = 2000;
// How long one drain may keep sending before it lets httpd serve requests, closes and a shutdown.
static constexpr uint32_t kDrainBudgetMs = 250;

void CaptivePortal::WebSocketEndpoint::registerHandler(httpd_handle_t server)
{
  m_server = server;

  httpd_uri_t ws              = {};
  ws.uri                      = "/ws";
  ws.method                   = HTTP_GET;
  ws.handler                  = &WebSocketEndpoint::wsHandler;
  ws.user_ctx                 = this;
  ws.is_websocket             = true;
  ws.handle_ws_control_frames = false;
  ws.supported_subprotocol    = kSubprotocol;
  ws.ws_pre_handshake_cb      = &WebSocketEndpoint::wsPreHandshake;
  ws.ws_post_handshake_cb     = &WebSocketEndpoint::wsPostHandshake;
  if (httpd_register_uri_handler(m_server, &ws) != ESP_OK) {
    OS_LOGE(TAG, "Failed to register WebSocket handler");
  }
}

namespace {
  // Per-session context so httpd's free callback can reap the fd->id slot on close.
  struct WsSessCtx {
    OpenShock::CaptivePortal::WebSocketEndpoint* self;
    int fd;
  };

#if defined(CONFIG_HTTPD_QUEUE_WORK_BLOCKING)
  // httpd_queue_work is called from the httpd task itself (drainSends); a blocking mailbox would deadlock it
#error "CONFIG_HTTPD_QUEUE_WORK_BLOCKING must be disabled"
#endif

  // Replaces httpd's send for WebSocket sessions. lwIP reports a write that timed out half way as a short success, and
  // httpd's frame code only checks for a negative result: the client would be kept with a cut-off frame and take the
  // next one's header for the rest of it.
  int sendAllOrFail(httpd_handle_t, int fd, const char* buf, size_t len, int flags)
  {
    if (buf == nullptr) {
      return HTTPD_SOCK_ERR_INVALID;
    }
    ssize_t sent = send(fd, buf, len, flags);
    if (sent < 0) {
      return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? HTTPD_SOCK_ERR_TIMEOUT : HTTPD_SOCK_ERR_FAIL;
    }
    return static_cast<size_t>(sent) == len ? static_cast<int>(sent) : HTTPD_SOCK_ERR_TIMEOUT;
  }

  // Whether the client offers our subprotocol. httpd does not refuse a mismatch, it only leaves the header out of its
  // answer, and it reads no more than 49 characters of the offer: one that does not fit is refused, as httpd could miss
  // the match in it.
  bool offersSubprotocol(httpd_req_t* req)
  {
    char offered[49];
    if (httpd_req_get_hdr_value_str(req, "Sec-WebSocket-Protocol", offered, sizeof(offered)) != ESP_OK) {
      return false;
    }
    std::string_view rest(offered);
    while (!rest.empty()) {
      auto [name, tail] = StringSplitByFirst(rest, ',');
      if (StringTrim(name) == kSubprotocol) {
        return true;
      }
      rest = tail;
    }
    return false;
  }

}  // namespace

int CaptivePortal::WebSocketEndpoint::idForFd(int fd)
{
  ScopedLock lock__(&m_clientsMutex);
  for (uint8_t i = 0; i < CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS; ++i) {
    if (m_clients[i].used && m_clients[i].fd == fd) {
      return i;
    }
  }
  return -1;
}

uint32_t CaptivePortal::WebSocketEndpoint::sessionForId(uint8_t socketId)
{
  ScopedLock lock__(&m_clientsMutex);
  if (socketId < CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS && m_clients[socketId].used && !m_clients[socketId].dead) {
    return m_clients[socketId].session;
  }
  return 0;
}

bool CaptivePortal::WebSocketEndpoint::isFull()
{
  ScopedLock lock__(&m_clientsMutex);
  for (const WsClient& client : m_clients) {
    if (!client.used) {
      return false;
    }
  }
  return true;
}

uint8_t CaptivePortal::WebSocketEndpoint::onWsOpen(int fd)
{
  // Ready includes the current LED state. Older notices belong to earlier connections,
  // even if they reach the event loop or the send queue after this handshake.
  const auto ledNoticeAtConnect = VisualStateManager::LastLedNoticeId();
  ScopedLock lock__(&m_clientsMutex);

  // Idempotent: an fd already tracked keeps its id.
  for (uint8_t i = 0; i < CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS; ++i) {
    if (m_clients[i].used && m_clients[i].fd == fd) {
      return i;
    }
  }

  for (uint8_t i = 0; i < CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS; ++i) {
    if (!m_clients[i].used) {
      if (++m_lastSession == kBroadcast) {
        ++m_lastSession;
      }
      m_clients[i].used               = true;
      m_clients[i].dead               = false;
      m_clients[i].closeQueued        = false;
      m_clients[i].session            = m_lastSession;
      m_clients[i].ledNoticeAtConnect = ledNoticeAtConnect;
      m_clients[i].fd                 = fd;
      m_clients[i].reasmActive        = false;
      m_clients[i].reasmType          = WebSocketMessageType::Binary;
      m_clients[i].reasm.clear();
      return i;
    }
  }

  return 0xFF;  // full
}

void CaptivePortal::WebSocketEndpoint::onWsClose(int fd)
{
  int id = -1;
  {
    ScopedLock lock__(&m_clientsMutex);
    for (uint8_t i = 0; i < CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS; ++i) {
      if (m_clients[i].used && m_clients[i].fd == fd) {
        m_clients[i].used        = false;
        m_clients[i].reasmActive = false;
        m_clients[i].reasm.clear();
        id = i;
        break;
      }
    }
  }

  if (id >= 0) {
    handleWebSocketClientDisconnected(static_cast<uint8_t>(id));
  }
}

void CaptivePortal::WebSocketEndpoint::wsSessCtxFree(void* ctx)
{
  auto* c = static_cast<WsSessCtx*>(ctx);
  if (c == nullptr) {
    return;
  }
  c->self->onWsClose(c->fd);
  delete c;
}

// httpd does not call the URI handler for the handshake (esp_http_server's httpd_uri.c), only this callback, right
// after it has switched the socket to WebSocket: allocate an id, arm the disconnect hook and greet the client.
// The /ws route is registered directly (it needs the websocket fields), so it does its own Host check, here before
// httpd answers the handshake. Failing closes the connection after the redirect is sent.
esp_err_t CaptivePortal::WebSocketEndpoint::wsPreHandshake(httpd_req_t* req)
{
  if (RFC8908::IsForeignHost(req)) {
    OS_LOGW(TAG, "Rejecting WebSocket for another host on fd %d", httpd_req_to_sockfd(req));
    RFC8908::EmitRedirect(req);
    return ESP_FAIL;
  }
  if (!isAllowedOrigin(req)) {
    OS_LOGW(TAG, "Rejecting WebSocket from another origin on fd %d", httpd_req_to_sockfd(req));
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, nullptr);
    return ESP_FAIL;
  }
  if (!offersSubprotocol(req)) {
    OS_LOGW(TAG, "Rejecting WebSocket without the %s subprotocol on fd %d: the page is from another firmware version", kSubprotocol, httpd_req_to_sockfd(req));
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unsupported WebSocket subprotocol, reload the page");
    return ESP_FAIL;
  }
  if (static_cast<WebSocketEndpoint*>(req->user_ctx)->isFull()) {
    OS_LOGW(TAG, "WebSocket client table full, rejecting fd %d", httpd_req_to_sockfd(req));
    sendResp(req, S503, nullptr, "Too many WebSocket clients");
    return ESP_FAIL;
  }
  return ESP_OK;
}

esp_err_t CaptivePortal::WebSocketEndpoint::wsPostHandshake(httpd_req_t* req)
{
  auto* self = static_cast<WebSocketEndpoint*>(req->user_ctx);
  int fd     = httpd_req_to_sockfd(req);

  uint8_t id = self->onWsOpen(fd);
  if (id == 0xFF) {
    OS_LOGW(TAG, "WebSocket client table full, rejecting fd %d", fd);
    return ESP_FAIL;  // Closes the session
  }

  timeval timeout = {.tv_sec = kSendTimeoutMs / 1000, .tv_usec = (kSendTimeoutMs % 1000) * 1000};
  if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0) {
    OS_LOGW(TAG, "Failed to set the send timeout on fd %d (errno %d)", fd, errno);
  }
  httpd_sess_set_send_override(self->m_server, fd, &sendAllOrFail);

  auto* sessCtx = new WsSessCtx {self, fd};
  httpd_sess_set_ctx(self->m_server, fd, sessCtx, &WebSocketEndpoint::wsSessCtxFree);

  // From here on closing the session frees its slot (wsSessCtxFree)
  if (!self->handleWebSocketClientConnected(req, id)) {
    OS_LOGW(TAG, "Failed to greet WebSocket client #%u, closing it", id);
    return ESP_FAIL;
  }
  return ESP_OK;
}

esp_err_t CaptivePortal::WebSocketEndpoint::wsHandler(httpd_req_t* req)
{
  auto* self = static_cast<WebSocketEndpoint*>(req->user_ctx);
  int fd     = httpd_req_to_sockfd(req);

  // A plain GET /ws without the upgrade headers reaches here as an ordinary request: treat it like any other miss
  if (httpd_ws_get_fd_info(req->handle, fd) != HTTPD_WS_CLIENT_WEBSOCKET) {
    return RFC8908::HandleMiss(req);
  }

  // Data frame: two-call recv (length first, then payload).
  httpd_ws_frame_t frame = {};
  esp_err_t ret          = httpd_ws_recv_frame(req, &frame, 0);
  if (ret != ESP_OK) {
    return ret;
  }

  if (frame.len == 0) {
    return self->onWsFrame(fd, frame.type, frame.final, {});
  }

  if (frame.len > CONFIG_OPENSHOCK_LOCAL_MAX_MESSAGE_SIZE) {  // Nothing larger is accepted by the local message handler, so don't buffer it
    OS_LOGE(TAG, "WebSocket frame too large (%u bytes), dropping", static_cast<unsigned>(frame.len));
    return ESP_FAIL;
  }

  // onWsFrame copies what it keeps (reassembly), so the buffer is free again once it returns
  std::vector<uint8_t>& buf = self->m_rxBuf;
  if (buf.size() < frame.len) {
    buf.resize(frame.len);
  }
  frame.payload = buf.data();
  ret           = httpd_ws_recv_frame(req, &frame, frame.len);
  if (ret != ESP_OK) {
    return ret;
  }

  return self->onWsFrame(fd, frame.type, frame.final, {buf.data(), frame.len});
}

esp_err_t CaptivePortal::WebSocketEndpoint::onWsFrame(int fd, httpd_ws_type_t opcode, bool final, std::span<const uint8_t> payload)
{
  int idx = idForFd(fd);
  if (idx < 0) {
    // wsPostHandshake() registers every client it keeps. Registering one here would leak its slot: only the session
    // context set there gives it back.
    OS_LOGW(TAG, "WebSocket frame from unregistered fd %d, closing it", fd);
    return ESP_FAIL;
  }
  uint8_t socketId = static_cast<uint8_t>(idx);

  switch (opcode) {
    case HTTPD_WS_TYPE_TEXT:
    case HTTPD_WS_TYPE_BINARY:
    {
      WebSocketMessageType type = (opcode == HTTPD_WS_TYPE_TEXT) ? WebSocketMessageType::Text : WebSocketMessageType::Binary;
      {
        ScopedLock lock__(&m_clientsMutex);
        if (m_clients[idx].reasmActive) {
          // A new message started before the previous fragmented one finished; drop the stale fragments
          OS_LOGW(TAG, "WebSocket client %u started a new message mid-fragment, dropping the old one", socketId);
          m_clients[idx].reasmActive = false;
          m_clients[idx].reasm.clear();
        }
        if (!final) {
          m_clients[idx].reasmActive = true;
          m_clients[idx].reasmType   = type;
          m_clients[idx].reasm.assign(payload.begin(), payload.end());
          break;
        }
      }
      dispatchWsMessage(socketId, type, payload);
      break;
    }
    case HTTPD_WS_TYPE_CONTINUE:
    {
      WebSocketMessageType type;
      std::vector<uint8_t> full;
      {
        ScopedLock lock__(&m_clientsMutex);
        if (!m_clients[idx].reasmActive) {
          OS_LOGW(TAG, "WebSocket client %u sent a continuation frame without a message start, dropping it", socketId);
          break;
        }
        // The frame check only bounds single frames; also bound the reassembled message
        if (m_clients[idx].reasm.size() + payload.size() > CONFIG_OPENSHOCK_LOCAL_MAX_MESSAGE_SIZE) {
          OS_LOGE(TAG, "WebSocket client %u fragmented message exceeds %d bytes, closing", socketId, CONFIG_OPENSHOCK_LOCAL_MAX_MESSAGE_SIZE);
          m_clients[idx].reasmActive = false;
          m_clients[idx].reasm.clear();
          m_clients[idx].reasm.shrink_to_fit();
          return ESP_FAIL;
        }
        m_clients[idx].reasm.insert(m_clients[idx].reasm.end(), payload.begin(), payload.end());
        if (!final) {
          break;
        }
        type                       = m_clients[idx].reasmType;
        full                       = std::move(m_clients[idx].reasm);
        m_clients[idx].reasmActive = false;
        m_clients[idx].reasm.clear();
      }
      dispatchWsMessage(socketId, type, full);
      break;
    }
    default:
      // PING/PONG/CLOSE are handled by httpd (handle_ws_control_frames = false).
      break;
  }
  return ESP_OK;
}

void CaptivePortal::WebSocketEndpoint::dispatchWsMessage(uint8_t socketId, WebSocketMessageType type, std::span<const uint8_t> payload)
{
  switch (type) {
    case WebSocketMessageType::Binary:
      MessageHandlers::WebSocket::HandleLocalBinary(socketId, payload);
      break;
    case WebSocketMessageType::Text:
      OS_LOGE(TAG, "Text messages are not supported");
      break;
    default:
      break;
  }
}

bool CaptivePortal::WebSocketEndpoint::handleWebSocketClientConnected(httpd_req_t* req, uint8_t socketId)
{
  OS_LOGD(TAG, "WebSocket client #%u connected (fd %d)", socketId, httpd_req_to_sockfd(req));

  // We're on the httpd task with a live req; send directly, no copy/queue needed.
  // After a failed send the stream may be cut off mid-frame, so nothing may follow it.
  bool sent    = true;
  auto sendBin = [req, &sent](std::span<const uint8_t> data) -> bool {
    if (!sent) {
      return false;
    }
    httpd_ws_frame_t frame = {};
    frame.final            = true;
    frame.type             = HTTPD_WS_TYPE_BINARY;
    frame.payload          = const_cast<uint8_t*>(data.data());
    frame.len              = data.size();
    sent                   = httpd_ws_send_frame(req, &frame) == ESP_OK;
    return sent;
  };

  WiFiNetwork connectedNetwork;
  WiFiNetwork* connectedNetworkPtr = nullptr;
  if (WiFiManager::GetConnectedNetwork(connectedNetwork)) {
    connectedNetworkPtr = &connectedNetwork;
  }

  Serialization::Local::SerializeReadyMessage(connectedNetworkPtr, GatewayConnectionManager::IsLinked(), socketId, sendBin);
  if (!sent) {
    return false;
  }

  // Send all previously scanned wifi networks
  auto networks = OpenShock::WiFiManager::GetDiscoveredWiFiNetworks();
  Serialization::Local::SerializeWiFiNetworksEvent(Serialization::Types::WifiNetworkEventType::Discovered, networks, sendBin);

  // Nothing scanned yet (e.g. connected at boot, so no auto-scan ran): start one so the list isn't empty
  if (networks.empty() && !WiFiScanManager::IsScanning()) {
    WiFiScanManager::StartScan();
  }
  return sent;
}

void CaptivePortal::WebSocketEndpoint::handleWebSocketClientDisconnected(uint8_t socketId)
{
  OS_LOGD(TAG, "WebSocket client #%u disconnected", socketId);

  // A preview or unsaved brightness it left behind ends now rather than at its timeout. On the httpd task, like the
  // connect handler, so no new client has taken the id yet.
  VisualStateManager::ReleaseLedOverrides(socketId);
}

// ---------------------------------------------------------------------------
// Public WS send API (called from arbitrary tasks -> must copy + queue)
// ---------------------------------------------------------------------------

bool CaptivePortal::WebSocketEndpoint::queueSend(uint32_t session, bool binary, std::span<const uint8_t> data, uint64_t ledNoticeId)
{
  if (m_server == nullptr || m_stopping.load()) {
    return false;
  }

  {
    ScopedLock lock__(&m_sendMutex);
    if (m_sendQueue.size() >= CONFIG_OPENSHOCK_PORTAL_WS_MAX_QUEUED_SENDS) {
      OS_LOGW(TAG, "WebSocket send queue full, dropping message");
      return false;
    }
    m_sendQueue.push_back(WsSend {.session = session, .binary = binary, .ledNoticeId = ledNoticeId, .data = std::vector<uint8_t>(data.begin(), data.end())});
  }

  scheduleDrain();
  return true;
}

// Rings the doorbell unless a drain is already pending; that drain picks up everything queued so far
void CaptivePortal::WebSocketEndpoint::scheduleDrain()
{
  if (!m_drainQueued.exchange(true)) {
    if (httpd_queue_work(m_server, &WebSocketEndpoint::wsDrainWork, this) != ESP_OK) {
      m_drainQueued.store(false);
      // The messages stay queued: the next send, or retryDrain() on the manager's next tick, tries again
      OS_LOGW(TAG, "httpd work queue full, WebSocket send delayed");
    }
  }
}

void CaptivePortal::WebSocketEndpoint::retryDrain()
{
  if (m_server == nullptr || m_drainQueued.load()) {
    return;
  }

  bool pending = false;
  {
    ScopedLock lock__(&m_sendMutex);
    pending = !m_sendQueue.empty();
  }
  if (!pending) {
    ScopedLock lock__(&m_clientsMutex);
    for (const WsClient& client : m_clients) {
      pending |= client.used && client.dead && !client.closeQueued;
    }
  }
  if (pending) {
    scheduleDrain();
  }
}

void CaptivePortal::WebSocketEndpoint::beginStop()
{
  m_stopping.store(true);
}

// Runs on the httpd task. httpd_stop (in the destructor) joins that task before any member is destroyed, and a drain
// still in httpd's mailbox then never runs, so `this` is valid here.
void CaptivePortal::WebSocketEndpoint::wsDrainWork(void* arg)
{
  static_cast<WebSocketEndpoint*>(arg)->drainSends();
}

void CaptivePortal::WebSocketEndpoint::drainSends()
{
  const TickType_t start = xTaskGetTickCount();

  // Closes httpd's mailbox had no room for last time
  closeDeadClients();

  while (!m_stopping.load()) {
    WsSend send;
    {
      ScopedLock lock__(&m_sendMutex);
      if (m_sendQueue.empty()) {
        break;
      }
      send = std::move(m_sendQueue.front());
      m_sendQueue.pop_front();
    }

    if (!deliver(send, start)) {
      // Yield to httpd without letting later messages overtake this broadcast.
      ScopedLock lock__(&m_sendMutex);
      m_sendQueue.push_front(std::move(send));
      break;
    }
    if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(kDrainBudgetMs)) {
      break;
    }
  }

  // Clear the doorbell, then look again: a producer that saw it set before the clear didn't schedule a drain
  m_drainQueued.store(false);
  if (m_stopping.load()) {
    return;
  }
  {
    ScopedLock lock__(&m_sendMutex);
    if (m_sendQueue.empty()) {
      return;
    }
  }
  scheduleDrain();
}

bool CaptivePortal::WebSocketEndpoint::deliver(WsSend& send, TickType_t start)
{
  httpd_ws_frame_t frame = {};
  frame.final            = true;
  frame.type             = send.binary ? HTTPD_WS_TYPE_BINARY : HTTPD_WS_TYPE_TEXT;
  frame.payload          = send.data.data();
  frame.len              = send.data.size();

  for (uint8_t i = 0; i < CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS; ++i) {
    if (m_stopping.load()) {
      return true;  // Discard the rest of this message during shutdown.
    }
    if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(kDrainBudgetMs)) {
      return false;
    }

    int fd;
    uint32_t session;
    {
      ScopedLock lock__(&m_clientsMutex);
      const WsClient& client = m_clients[i];
      if (!client.used || client.dead || send.delivered[i] == client.session || (send.session != kBroadcast && client.session != send.session)) {
        continue;
      }
      if (send.ledNoticeId != 0 && send.ledNoticeId <= client.ledNoticeAtConnect) {
        continue;
      }
      fd      = client.fd;
      session = client.session;
    }
    // Clients come and go on this task only, so the fd is still this client's
    if (httpd_ws_get_fd_info(m_server, fd) != HTTPD_WS_CLIENT_WEBSOCKET) {
      continue;
    }

    if (httpd_ws_send_frame_async(m_server, fd, &frame) != ESP_OK) {
      // Gone, asleep, or its buffers are full. Every later send would wait for the full timeout too, and the frame may
      // have been cut short, so this client is done; the web UI reconnects.
      OS_LOGW(TAG, "Failed to send to WebSocket client #%u, closing it", i);
      {
        ScopedLock lock__(&m_clientsMutex);
        m_clients[i].dead = true;
      }
      closeDeadClients();
      return false;
    }

    send.delivered[i] = session;
    // httpd only counts inbound requests as activity, so a push-only WebSocket would look idle to the LRU purge.
    httpd_sess_update_lru_counter(m_server, fd);
  }
  return true;
}

// Httpd task only. httpd closes a session from a work item, not here; one its mailbox refuses is tried again by the
// next drain, which retryDrain() schedules.
void CaptivePortal::WebSocketEndpoint::closeDeadClients()
{
  ScopedLock lock__(&m_clientsMutex);
  for (WsClient& client : m_clients) {
    if (client.used && client.dead && !client.closeQueued) {
      client.closeQueued = httpd_sess_trigger_close(m_server, client.fd) == ESP_OK;
    }
  }
}

bool CaptivePortal::WebSocketEndpoint::sendMessageTXT(uint8_t socketId, std::string_view data)
{
  uint32_t session = sessionForId(socketId);
  if (session == 0) {
    return false;
  }
  return queueSend(session, false, {reinterpret_cast<const uint8_t*>(data.data()), data.size()});
}

bool CaptivePortal::WebSocketEndpoint::sendMessageBIN(uint8_t socketId, std::span<const uint8_t> data)
{
  uint32_t session = sessionForId(socketId);
  if (session == 0) {
    return false;
  }
  return queueSend(session, true, data);
}

bool CaptivePortal::WebSocketEndpoint::broadcastMessageTXT(std::string_view data)
{
  return queueSend(kBroadcast, false, {reinterpret_cast<const uint8_t*>(data.data()), data.size()});
}

bool CaptivePortal::WebSocketEndpoint::broadcastLedStatus(uint64_t noticeId, std::span<const uint8_t> data)
{
  return queueSend(kBroadcast, true, data, noticeId);
}

bool CaptivePortal::WebSocketEndpoint::broadcastMessageBIN(std::span<const uint8_t> data)
{
  return queueSend(kBroadcast, true, data);
}

bool CaptivePortal::WebSocketEndpoint::hasClients()
{
  ScopedLock lock__(&m_clientsMutex);
  for (uint8_t i = 0; i < CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS; ++i) {
    if (m_clients[i].used && !m_clients[i].dead) {
      return true;
    }
  }
  return false;
}
