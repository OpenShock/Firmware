#include "serial_console/command_handlers/common.h"

#include "CommandHandler.h"
#include "Convert.h"
#include "RfSkew.h"

static void handleRfSkewCommand(std::string_view arg, bool isAutomated)
{
  if (arg.empty()) {
    SERPR_RESPONSE("RfSkewUs|%d", OpenShock::CommandHandler::GetRfSkewUs());
    return;
  }

  auto skew = OpenShock::Convert::ToInt32(arg);
  if (!skew || !OpenShock::IsValidRfSkewUs(*skew)) {
    SERPR_ERROR("Expected an integer from -100 to 100 us");
    return;
  }

  if (!OpenShock::CommandHandler::SetRfSkewUs(*skew)) {
    SERPR_ERROR("Failed to save RF skew");
    return;
  }
  SERPR_SUCCESS("Saved RF skew %d us for new sequences", static_cast<int>(*skew));
}

OpenShock::SerialCmds::CommandGroup OpenShock::SerialCmds::CommandHandlers::RfSkewHandler()
{
  auto group = OpenShock::SerialCmds::CommandGroup("rfskew");
  group.addCommand("Get RF pulse skew in microseconds", handleRfSkewCommand);
  auto& set = group.addCommand("Save the pulse adjustment for all RF protocols", handleRfSkewCommand);
  set.addArgument("us", "integer from -100 to 100, 0 resets to default", "50");
  return group;
}
