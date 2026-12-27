// The entry point every directed update goes through, whoever asks for it.
#include "unity.h"

#include "OtaUpdateManager.h"

#include <string_view>

using namespace OpenShock;
using namespace std::string_view_literals;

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
}  // namespace

TEST_CASE("An update request to a valid version is queued", "[ota][request]")
{
  TEST_ASSERT_TRUE(OtaUpdateManager::TryStartFirmwareUpdate(SemVer(2, 1, 0)));
  TEST_ASSERT_TRUE(OtaUpdateManager::TryStartFirmwareUpdate(SemVer(2, 1, 0, "rc.7", "")));
  TEST_ASSERT_TRUE(OtaUpdateManager::TryStartFirmwareUpdate(SemVer(2, 1, 0, "", "build.007")));
  TEST_ASSERT_TRUE(OtaUpdateManager::TryStartFirmwareUpdate(SemVer(2, 1, 0, "rc.7", "build.007")));
}

TEST_CASE("An update request to an invalid version is refused", "[ota][request]")
{
  for (std::string_view text : kInvalid) {
    TEST_ASSERT_FALSE_MESSAGE(OtaUpdateManager::TryStartFirmwareUpdate(SemVer(2, 1, 0, text, "")), text.data());
    TEST_ASSERT_FALSE_MESSAGE(OtaUpdateManager::TryStartFirmwareUpdate(SemVer(2, 1, 0, "", text)), text.data());
    TEST_ASSERT_FALSE_MESSAGE(OtaUpdateManager::TryStartFirmwareUpdate(SemVer(2, 1, 0, "rc.7", text)), text.data());
  }
  TEST_ASSERT_FALSE(OtaUpdateManager::TryStartFirmwareUpdate(SemVer(2, 1, 0, "01", "")));  // no leading zeros in a prerelease
}
