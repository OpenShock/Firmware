#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace OpenShock::CaptivePortal {
  /// @brief The websocket client table and the messages waiting to be sent to those clients. Knows nothing of httpd,
  ///        so it can be tested. Not thread-safe.
  ///
  /// Each message carries the clients it still has to go to. A client that closes or fails a send is taken out of all
  /// of them, so nothing is sent twice into a dead socket, and never to a new connection that got the same fd.
  class WsOutbox {
  public:
    static constexpr uint8_t kNoClient    = 0xFF;
    static constexpr uint8_t kMaxCapacity = 32;

    struct Send {
      uint8_t id;
      int fd;
      bool binary;
      std::shared_ptr<const std::vector<uint8_t>> data;
    };

    /// @param clients At most kMaxCapacity
    WsOutbox(uint8_t clients, std::size_t maxMessages);

    /// @brief Adds a client. Returns its id, or kNoClient if the table is full.
    uint8_t open(int fd);
    /// @brief Removes a client. Returns the id it had, or kNoClient.
    uint8_t close(int fd);
    /// @brief The client on `fd`, or kNoClient if there is none or it has failed.
    [[nodiscard]] uint8_t idForFd(int fd) const;
    [[nodiscard]] bool isFull() const;
    /// @brief Whether there are clients that can still be reached; one that failed only waits to be closed.
    [[nodiscard]] bool hasClients() const;

    /// @brief Queues a message for one client. False if it is dropped: no such client, or the queue is full.
    bool queue(uint8_t id, bool binary, std::span<const uint8_t> data);
    /// @brief Queues a message for every client connected now. False if it is dropped because the queue is full.
    bool broadcast(bool binary, std::span<const uint8_t> data);

    [[nodiscard]] bool hasPending() const { return !m_messages.empty(); }
    /// @brief Takes the next send, in the order queued. Report a failed one with fail().
    std::optional<Send> next();
    /// @brief The client can't take data: drops everything still meant for it. It then waits to be closed.
    void fail(uint8_t id);

    /// @brief The fd of a failed client whose close still has to be requested, or -1. Counts as requested from now on.
    int takeCloseRequest();
    /// @brief The request could not be made: takeCloseRequest() gives it out again.
    void closeRequestFailed(int fd);
    [[nodiscard]] bool hasCloseRequests() const;

  private:
    enum class State : uint8_t {
      Free,
      Open,
      Failed,   // to be closed
      Closing,  // close requested
    };
    struct Client {
      State state = State::Free;
      int fd      = -1;
    };
    struct Message {
      uint32_t targets;  // bit per client id
      bool binary;
      std::shared_ptr<const std::vector<uint8_t>> data;
    };

    bool push(uint32_t targets, bool binary, std::span<const uint8_t> data);
    void dropTarget(uint8_t id);

    std::vector<Client> m_clients;
    std::deque<Message> m_messages;
    std::size_t m_maxMessages;
  };
}  // namespace OpenShock::CaptivePortal
