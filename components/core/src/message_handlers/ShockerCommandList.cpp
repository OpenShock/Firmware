#include "message_handlers/ShockerCommandList.h"

const char* const TAG = "ShockerCommandHandler";

#include "CommandHandler.h"
#include "enums/ShockerModelType.h"
#include "estop/EStopManager.h"
#include "Logging.h"

#include <cstdint>
#include <optional>

using FbsModelType   = OpenShock::Serialization::Types::ShockerModelType;
using FbsCommandType = OpenShock::Serialization::Types::ShockerCommandType;

// No default in these switches: -Wswitch flags new schema enumerators. The values come from the network and may be
// out of range, so they fall through to std::nullopt.
static std::optional<OpenShock::ShockerModelType> toShockerModelType(FbsModelType fbsModel)
{
  switch (fbsModel) {
    case FbsModelType::CaiXianlin:
      return OpenShock::ShockerModelType::CaiXianlin;
    case FbsModelType::Petrainer:
      return OpenShock::ShockerModelType::Petrainer;
    case FbsModelType::Petrainer998DR:
      return OpenShock::ShockerModelType::Petrainer998DR;
    case FbsModelType::WellturnT330:
      return OpenShock::ShockerModelType::WellturnT330;
  }

  return std::nullopt;
}

static std::optional<OpenShock::ShockerCommandType> toShockerCommandType(FbsCommandType fbsCommandType)
{
  switch (fbsCommandType) {
    case FbsCommandType::Stop:
      return OpenShock::ShockerCommandType::Stop;
    case FbsCommandType::Shock:
      return OpenShock::ShockerCommandType::Shock;
    case FbsCommandType::Vibrate:
      return OpenShock::ShockerCommandType::Vibrate;
    case FbsCommandType::Sound:
      return OpenShock::ShockerCommandType::Sound;
  }

  return std::nullopt;
}

void OpenShock::MessageHandlers::HandleShockerCommandList(const OpenShock::Serialization::Common::ShockerCommandList* cmdList)
{
  // Dispatch can block on a full RF queue. A trip, even one that clears
  // while waiting, cancels the rest of this message on both sockets.
  const auto estopCount = EStopManager::ActivationCount();
  if (EStopManager::IsEStopped()) {
    return;
  }
  auto commands = cmdList->commands();
  if (commands == nullptr) {
    OS_LOGE(TAG, "Received invalid command list");
    return;
  }

  // Checked before anything runs, so a list is refused whole instead of partly executed. A longer list can overflow the RF
  // queue, and once that is full every further command blocks this task. The size counts offsets, which a small message
  // can point at the same command many times over, so the message size limit alone allows about a thousand.
  if (commands->size() > CONFIG_OPENSHOCK_RF_QUEUE_SIZE) {
    OS_LOGE(TAG, "Rejected command list (%u commands, max %d)", static_cast<unsigned>(commands->size()), CONFIG_OPENSHOCK_RF_QUEUE_SIZE);
    return;
  }

  OS_LOGV(TAG, "Received command list (%u commands)", static_cast<unsigned>(commands->size()));

  for (auto command : *commands) {
    uint16_t id                   = command->id();
    uint8_t intensity             = command->intensity();
    uint16_t durationMs           = command->duration();
    FbsModelType fbsModel         = command->model();
    FbsCommandType fbsCommandType = command->type();

    auto model = toShockerModelType(fbsModel);
    if (!model) {
      OS_LOGE(TAG, "Unsupported shocker model: %s", OpenShock::Serialization::Types::EnumNameShockerModelType(fbsModel));
      continue;
    }

    auto commandType = toShockerCommandType(fbsCommandType);
    if (!commandType) {
      OS_LOGE(TAG, "Unsupported command type: %s", OpenShock::Serialization::Types::EnumNameShockerCommandType(fbsCommandType));
      continue;
    }

    if (estopCount != EStopManager::ActivationCount() || EStopManager::IsEStopped()) {
      return;
    }
    if (!CommandHandler::HandleCommand(*model, id, *commandType, intensity, durationMs, estopCount)) {
      OS_LOGE(TAG, "Command failed/rejected!");
    }
  }
}
