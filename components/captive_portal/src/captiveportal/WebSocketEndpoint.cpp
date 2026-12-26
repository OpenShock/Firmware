#include <freertos/FreeRTOS.h>

#include "captiveportal/WebSocketEndpoint.h"

const char* const TAG = "CaptivePortalWs";

#include "captiveportal/HttpUtils.h"
#include "GatewayConnectionManager.h"
#include "Logging.h"
#include "message_handlers/WebSocket.h"
#include "rfc8908/RFC8908Handler.h"
#include "serialization/WSLocal.h"
#include "wifi/WiFiManager.h"
#include "wifi/WiFiScanManager.h"

#include <lwip/sockets.h>

#include <cerrno>
#include <utility>

using namespace OpenShock;

#if !defined(CONFIG_HTTPD_WS_PRE_HANDSHAKE_CB_SUPPORT)
// Without it the Host and Origin checks would silently not run
#error "CONFIG_HTTPD_WS_PRE_HANDSHAKE_CB_SUPPORT must be enabled"
#endif

static_assert(CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS <= CaptivePortal::WsOutbox::kMaxCapacity);

// Sends per work item of the httpd task; it serves requests, closes and the shutdown message in between
static constexpr int kMaxSendsPerDrain = 8;

CaptivePortal::WebSocketEndpoint::WebSocketEndpoint()
  : m_reassembly()
  , m_outboxMutex()
  , m_outbox(CONFIG_OPENSHOCK_PORTAL_MAX_CLIENTS, CONFIG_OPENSHOCK_PORTAL_WS_MAX_QUEUED_SENDS)
{
}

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
  ws.supported_subprotocol    = "flatbuffers";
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

  // httpd's send takes a short write (the send timeout ran out halfway) for success, which leaves half a frame on the
  // wire and the next one's header is read as its payload. A frame that does not go out whole fails the client.
  int sendAll(httpd_handle_t, int fd, const char* buf, size_t len, int flags)
  {
    if (buf == nullptr) {
      return HTTPD_SOCK_ERR_INVALID;
    }
    int sent = send(fd, buf, len, flags);
    if (sent < 0) {
      return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? HTTPD_SOCK_ERR_TIMEOUT : HTTPD_SOCK_ERR_FAIL;
    }
    return static_cast<size_t>(sent) == len ? sent : HTTPD_SOCK_ERR_TIMEOUT;
  }
}  // namespace

void CaptivePortal::WebSocketEndpoint::onWsClose(int fd)
{
  uint8_t id;
  {
    ScopedLock lock__(&m_outboxMutex);
    id = m_outbox.close(fd);
  }
  if (id != WsOutbox::kNoClient) {
    m_reassembly[id] = {};
    handleWebSocketClientDisconnected(id);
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

// The /ws route is registered directly (it needs the websocket fields), so it does its own Host and Origin check, here
// before httpd answers the handshake. A full table is refused here too, while the client can still be told. Failing
// closes the connection after the response is sent.
esp_err_t CaptivePortal::WebSocketEndpoint::wsPreHandshake(httpd_req_t* req)
{
  if (RFC8908::IsForeignHost(req)) {
    OS_LOGW(TAG, "Rejecting WebSocket for another host on fd %d", httpd_req_to_sockfd(req));
    RFC8908::EmitRedirect(req);
    return ESP_FAIL;
  }
  if (!isAllowedOrigin(req)) {
    OS_LOGW(TAG, "Rejecting WebSocket from another origin on fd %d", httpd_req_to_sockfd(req));
    sendResp(req, S403, nullptr, {});
    return ESP_FAIL;
  }

  auto* self = static_cast<WebSocketEndpoint*>(req->user_ctx);
  bool full;
  {
    ScopedLock lock__(&self->m_outboxMutex);
    full = self->m_outbox.isFull();
  }
  if (full) {
    OS_LOGW(TAG, "WebSocket client table full, rejecting fd %d", httpd_req_to_sockfd(req));
    sendResp(req, S503, nullptr, {});
    return ESP_FAIL;
  }
  return ESP_OK;
}

// httpd does not call the URI handler for the handshake (esp_http_server's httpd_uri.c), only this callback, right
// after it has switched the socket to WebSocket: allocate an id, arm the disconnect hook and greet the client. Failing
// closes the connection, which runs the disconnect hook if it was armed.
esp_err_t CaptivePortal::WebSocketEndpoint::wsPostHandshake(httpd_req_t* req)
{
  auto* self = static_cast<WebSocketEndpoint*>(req->user_ctx);
  int fd     = httpd_req_to_sockfd(req);

  uint8_t id;
  {
    ScopedLock lock__(&self->m_outboxMutex);
    id = self->m_outbox.open(fd);
  }
  if (id == WsOutbox::kNoClient) {
    OS_LOGW(TAG, "WebSocket client table full, rejecting fd %d", fd);
    return ESP_FAIL;
  }

  auto* sessCtx = new WsSessCtx {self, fd};
  httpd_sess_set_ctx(self->m_server, fd, sessCtx, &WebSocketEndpoint::wsSessCtxFree);
  httpd_sess_set_send_override(self->m_server, fd, sendAll);

  return self->handleWebSocketClientConnected(req, id) ? ESP_OK : ESP_FAIL;
}

esp_err_t CaptivePortal::WebSocketEndpoint::wsHandler(httpd_req_t* req)
{
  auto* self = static_cast<WebSocketEndpoint*>(req->user_ctx);
  int fd     = httpd_req_to_sockfd(req);

  // A plain GET without an upgrade ends up here as well
  if (httpd_ws_get_fd_info(self->m_server, fd) != HTTPD_WS_CLIENT_WEBSOCKET) {
    return RFC8908::EmitRedirect(req);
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

  std::vector<uint8_t> buf(frame.len);
  frame.payload = buf.data();
  ret           = httpd_ws_recv_frame(req, &frame, frame.len);
  if (ret != ESP_OK) {
    return ret;
  }

  return self->onWsFrame(fd, frame.type, frame.final, {buf.data(), frame.len});
}

// Failing closes the connection
esp_err_t CaptivePortal::WebSocketEndpoint::onWsFrame(int fd, httpd_ws_type_t opcode, bool final, std::span<const uint8_t> payload)
{
  uint8_t socketId;
  {
    ScopedLock lock__(&m_outboxMutex);
    socketId = m_outbox.idForFd(fd);
  }
  if (socketId == WsOutbox::kNoClient) {
    // Rejected, or it failed a send and is waiting to be closed. Never register it here: without the disconnect hook
    // its slot would stay taken for good.
    OS_LOGW(TAG, "WebSocket frame from a client that is not connected (fd %d), closing", fd);
    return ESP_FAIL;
  }

  Reassembly& reasm = m_reassembly[socketId];

  switch (opcode) {
    case HTTPD_WS_TYPE_TEXT:
    case HTTPD_WS_TYPE_BINARY:
    {
      WebSocketMessageType type = (opcode == HTTPD_WS_TYPE_TEXT) ? WebSocketMessageType::Text : WebSocketMessageType::Binary;
      if (reasm.active) {
        // A new message started before the previous fragmented one finished; drop the stale fragments
        OS_LOGW(TAG, "WebSocket client %u started a new message mid-fragment, dropping the old one", socketId);
        reasm = {};
      }
      if (!final) {
        reasm.active = true;
        reasm.type   = type;
        reasm.data.assign(payload.begin(), payload.end());
        break;
      }
      dispatchWsMessage(socketId, type, payload);
      break;
    }
    case HTTPD_WS_TYPE_CONTINUE:
    {
      if (!reasm.active) {
        OS_LOGW(TAG, "WebSocket client %u sent a continuation frame without a message start, dropping it", socketId);
        break;
      }
      // The frame check only bounds single frames; also bound the reassembled message
      if (reasm.data.size() + payload.size() > CONFIG_OPENSHOCK_LOCAL_MAX_MESSAGE_SIZE) {
        OS_LOGE(TAG, "WebSocket client %u fragmented message exceeds %d bytes, closing", socketId, CONFIG_OPENSHOCK_LOCAL_MAX_MESSAGE_SIZE);
        return ESP_FAIL;
      }
      reasm.data.insert(reasm.data.end(), payload.begin(), payload.end());
      if (!final) {
        break;
      }
      Reassembly full = std::exchange(reasm, {});
      dispatchWsMessage(socketId, full.type, full.data);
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

// False if the client could not be sent its greeting. Without the Ready message the web UI has no config to show, so a
// client that missed it is better off reconnecting.
bool CaptivePortal::WebSocketEndpoint::handleWebSocketClientConnected(httpd_req_t* req, uint8_t socketId)
{
  OS_LOGD(TAG, "WebSocket client #%u connected (fd %d)", socketId, httpd_req_to_sockfd(req));

  // We're on the httpd task with a live req; send directly, no copy/queue needed.
  bool sendFailed = false;
  auto sendBin    = [req, &sendFailed](std::span<const uint8_t> data) -> bool {
    httpd_ws_frame_t frame = {};
    frame.final            = true;
    frame.type             = HTTPD_WS_TYPE_BINARY;
    frame.payload          = const_cast<uint8_t*>(data.data());
    frame.len              = data.size();
    sendFailed             = sendFailed || httpd_ws_send_frame(req, &frame) != ESP_OK;
    return !sendFailed;
  };

  WiFiNetwork connectedNetwork;
  WiFiNetwork* connectedNetworkPtr = nullptr;
  if (WiFiManager::GetConnectedNetwork(connectedNetwork)) {
    connectedNetworkPtr = &connectedNetwork;
  }

  if (!Serialization::Local::SerializeReadyMessage(connectedNetworkPtr, GatewayConnectionManager::IsLinked(), sendBin)) {
    OS_LOGW(TAG, "Failed to greet WebSocket client #%u, closing", socketId);
    return false;
  }

  // Send all previously scanned wifi networks
  auto networks = OpenShock::WiFiManager::GetDiscoveredWiFiNetworks();
  Serialization::Local::SerializeWiFiNetworksEvent(Serialization::Types::WifiNetworkEventType::Discovered, networks, sendBin);
  if (sendFailed) {
    OS_LOGW(TAG, "Failed to send the networks to WebSocket client #%u, closing", socketId);
    return false;
  }

  // Nothing scanned yet (e.g. connected at boot, so no auto-scan ran): start one so the list isn't empty
  if (networks.empty() && !WiFiScanManager::IsScanning()) {
    WiFiScanManager::StartScan();
  }
  return true;
}

void CaptivePortal::WebSocketEndpoint::handleWebSocketClientDisconnected(uint8_t socketId)
{
  OS_LOGD(TAG, "WebSocket client #%u disconnected", socketId);
}

// ---------------------------------------------------------------------------
// Public WS send API (called from arbitrary tasks -> must copy + queue)
// ---------------------------------------------------------------------------

bool CaptivePortal::WebSocketEndpoint::queueSend(uint8_t socketId, bool binary, std::span<const uint8_t> data)
{
  if (m_server == nullptr) {
    return false;
  }

  bool queued;
  bool pending;
  {
    ScopedLock lock__(&m_outboxMutex);
    queued  = socketId == WsOutbox::kNoClient ? m_outbox.broadcast(binary, data) : m_outbox.queue(socketId, binary, data);
    pending = m_outbox.hasPending();
  }
  if (!queued) {
    OS_LOGW(TAG, "WebSocket client gone or send queue full, dropping message");
  }

  if (pending) {
    scheduleDrain();
  }
  return queued;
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
  {
    ScopedLock lock__(&m_outboxMutex);
    if (!m_outbox.hasPending() && !m_outbox.hasCloseRequests()) {
      return;
    }
  }
  scheduleDrain();
}

// Runs on the httpd task. httpd_stop (in the destructor) joins that task before any member is destroyed, and a drain
// still in httpd's mailbox then never runs, so `this` is valid here.
void CaptivePortal::WebSocketEndpoint::wsDrainWork(void* arg)
{
  static_cast<WebSocketEndpoint*>(arg)->drainSends();
}

// Sends a few messages and then lets httpd get on with its other work: everything it does runs on this one task, the
// closes requested here and httpd_stop's shutdown message included. A client that can't take data (gone, asleep,
// buffers full) blocks a send for the full send timeout, so the first such send ends the turn, and the client gets no
// other. The web UI reconnects.
void CaptivePortal::WebSocketEndpoint::drainSends()
{
  // Cleared first: a producer that still saw it set queued its message before the first next() below
  m_drainQueued.store(false);

  for (int i = 0; i < kMaxSendsPerDrain; ++i) {
    std::optional<WsOutbox::Send> send;
    {
      ScopedLock lock__(&m_outboxMutex);
      send = m_outbox.next();
    }
    if (!send) {
      break;
    }

    // Clients only come and go on this task, so the fd still belongs to this one
    httpd_ws_frame_t frame = {};
    frame.final            = true;
    frame.type             = send->binary ? HTTPD_WS_TYPE_BINARY : HTTPD_WS_TYPE_TEXT;
    frame.payload          = const_cast<uint8_t*>(send->data->data());
    frame.len              = send->data->size();
    if (httpd_ws_send_frame_async(m_server, send->fd, &frame) != ESP_OK) {
      OS_LOGW(TAG, "WebSocket client #%u can't take data, closing", send->id);
      ScopedLock lock__(&m_outboxMutex);
      m_outbox.fail(send->id);
      break;
    }

    // httpd only counts inbound requests as activity, so a push-only WebSocket would look idle to the LRU purge.
    httpd_sess_update_lru_counter(m_server, send->fd);
  }

  requestCloses();

  bool more;
  {
    ScopedLock lock__(&m_outboxMutex);
    more = m_outbox.hasPending();
  }
  if (more) {
    scheduleDrain();
  }
}

// httpd task only
void CaptivePortal::WebSocketEndpoint::requestCloses()
{
  ScopedLock lock__(&m_outboxMutex);
  for (int fd = m_outbox.takeCloseRequest(); fd >= 0; fd = m_outbox.takeCloseRequest()) {
    if (httpd_sess_trigger_close(m_server, fd) != ESP_OK) {  // Only queues the close
      m_outbox.closeRequestFailed(fd);                       // Mailbox full: retryDrain() comes back to it
      return;
    }
  }
}

bool CaptivePortal::WebSocketEndpoint::sendMessageTXT(uint8_t socketId, std::string_view data)
{
  return socketId != WsOutbox::kNoClient && queueSend(socketId, false, {reinterpret_cast<const uint8_t*>(data.data()), data.size()});
}

bool CaptivePortal::WebSocketEndpoint::sendMessageBIN(uint8_t socketId, std::span<const uint8_t> data)
{
  return socketId != WsOutbox::kNoClient && queueSend(socketId, true, data);
}

bool CaptivePortal::WebSocketEndpoint::broadcastMessageTXT(std::string_view data)
{
  return queueSend(WsOutbox::kNoClient, false, {reinterpret_cast<const uint8_t*>(data.data()), data.size()});
}

bool CaptivePortal::WebSocketEndpoint::broadcastMessageBIN(std::span<const uint8_t> data)
{
  return queueSend(WsOutbox::kNoClient, true, data);
}

bool CaptivePortal::WebSocketEndpoint::hasClients()
{
  ScopedLock lock__(&m_outboxMutex);
  return m_outbox.hasClients();
}
