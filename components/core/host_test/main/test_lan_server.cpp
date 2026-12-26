// The LAN API server's connection handling: one unauthenticated or dead peer must never keep the only slot for long,
// and a changed key or route must end what was opened with the old one.
#include <freertos/FreeRTOS.h>

#include "unity.h"

#include "host_fakes.h"
#include "lan_client.h"
#include "LanServer.h"

#include <freertos/task.h>

#include <string>

using Pace = LanClient::Pace;

namespace {
  const std::string kKey(64, 'a');
  const std::string kOtherKey(64, 'b');

  constexpr uint32_t kAuthTimeoutMs = 4000;
  constexpr uint32_t kTeardownMs    = 1000;    // The server looks every 250 ms
  constexpr uint32_t kRelistenMs    = 10'000;  // It retries every second; far below the 60 s TIME_WAIT of the host

  constexpr char kStatus[]     = "{\"op\":\"status\"}\n";
  constexpr char kIdleStatus[] = "{\"estop\":false,\"rfReady\":true,\"gateway\":false}";
  constexpr char kInvalid[]    = "{\"error\":\"invalid request\"}";
  constexpr char kAccepted[]   = "{\"accepted\":true}";

  // A handshake record that claims 512 bytes: a server waits for all of them
  constexpr uint8_t kHello[] = {0x16, 0x03, 0x01, 0x02, 0x00, 0x01, 0x00, 0x01, 0xFC, 0x03, 0x03};

  // Puts the hub in its normal state. The worker has no stop, so all tests share the one a hub would run.
  void Reset()
  {
    Hub::SetAddress(Hub::kAddress);
    Hub::SetKey(kKey);
    Hub::SetGatewayConnected(false);
    static bool started = false;
    if (!started) OpenShock::LanServer::Start();
    started = true;
  }

  uint32_t MsSince(TickType_t start)
  {
    return pdTICKS_TO_MS(xTaskGetTickCount() - start);
  }

  void AssertServes(const char* address = Hub::kAddress, const std::string& key = kKey, uint32_t timeoutMs = kRelistenMs)
  {
    LanClient client;
    TEST_ASSERT_TRUE_MESSAGE(client.ConnectAndHandshake(address, key, timeoutMs), "a valid client could not connect");
    TEST_ASSERT_TRUE(client.Send(kStatus));
    TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());
  }
}  // namespace

TEST_CASE("A client with the key gets status, watch and control", "[lan]")
{
  Reset();
  LanClient client;
  TEST_ASSERT_TRUE(client.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
  TEST_ASSERT_TRUE(client.Send("{\"op\":\"watch\"}\n"));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());
  Hub::SetGatewayConnected(true);
  TEST_ASSERT_EQUAL_STRING("{\"estop\":false,\"rfReady\":true,\"gateway\":true}", client.ReadLine().c_str());

  int triggers = Hub::EStopTriggers();
  TEST_ASSERT_TRUE(client.Send("{\"op\":\"estop\"}\n"));
  TEST_ASSERT_EQUAL_STRING(kAccepted, client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_INT(triggers + 1, Hub::EStopTriggers());

  int commands = Hub::Commands();
  TEST_ASSERT_TRUE(client.Send("{\"op\":\"control\",\"model\":\"caixianlin\",\"id\":1,\"type\":\"vibrate\",\"intensity\":100,\"durationMs\":10000}\n"));
  TEST_ASSERT_EQUAL_STRING(kAccepted, client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_INT(commands + 1, Hub::Commands());

  const char* refused[] = {
    "{\"op\":\"control\",\"model\":\"caixianlin\",\"id\":1,\"type\":\"vibrate\",\"intensity\":101,\"durationMs\":1000}\n",
    "{\"op\":\"control\",\"model\":\"caixianlin\",\"id\":1,\"type\":\"vibrate\",\"intensity\":1,\"durationMs\":10001}\n",
    "{\"op\":\"control\",\"model\":\"petrainer998dr\",\"id\":1,\"type\":\"vibrate\",\"intensity\":1,\"durationMs\":1000}\n",
    "{\"op\":\"reboot\"}\n",
    "not json\n",
  };
  for (const char* request : refused) {
    TEST_ASSERT_TRUE(client.Send(request));
    TEST_ASSERT_EQUAL_STRING_MESSAGE(kInvalid, client.ReadLine().c_str(), request);
  }
  TEST_ASSERT_EQUAL_INT(commands + 1, Hub::Commands());

  // One byte over the longest frame
  TEST_ASSERT_TRUE(client.Send(std::string(513, 'x')));
  TEST_ASSERT_TRUE(client.WaitClosed(kTeardownMs));
}

TEST_CASE("A client with another key is refused", "[lan]")
{
  Reset();
  AssertServes();
  LanClient client;
  TEST_ASSERT_FALSE(client.ConnectAndHandshake(Hub::kAddress, kOtherKey, kRelistenMs));
  TEST_ASSERT_TRUE(client.WaitClosed(kTeardownMs));
  AssertServes();
}

TEST_CASE("TLS records split at every byte still work", "[lan]")
{
  Reset();
  LanClient client;
  TEST_ASSERT_TRUE(client.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs, Pace::ByteByByte));
  TEST_ASSERT_TRUE(client.Send(kStatus));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());
}

TEST_CASE("A dripped ClientHello can't extend the authentication deadline", "[lan]")
{
  Reset();
  AssertServes();
  LanClient drip;
  TEST_ASSERT_TRUE(drip.Connect(Hub::kAddress));
  TEST_ASSERT_TRUE(drip.SendRaw(kHello, sizeof(kHello)));

  // The valid client waits in the backlog meanwhile
  LanClient valid;
  TEST_ASSERT_TRUE(valid.Connect(Hub::kAddress));

  auto start = xTaskGetTickCount();
  while (MsSince(start) < 2 * kAuthTimeoutMs && !drip.WaitClosed(50)) {
    drip.SendRaw("", 1);
  }
  TEST_ASSERT_UINT32_WITHIN(600, kAuthTimeoutMs, MsSince(start));

  TEST_ASSERT_TRUE(valid.Handshake(kKey, kTeardownMs));
  TEST_ASSERT_TRUE(valid.Send(kStatus));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, valid.ReadLine().c_str());
}

TEST_CASE("A flood of ignored alerts can't extend the authentication deadline", "[lan]")
{
  Reset();
  AssertServes();
  LanClient flood;
  TEST_ASSERT_TRUE(flood.Connect(Hub::kAddress));
  auto start = xTaskGetTickCount();
  TEST_ASSERT_TRUE(flood.Handshake(kKey, kTeardownMs, Pace::HelloThenStall));

  // Warning alerts (user_canceled) that mbedTLS skips without returning to its caller
  std::string alerts;
  for (int i = 0; i < 1000; i++) alerts.append("\x15\x03\x03\x00\x02\x01\x5A", 7);
  while (MsSince(start) < 2 * kAuthTimeoutMs && flood.SendRaw(alerts.data(), alerts.size())) {
  }
  TEST_ASSERT_UINT32_WITHIN(600, kAuthTimeoutMs, MsSince(start));
  AssertServes();
}

TEST_CASE("A changed key ends sessions and handshakes and refuses the old key", "[lan]")
{
  Reset();
  {
    LanClient session;
    TEST_ASSERT_TRUE(session.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
    TEST_ASSERT_TRUE(session.Send(kStatus));
    TEST_ASSERT_EQUAL_STRING(kIdleStatus, session.ReadLine().c_str());
    // A partial record: the server is in the middle of a read when the key goes
    TEST_ASSERT_TRUE(session.SendRaw("\x17\x03\x03\x01\x00\x00", 6));
    vTaskDelay(pdMS_TO_TICKS(100));
    Hub::SetKey(kOtherKey);
    TEST_ASSERT_TRUE(session.WaitClosed(kTeardownMs));
  }
  AssertServes(Hub::kAddress, kOtherKey);
  LanClient old;
  TEST_ASSERT_FALSE(old.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));

  LanClient pending;
  TEST_ASSERT_TRUE(pending.Connect(Hub::kAddress));
  TEST_ASSERT_TRUE(pending.SendRaw(kHello, sizeof(kHello)));
  vTaskDelay(pdMS_TO_TICKS(300));
  Hub::SetKey("");
  TEST_ASSERT_TRUE(pending.WaitClosed(kTeardownMs));
  vTaskDelay(pdMS_TO_TICKS(kTeardownMs));
  LanClient disabled;
  TEST_ASSERT_FALSE(disabled.Connect(Hub::kAddress));
}

TEST_CASE("A request that arrives after its key was revoked is not carried out", "[lan]")
{
  Reset();
  LanClient client;
  TEST_ASSERT_TRUE(client.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
  TEST_ASSERT_TRUE(client.Send(kStatus));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());
  int triggers = Hub::EStopTriggers();
  // Both arrive in one TLS record, and carrying out the first one revokes the key
  Hub::RevokeKeyOnNextEStop();
  TEST_ASSERT_TRUE(client.Send("{\"op\":\"estop\"}\n{\"op\":\"estop\"}\n"));
  TEST_ASSERT_TRUE(client.WaitClosed(kTeardownMs));
  TEST_ASSERT_EQUAL_INT(triggers + 1, Hub::EStopTriggers());
}

TEST_CASE("A route change ends sessions and handshakes and moves the listener", "[lan]")
{
  Reset();
  {
    LanClient session;
    TEST_ASSERT_TRUE(session.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
    TEST_ASSERT_TRUE(session.Send(kStatus));
    TEST_ASSERT_EQUAL_STRING(kIdleStatus, session.ReadLine().c_str());
    Hub::SetAddress(Hub::kOtherAddress);
    TEST_ASSERT_TRUE(session.WaitClosed(kTeardownMs));
  }
  AssertServes(Hub::kOtherAddress);
  LanClient old;
  TEST_ASSERT_FALSE(old.Connect(Hub::kAddress));

  LanClient pending;
  TEST_ASSERT_TRUE(pending.Connect(Hub::kOtherAddress));
  TEST_ASSERT_TRUE(pending.SendRaw(kHello, sizeof(kHello)));
  vTaskDelay(pdMS_TO_TICKS(300));
  Hub::SetAddress(nullptr);
  TEST_ASSERT_TRUE(pending.WaitClosed(kTeardownMs));
}

TEST_CASE("The listener comes back at once on the same address after closing a session", "[lan]")
{
  Reset();
  {
    LanClient client;
    TEST_ASSERT_TRUE(client.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
    TEST_ASSERT_TRUE(client.Send("\n"));  // Refused, so the server closes first and holds the TIME_WAIT
    TEST_ASSERT_TRUE(client.WaitClosed(kTeardownMs));
  }
  Hub::SetAddress(nullptr);
  vTaskDelay(pdMS_TO_TICKS(500));
  LanClient down;
  TEST_ASSERT_FALSE(down.Connect(Hub::kAddress));
  Hub::SetAddress(Hub::kAddress);
  AssertServes();
}
