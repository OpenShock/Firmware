#include "TableAttempts.h"

const char* const TAG = "TableAttempts";

#include "config/Nvs.h"
#include "Logging.h"

#include <string>

using namespace OpenShock;
namespace Nvs = OpenShock::Config::Nvs;

namespace {
  constexpr const char* kPartition   = "nvs";  // the shared one, on both tables
  constexpr const char* kNamespace   = "migration";
  constexpr const char* kFirmwareKey = "fw";

  const char* keyOf(Migration::TableAttempts::Step step)
  {
    return step == Migration::TableAttempts::Step::Config ? "cfg_tries" : "www_tries";
  }
}  // namespace

std::optional<uint8_t> Migration::TableAttempts::Made(Step step, std::string_view firmware)
{
  auto handle = Nvs::Handle::OpenForLoad(kPartition, kNamespace);
  std::string recordedBy;
  uint8_t made = 0;
  if (!handle || !Nvs::Load(*handle, kFirmwareKey, recordedBy, "") || !Nvs::Load(*handle, keyOf(step), made, 0)) {
    return std::nullopt;
  }
  return recordedBy == firmware ? made : 0;
}

bool Migration::TableAttempts::Record(Step step, uint8_t made, std::string_view firmware)
{
  auto handle = Nvs::Handle::Open(kPartition, kNamespace, true);
  if (!handle) {
    return false;
  }
  std::string recordedBy;
  if (!Nvs::Load(*handle, kFirmwareKey, recordedBy, "")) {
    return false;
  }
  if (recordedBy != firmware && !(handle->EraseAll() && handle->SetStr(kFirmwareKey, firmware))) {
    return false;
  }
  return handle->SetU8(keyOf(step), made) && handle->Commit();
}

void Migration::TableAttempts::Clear()
{
  auto handle = Nvs::Handle::OpenForLoad(kPartition, kNamespace);
  if (handle && !handle->Exists()) {
    return;
  }
  if (!Nvs::EraseNamespace(kPartition, kNamespace)) {
    OS_LOGW(TAG, "Failed to clear the migration's attempt counts");
  }
}
