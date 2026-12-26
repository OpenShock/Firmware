#include "serial_console/command_handlers/CommandEntry.h"

#include "serial/Serial.h"
#include "serial_console/command_handlers/common.h"

#include <esp_system.h>

using namespace OpenShock::SerialCmds;

CommandEntry::CommandEntry(std::string_view description, CommandHandler commandHandler) noexcept
  : m_description(description)
  , m_commandHandler(commandHandler)
{
}

CommandEntry::CommandEntry(std::string_view name, std::string_view description, CommandHandler commandHandler) noexcept
  : m_name(name)
  , m_description(description)
  , m_commandHandler(commandHandler)
{
}

CommandArgument& CommandEntry::addArgument(std::string_view name, std::string_view constraint, std::string_view exampleValue, std::span<const std::string_view> constraintExtensions)
{
  m_arguments.push_back({name, constraint, exampleValue, constraintExtensions});
  return m_arguments.back();
}

CommandGroup::CommandGroup(std::string_view name)
  : m_name(name)
{
}

CommandEntry& CommandGroup::addCommand(std::string_view description, CommandHandler commandHandler)
{
  m_commands.emplace_back(description, commandHandler);
  return m_commands.back();
}

CommandEntry& CommandGroup::addCommand(std::string_view name, std::string_view description, CommandHandler commandHandler)
{
  m_commands.emplace_back(name, description, commandHandler);
  return m_commands.back();
}

void OpenShock::SerialCmds::ReportSaved(bool saved)
{
  if (saved) {
    SERPR_SUCCESS("Saved config");
  } else {
    SERPR_ERROR("Failed to save config");
  }
}

void OpenShock::SerialCmds::ReportSavedAndRestart(bool saved)
{
  if (!saved) {
    SERPR_ERROR("Failed to save config");
    return;
  }
  SERPR_SUCCESS("Saved config, restarting...");
  OpenShock::Serial::Flush();  // Tools wait for the result line, and a restart drops what is still queued
  esp_restart();
}
