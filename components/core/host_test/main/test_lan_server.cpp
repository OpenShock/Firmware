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
    Hub::SetWiFiAddress(nullptr);
    Hub::SetKey(kKey);
    Hub::SetEStopped(false);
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

TEST_CASE("Malformed requests are refused and never carried out", "[lan]")
{
  Reset();
  LanClient client;
  TEST_ASSERT_TRUE(client.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
  int triggers = Hub::EStopTriggers();
  int commands = Hub::Commands();

  const char* refused[] = {
    // Not a JSON object with a string "op"
    R"("estop")",
    R"(estop)",
    R"(["op","estop"])",
    R"([{"op":"estop"}])",
    R"({})",
    R"({"op":null})",
    R"({"op":1})",
    R"({"op":["estop"]})",
    R"({"op":{"op":"estop"}})",
    R"({"Op":"estop"})",
    R"({"op":"ESTOP"})",
    R"({"op":"estop "})",
    R"({"op":"a much longer operation than any there is"})",
    // Not JSON at all, though the words are there
    R"({"op":"estop")",
    R"({"op":"estop"]})",
    R"({"op":"estop"}})",
    R"({op:"estop"})",
    R"({'op':'estop'})",
    R"({"op":estop})",
    R"({"op","estop"})",
    R"({"op" "estop"})",
    R"({"op":"estop",})",
    R"({,"op":"estop"})",
    R"({"op"::"estop"})",
    R"({"op":"estop""x":1})",
    R"({"op":"estop" "x":1})",
    R"({"op":"estop","x"})",
    R"({"op":"estop","x":})",
    R"({"op":"estop"}{"op":"estop"})",
    R"({"op":"estop"} x)",
    R"({"op":"\u00zzestop"})",
    R"({"op","control","model","caixianlin","id",1,"type","vibrate","intensity",1,"durationMs",1000})",
    // Control with a missing field or one of the wrong type or range
    R"({"op":"control"})",
    R"({"op":"control","id":1,"type":"vibrate","intensity":1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","type":"vibrate","intensity":1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"intensity":1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":1})",
    R"({"op":"control","model":"unknown","id":1,"type":"vibrate","intensity":1,"durationMs":1000})",
    R"({"op":"control","model":0,"id":1,"type":"vibrate","intensity":1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"explode","intensity":1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":-1,"type":"vibrate","intensity":1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":65536,"type":"vibrate","intensity":1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":"1","type":"vibrate","intensity":1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":-1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":256,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":1.5,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":1e1,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":true,"durationMs":1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":1,"durationMs":-1000})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":1,"durationMs":0})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":1,"durationMs":66536})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"vibrate","intensity":1,"durationMs":18446744073709552616})",
    R"({"op":"control","model":"caixianlin","id":1,"type":"stop","intensity":101})",
  };
  std::string wrong;
  for (const char* request : refused) {
    TEST_ASSERT_TRUE(client.Send(std::string(request) + '\n'));
    std::string answer = client.ReadLine();
    if (answer != kInvalid) wrong.append("\n").append(request).append(" -> ").append(answer);
  }
  TEST_ASSERT_EQUAL_STRING("", wrong.c_str());
  TEST_ASSERT_EQUAL_INT(triggers, Hub::EStopTriggers());
  TEST_ASSERT_EQUAL_INT(commands, Hub::Commands());

  // A stop needs no duration, and the connection survived all of that
  TEST_ASSERT_TRUE(client.Send("{\"op\":\"control\",\"model\":\"caixianlin\",\"id\":65535,\"type\":\"stop\",\"intensity\":0}\r\n"));
  TEST_ASSERT_EQUAL_STRING(kAccepted, client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_INT(commands + 1, Hub::Commands());
}

TEST_CASE("Requests are split by line, however the TLS records split them", "[lan]")
{
  Reset();
  LanClient client;
  TEST_ASSERT_TRUE(client.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));

  // Several in one record, ending in the start of the next
  int triggers = Hub::EStopTriggers();
  TEST_ASSERT_TRUE(client.Send("{\"op\":\"status\"}\n{\"op\":\"estop\"}\nnot json\n{\"op\":"));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_STRING(kAccepted, client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_STRING(kInvalid, client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_INT(triggers + 1, Hub::EStopTriggers());
  // The rest of it, a record for every byte
  for (char c : std::string("\"status\"}\n")) TEST_ASSERT_TRUE(client.Send({&c, 1}));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());

  // The longest frame there may be, twice, so that a leftover of the first would show
  std::string longest(kStatus);
  longest.insert(1, 512 - (longest.size() - 1), ' ');
  TEST_ASSERT_TRUE(client.Send(longest + longest));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());

  // A NUL ends the session, also in front of a valid request
  TEST_ASSERT_TRUE(client.Send(std::string_view("\0{\"op\":\"estop\"}\n", 16)));
  TEST_ASSERT_TRUE(client.WaitClosed(kTeardownMs));
  TEST_ASSERT_EQUAL_INT(triggers + 1, Hub::EStopTriggers());
}

TEST_CASE("The key alone is not enough without the identity, and nothing is served in plain text", "[lan]")
{
  Reset();
  int triggers = Hub::EStopTriggers();
  for (const char* identity : {"openshoc", "openshock2", "OPENSHOCK"}) {
    LanClient client;
    TEST_ASSERT_TRUE(client.Connect(Hub::kAddress, kRelistenMs));
    TEST_ASSERT_FALSE_MESSAGE(client.Handshake(kKey, kTeardownMs, Pace::Normal, identity), identity);
    TEST_ASSERT_TRUE(client.WaitClosed(kTeardownMs));
  }

  LanClient plain;
  TEST_ASSERT_TRUE(plain.Connect(Hub::kAddress, kRelistenMs));
  TEST_ASSERT_TRUE(plain.SendRaw("{\"op\":\"estop\"}\n", 15));
  TEST_ASSERT_TRUE(plain.WaitClosed(kTeardownMs));
  TEST_ASSERT_EQUAL_INT(triggers, Hub::EStopTriggers());
  AssertServes();
}

TEST_CASE("A second client waits for the session to end and is then served", "[lan]")
{
  Reset();
  LanClient second;
  int triggers = Hub::EStopTriggers();
  {
    LanClient first;
    TEST_ASSERT_TRUE(first.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
    TEST_ASSERT_TRUE(second.Connect(Hub::kAddress));
    TEST_ASSERT_FALSE(second.Handshake(kKey, 700));  // Queued, and its ClientHello with it

    // It neither ends nor disturbs the session under way
    TEST_ASSERT_TRUE(first.Send("{\"op\":\"estop\"}\n"));
    TEST_ASSERT_EQUAL_STRING(kAccepted, first.ReadLine().c_str());
    TEST_ASSERT_EQUAL_INT(triggers + 1, Hub::EStopTriggers());
  }
  TEST_ASSERT_TRUE(second.Resume(kTeardownMs));
  TEST_ASSERT_TRUE(second.Send(kStatus));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, second.ReadLine().c_str());
}

TEST_CASE("Clients that connect and leave at once don't take the server down", "[lan]")
{
  Reset();
  AssertServes();
  for (int i = 0; i < 20; i++) {
    LanClient client;
    client.Connect(Hub::kAddress);
  }
  AssertServes();
}

TEST_CASE("A client that doesn't read its answers loses its session", "[lan]")
{
  Reset();
  LanClient deaf;
  deaf.UseSmallBuffers();
  TEST_ASSERT_TRUE(deaf.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
  std::string requests;
  for (int i = 0; i < 4000; i++) requests += kStatus;
  TEST_ASSERT_TRUE(deaf.Send(requests));

  LanClient valid;
  TEST_ASSERT_TRUE(valid.Connect(Hub::kAddress));
  TEST_ASSERT_TRUE(valid.Handshake(kKey, 15'000));  // Filling the buffers takes the server a while
  TEST_ASSERT_TRUE(valid.Send(kStatus));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, valid.ReadLine().c_str());
}

TEST_CASE("Commands are answered as refused while the E-stop is active", "[lan]")
{
  Reset();
  LanClient client;
  TEST_ASSERT_TRUE(client.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
  TEST_ASSERT_TRUE(client.Send("{\"op\":\"watch\"}\n"));
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());
  Hub::SetEStopped(true);
  TEST_ASSERT_EQUAL_STRING("{\"estop\":true,\"rfReady\":true,\"gateway\":false}", client.ReadLine().c_str());

  int commands = Hub::Commands();
  TEST_ASSERT_TRUE(client.Send("{\"op\":\"control\",\"model\":\"caixianlin\",\"id\":1,\"type\":\"vibrate\",\"intensity\":1,\"durationMs\":1000}\n"));
  TEST_ASSERT_EQUAL_STRING("{\"accepted\":false}", client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_INT(commands, Hub::Commands());
}

TEST_CASE("A state that only the answer to watch showed is taken back when it ends", "[lan]")
{
  Reset();
  LanClient client;
  TEST_ASSERT_TRUE(client.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
  Hub::PulseGatewayOnNextEStop();
  TEST_ASSERT_TRUE(client.Send("{\"op\":\"estop\"}\n{\"op\":\"watch\"}\n"));
  TEST_ASSERT_EQUAL_STRING(kAccepted, client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_STRING("{\"estop\":false,\"rfReady\":true,\"gateway\":true}", client.ReadLine().c_str());
  TEST_ASSERT_EQUAL_STRING(kIdleStatus, client.ReadLine().c_str());
}

TEST_CASE("The API follows the preferred interface through cable loss and DHCP failure", "[lan]")
{
  Reset();
  Hub::SetWiFiAddress(Hub::kWiFiAddress);
  {
    LanClient wired;
    TEST_ASSERT_TRUE(wired.ConnectAndHandshake(Hub::kAddress, kKey, kRelistenMs));
    LanClient standby;
    TEST_ASSERT_FALSE(standby.Connect(Hub::kWiFiAddress));

    // What happens to the standby interface is no reason to end the session
    Hub::SetWiFiAddress(nullptr);
    vTaskDelay(pdMS_TO_TICKS(kTeardownMs));
    Hub::SetWiFiAddress(Hub::kWiFiAddress);
    vTaskDelay(pdMS_TO_TICKS(kTeardownMs));
    TEST_ASSERT_TRUE(wired.Send(kStatus));
    TEST_ASSERT_EQUAL_STRING(kIdleStatus, wired.ReadLine().c_str());

    Hub::SetAddress(nullptr);
    TEST_ASSERT_TRUE(wired.WaitClosed(kTeardownMs));
  }
  AssertServes(Hub::kWiFiAddress);

  // The cable is back, but nothing hands out addresses there: WiFi keeps its session
  {
    LanClient wireless;
    TEST_ASSERT_TRUE(wireless.ConnectAndHandshake(Hub::kWiFiAddress, kKey, kRelistenMs));
    Hub::SetAddress(Hub::kNoLease);
    vTaskDelay(pdMS_TO_TICKS(kTeardownMs));
    TEST_ASSERT_TRUE(wireless.Send(kStatus));
    TEST_ASSERT_EQUAL_STRING(kIdleStatus, wireless.ReadLine().c_str());

    Hub::SetAddress(Hub::kAddress);
    TEST_ASSERT_TRUE(wireless.WaitClosed(kTeardownMs));
  }
  AssertServes();

  // The lease runs out with the link still up
  Hub::SetAddress(Hub::kNoLease);
  AssertServes(Hub::kWiFiAddress);

  Hub::SetWiFiAddress(nullptr);
  vTaskDelay(pdMS_TO_TICKS(kTeardownMs));
  LanClient none;
  TEST_ASSERT_FALSE(none.Connect(Hub::kWiFiAddress));
}
