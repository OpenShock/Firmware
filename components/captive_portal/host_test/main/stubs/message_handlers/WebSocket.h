#pragma once

#include "fake_httpd.h"

#include <cstdint>
#include <span>

namespace OpenShock::MessageHandlers::WebSocket {
  inline void HandleLocalBinary(uint8_t socketId, std::span<const uint8_t>)
  {
    FakeHttpd::Received.push_back(socketId);
  }
}  // namespace OpenShock::MessageHandlers::WebSocket
