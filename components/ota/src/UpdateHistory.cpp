#include "UpdateHistory.h"

#include "config/Nvs.h"

using namespace OpenShock;
namespace Nvs = OpenShock::Config::Nvs;

namespace {
  constexpr const char* kPartition = "nvs";
  constexpr const char* kNamespace = "ota_history";
  constexpr const char* kTargetKey = "target";
  constexpr const char* kFailedKey = "failed";

  std::optional<std::string> read(const char* key)
  {
    auto handle = Nvs::Handle::OpenForLoad(kPartition, kNamespace);
    std::string value;
    if (!handle || !Nvs::Load(*handle, key, value, "")) {
      return std::nullopt;
    }
    return value;
  }

  bool write(const char* key, std::string_view value)
  {
    if (read(key) == value) {
      return true;
    }
    auto handle = Nvs::Handle::Open(kPartition, kNamespace, true);
    return handle && (value.empty() ? handle->Erase(key) : handle->SetStr(key, value)) && handle->Commit();
  }
}  // namespace

std::optional<std::string> UpdateHistory::Target()
{
  return read(kTargetKey);
}
bool UpdateHistory::SetTarget(std::string_view version)
{
  return write(kTargetKey, version);
}

std::string UpdateHistory::Failed()
{
  return read(kFailedKey).value_or("");
}
bool UpdateHistory::SetFailed(std::string_view version)
{
  return write(kFailedKey, version);
}
