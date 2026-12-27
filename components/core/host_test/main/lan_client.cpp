#include <freertos/FreeRTOS.h>

#include "lan_client.h"

#include "util/HexUtils.h"

#include <freertos/task.h>
#include <lwip/sockets.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>

#include <cerrno>
#include <cstring>
#include <fcntl.h>

struct LanClient::Tls {
  Tls()
  {
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
  }
  ~Tls()
  {
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
  }

  static int send(void* ctx, const unsigned char* buf, size_t len)
  {
    auto& self = *static_cast<Tls*>(ctx);
    if (self.pace == Pace::HelloThenStall && self.sends++ > 0) {
      self.stalled = true;
      return MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    if (self.pace == Pace::ByteByByte) {
      vTaskDelay(pdMS_TO_TICKS(2));
      len = 1;
    }
    return mbedtls_net_send(&self.net, buf, len);
  }

  static int recv(void* ctx, unsigned char* buf, size_t len) { return mbedtls_net_recv(&static_cast<Tls*>(ctx)->net, buf, len); }

  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_net_context net {};
  Pace pace    = Pace::Normal;
  int sends    = 0;
  bool stalled = false;
};

namespace {
  bool expired(TickType_t start, uint32_t timeoutMs)
  {
    return xTaskGetTickCount() - start >= pdMS_TO_TICKS(timeoutMs);
  }
  bool wouldBlock(int ret)
  {
    return ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE;
  }
  bool transient()
  {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
  }
}  // namespace

LanClient::LanClient() = default;
LanClient::~LanClient()
{
  if (m_fd >= 0) close(m_fd);
}

bool LanClient::Connect(const char* address, uint32_t timeoutMs)
{
  sockaddr_in addr {};
  addr.sin_family      = AF_INET;
  addr.sin_port        = htons(8843);
  addr.sin_addr.s_addr = inet_addr(address);
  auto start           = xTaskGetTickCount();
  for (;;) {
    m_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (m_smallBuffers) {
      int receiveBuffer = 4096;
      int segment       = 536;
      setsockopt(m_fd, SOL_SOCKET, SO_RCVBUF, &receiveBuffer, sizeof(receiveBuffer));
      setsockopt(m_fd, IPPROTO_TCP, TCP_MAXSEG, &segment, sizeof(segment));
    }
    // Connecting over loopback either completes or is refused right away
    int ret;
    do {
      ret = connect(m_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    } while (ret != 0 && (errno == EINTR || errno == EALREADY));  // Interrupted by the FreeRTOS tick signal, still connecting
    if (ret == 0 || errno == EISCONN) break;
    close(m_fd);
    m_fd = -1;
    if (expired(start, timeoutMs)) return false;
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  int noDelay = 1;
  setsockopt(m_fd, IPPROTO_TCP, TCP_NODELAY, &noDelay, sizeof(noDelay));
  return fcntl(m_fd, F_SETFL, O_NONBLOCK) == 0;
}

bool LanClient::Handshake(const std::string& key, uint32_t timeoutMs, Pace pace, std::string_view identity)
{
  uint8_t psk[32];
  if (OpenShock::HexUtils::TryParseHex(key, psk) != sizeof(psk)) return false;

  m_tls         = std::make_unique<Tls>();
  m_tls->net.fd = m_fd;
  m_tls->pace   = pace;
  if (mbedtls_ssl_config_defaults(&m_tls->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) return false;
  mbedtls_ssl_conf_authmode(&m_tls->conf, MBEDTLS_SSL_VERIFY_NONE);
  mbedtls_ssl_conf_min_tls_version(&m_tls->conf, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_max_tls_version(&m_tls->conf, MBEDTLS_SSL_VERSION_TLS1_2);
  if (mbedtls_ssl_conf_psk(&m_tls->conf, psk, sizeof(psk), reinterpret_cast<const unsigned char*>(identity.data()), identity.size()) != 0) return false;
  if (mbedtls_ssl_setup(&m_tls->ssl, &m_tls->conf) != 0) return false;
  mbedtls_ssl_set_bio(&m_tls->ssl, m_tls.get(), Tls::send, Tls::recv, nullptr);
  return Resume(timeoutMs);
}

bool LanClient::Resume(uint32_t timeoutMs)
{
  auto start = xTaskGetTickCount();
  for (;;) {
    int ret = mbedtls_ssl_handshake(&m_tls->ssl);
    if (ret == 0) return true;
    if (!wouldBlock(ret) || expired(start, timeoutMs)) return false;
    if (m_tls->stalled) return true;
    vTaskDelay(1);
  }
}

bool LanClient::ConnectAndHandshake(const char* address, const std::string& key, uint32_t timeoutMs, Pace pace)
{
  return Connect(address, timeoutMs) && Handshake(key, timeoutMs, pace);
}

bool LanClient::Send(std::string_view text)
{
  auto start = xTaskGetTickCount();
  while (!text.empty()) {
    int ret = mbedtls_ssl_write(&m_tls->ssl, reinterpret_cast<const unsigned char*>(text.data()), text.size());
    if (ret > 0) {
      text.remove_prefix(ret);
    } else if (!wouldBlock(ret) || expired(start, 5000)) {
      return false;
    }
  }
  return true;
}

std::string LanClient::ReadLine(uint32_t timeoutMs)
{
  std::string line;
  auto start = xTaskGetTickCount();
  while (!expired(start, timeoutMs)) {
    unsigned char c;
    int ret = mbedtls_ssl_read(&m_tls->ssl, &c, 1);
    if (ret == 1) {
      if (c == '\n') return line;
      line += static_cast<char>(c);
    } else if (wouldBlock(ret)) {
      vTaskDelay(1);
    } else {
      break;
    }
  }
  return {};
}

bool LanClient::SendRaw(const void* data, std::size_t size)
{
  auto start = xTaskGetTickCount();
  auto* next = static_cast<const char*>(data);
  while (size > 0) {
    auto n = send(m_fd, next, size, MSG_NOSIGNAL);
    if (n > 0) {
      next += n;
      size -= n;
    } else if (!transient() || expired(start, 5000)) {
      return false;
    }
  }
  return true;
}

bool LanClient::WaitClosed(uint32_t timeoutMs)
{
  auto start = xTaskGetTickCount();
  while (!expired(start, timeoutMs)) {
    char buf[256];
    auto n = recv(m_fd, buf, sizeof(buf), 0);
    if (n == 0 || (n < 0 && !transient())) return true;
    if (n < 0) vTaskDelay(1);
  }
  return false;
}
