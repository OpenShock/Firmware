#pragma once

#include "serial_console/command_handlers/CommandEntry.h"

#include <vector>

namespace OpenShock::SerialCmds::CommandHandlers {
  OpenShock::SerialCmds::CommandGroup VersionHandler();
  OpenShock::SerialCmds::CommandGroup RestartHandler();
  OpenShock::SerialCmds::CommandGroup SysInfoHandler();
  OpenShock::SerialCmds::CommandGroup EchoHandler();
  OpenShock::SerialCmds::CommandGroup ValidGpiosHandler();
  OpenShock::SerialCmds::CommandGroup RfTxPinHandler();
  OpenShock::SerialCmds::CommandGroup EStopHandler();
  OpenShock::SerialCmds::CommandGroup DomainHandler();
  OpenShock::SerialCmds::CommandGroup AuthTokenHandler();
  OpenShock::SerialCmds::CommandGroup HostnameHandler();
  OpenShock::SerialCmds::CommandGroup NetworksHandler();
  OpenShock::SerialCmds::CommandGroup WiFiHandler();
  OpenShock::SerialCmds::CommandGroup AccessPointHandler();
  OpenShock::SerialCmds::CommandGroup KeepAliveHandler();
  OpenShock::SerialCmds::CommandGroup JsonConfigHandler();
  OpenShock::SerialCmds::CommandGroup RfTransmitHandler();
  OpenShock::SerialCmds::CommandGroup RfSkewHandler();
  OpenShock::SerialCmds::CommandGroup FactoryResetHandler();
  OpenShock::SerialCmds::CommandGroup LedTestHandler();

  inline std::vector<OpenShock::SerialCmds::CommandGroup> AllCommandHandlers()
  {
    // clang-format off: one command group per line
    return {
      VersionHandler(),
      RestartHandler(),
      SysInfoHandler(),
      EchoHandler(),
      ValidGpiosHandler(),
      RfTxPinHandler(),
      EStopHandler(),
      DomainHandler(),
      AuthTokenHandler(),
      HostnameHandler(),
      NetworksHandler(),
      WiFiHandler(),
      AccessPointHandler(),
      KeepAliveHandler(),
      JsonConfigHandler(),
      RfTransmitHandler(),
      RfSkewHandler(),
      FactoryResetHandler(),
      LedTestHandler(),
    };
    // clang-format on
  }
}  // namespace OpenShock::SerialCmds::CommandHandlers
