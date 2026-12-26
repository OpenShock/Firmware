#pragma once

// A LAN API client whose pacing the tests control. Every call gives up after its timeout instead of blocking.
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

class LanClient {
public:
  enum class Pace {
    Normal,
    ByteByByte,      // Every TLS record in one-byte segments
    HelloThenStall,  // Sends the ClientHello and swallows the rest of the handshake
  };

  LanClient();
  ~LanClient();

  bool Connect(const char* address, uint32_t timeoutMs = 0);  // Retries until the timeout
  bool Handshake(const std::string& key, uint32_t timeoutMs, Pace pace = Pace::Normal);
  bool ConnectAndHandshake(const char* address, const std::string& key, uint32_t timeoutMs, Pace pace = Pace::Normal);

  // Over TLS
  bool Send(std::string_view text);
  std::string ReadLine(uint32_t timeoutMs = 2000);  // Empty on timeout or close

  // On the bare TCP connection
  bool SendRaw(const void* data, std::size_t size);  // False once the server has closed the connection
  bool WaitClosed(uint32_t timeoutMs);               // Discards what still arrives

private:
  struct Tls;
  int m_fd = -1;
  std::unique_ptr<Tls> m_tls;
};
