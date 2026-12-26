#include "captiveportal/WsOutbox.h"

#include <algorithm>
#include <bit>

using namespace OpenShock::CaptivePortal;

WsOutbox::WsOutbox(uint8_t clients, std::size_t maxMessages)
  : m_clients(std::min(clients, kMaxCapacity))
  , m_messages()
  , m_maxMessages(maxMessages)
{
}

uint8_t WsOutbox::open(int fd)
{
  for (std::size_t i = 0; i < m_clients.size(); ++i) {
    if (m_clients[i].state == State::Free) {
      m_clients[i] = {.state = State::Open, .fd = fd};
      return static_cast<uint8_t>(i);
    }
  }
  return kNoClient;
}

uint8_t WsOutbox::close(int fd)
{
  for (std::size_t i = 0; i < m_clients.size(); ++i) {
    if (m_clients[i].state != State::Free && m_clients[i].fd == fd) {
      m_clients[i] = {};
      dropTarget(static_cast<uint8_t>(i));
      return static_cast<uint8_t>(i);
    }
  }
  return kNoClient;
}

uint8_t WsOutbox::idForFd(int fd) const
{
  for (std::size_t i = 0; i < m_clients.size(); ++i) {
    if (m_clients[i].state == State::Open && m_clients[i].fd == fd) {
      return static_cast<uint8_t>(i);
    }
  }
  return kNoClient;
}

bool WsOutbox::isFull() const
{
  return std::none_of(m_clients.begin(), m_clients.end(), [](const Client& client) { return client.state == State::Free; });
}

bool WsOutbox::hasClients() const
{
  return std::any_of(m_clients.begin(), m_clients.end(), [](const Client& client) { return client.state == State::Open; });
}

bool WsOutbox::queue(uint8_t id, bool binary, std::span<const uint8_t> data)
{
  if (id >= m_clients.size() || m_clients[id].state != State::Open) {
    return false;
  }
  return push(1u << id, binary, data);
}

bool WsOutbox::broadcast(bool binary, std::span<const uint8_t> data)
{
  uint32_t targets = 0;
  for (std::size_t i = 0; i < m_clients.size(); ++i) {
    if (m_clients[i].state == State::Open) {
      targets |= 1u << i;
    }
  }
  return targets == 0 || push(targets, binary, data);
}

bool WsOutbox::push(uint32_t targets, bool binary, std::span<const uint8_t> data)
{
  if (m_messages.size() >= m_maxMessages) {
    return false;
  }
  m_messages.push_back({.targets = targets, .binary = binary, .data = std::make_shared<const std::vector<uint8_t>>(data.begin(), data.end())});
  return true;
}

std::optional<WsOutbox::Send> WsOutbox::next()
{
  if (m_messages.empty()) {
    return std::nullopt;
  }

  Message& message = m_messages.front();  // Never without targets, those are dropped
  const auto id    = static_cast<uint8_t>(std::countr_zero(message.targets));
  Send send {.id = id, .fd = m_clients[id].fd, .binary = message.binary, .data = message.data};

  message.targets &= ~(1u << id);
  if (message.targets == 0) {
    m_messages.pop_front();
  }
  return send;
}

void WsOutbox::fail(uint8_t id)
{
  if (id < m_clients.size() && m_clients[id].state == State::Open) {
    m_clients[id].state = State::Failed;
    dropTarget(id);
  }
}

void WsOutbox::dropTarget(uint8_t id)
{
  std::erase_if(m_messages, [id](Message& message) {
    message.targets &= ~(1u << id);
    return message.targets == 0;
  });
}

int WsOutbox::takeCloseRequest()
{
  for (Client& client : m_clients) {
    if (client.state == State::Failed) {
      client.state = State::Closing;
      return client.fd;
    }
  }
  return -1;
}

void WsOutbox::closeRequestFailed(int fd)
{
  for (Client& client : m_clients) {
    if (client.state == State::Closing && client.fd == fd) {
      client.state = State::Failed;
    }
  }
}

bool WsOutbox::hasCloseRequests() const
{
  return std::any_of(m_clients.begin(), m_clients.end(), [](const Client& client) { return client.state == State::Failed; });
}
