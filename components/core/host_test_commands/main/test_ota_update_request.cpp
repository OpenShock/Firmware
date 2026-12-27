// Update requests as they arrive on the gateway websocket: only a valid version is passed on to the update manager.
#include "unity.h"

#include "AppHooks.h"
#include "message_handlers/WebSocket.h"
#include "serialization/_fbs/GatewayToHubMessage_generated.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Handlers only pass the client along
class OpenShock::GatewayClient { };

using namespace OpenShock;
using namespace std::string_view_literals;
namespace Gateway = OpenShock::Serialization::Gateway;
namespace Types   = OpenShock::Serialization::Types;

namespace {
  // Each would change the path, the query or the request line it is formatted into, or is not SemVer
  constexpr std::string_view kInvalid[] = {
    "/../../1.0.0"sv,
    "rc/1"sv,
    "rc\\1"sv,
    ".."sv,
    "rc..1"sv,
    ".rc"sv,
    "rc."sv,
    "rc?a=b"sv,
    "rc#a"sv,
    "rc%2f1"sv,
    "rc 1"sv,
    "rc\r\n1"sv,
    "rc\0"sv,
    "rc+a"sv,
    "r\xc3\xa9"sv,
  };

  std::vector<std::string> s_requested;

  bool recordRequest(const SemVer& version)
  {
    s_requested.push_back(version.toString());
    return true;
  }

  // Sends one request and returns the versions that reached the update manager's hook
  const std::vector<std::string>& request(std::optional<std::string_view> prerelease, std::optional<std::string_view> build)
  {
    flatbuffers::FlatBufferBuilder fbb;
    auto toOffset = [&fbb](std::optional<std::string_view> text) {
      return text ? fbb.CreateString(text->data(), text->size()) : flatbuffers::Offset<flatbuffers::String>();
    };
    auto prereleaseOffset = toOffset(prerelease);
    auto buildOffset      = toOffset(build);
    auto version          = Types::CreateSemVer(fbb, 2, 1, 0, prereleaseOffset, buildOffset);
    auto payload          = Gateway::CreateOtaUpdateRequest(fbb, version);
    fbb.Finish(Gateway::CreateGatewayToHubMessage(fbb, Gateway::GatewayToHubMessagePayload::OtaUpdateRequest, payload.Union()));

    AppHooks::RegisterOtaUpdateManager(nullptr, recordRequest, nullptr);
    s_requested.clear();
    GatewayClient client;
    MessageHandlers::WebSocket::HandleGatewayBinary(client, std::span<const uint8_t>(fbb.GetBufferPointer(), fbb.GetSize()));
    return s_requested;
  }

  void expectAccepted(std::optional<std::string_view> prerelease, std::optional<std::string_view> build, const char* version)
  {
    const auto& requested = request(prerelease, build);
    TEST_ASSERT_EQUAL_MESSAGE(1, requested.size(), version);
    TEST_ASSERT_EQUAL_STRING(version, requested[0].c_str());
  }
}  // namespace

TEST_CASE("Gateway update requests for a valid version are passed on unchanged", "[core][ota_request]")
{
  expectAccepted(std::nullopt, std::nullopt, "2.1.0");
  expectAccepted("", "", "2.1.0");
  expectAccepted("rc.7", std::nullopt, "2.1.0-rc.7");
  expectAccepted(std::nullopt, "build.007", "2.1.0+build.007");
  expectAccepted("rc.7", "build.007", "2.1.0-rc.7+build.007");
}

TEST_CASE("Gateway update requests for an invalid version are dropped", "[core][ota_request]")
{
  for (std::string_view text : kInvalid) {
    TEST_ASSERT_EQUAL_MESSAGE(0, request(text, std::nullopt).size(), text.data());
    TEST_ASSERT_EQUAL_MESSAGE(0, request(std::nullopt, text).size(), text.data());
    TEST_ASSERT_EQUAL_MESSAGE(0, request("rc.7", text).size(), text.data());
  }
  TEST_ASSERT_EQUAL(0, request("01", std::nullopt).size());  // no leading zeros in a prerelease
}
