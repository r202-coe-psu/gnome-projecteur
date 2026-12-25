// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "device-command-helper.h"

#include "device-hidpp.h"
#include "spotlight.h"

#include <ranges>

namespace projecteur {

// -------------------------------------------------------------------------------------------------
DeviceCommandHelper::DeviceCommandHelper(Spotlight& spotlight)
  : m_spotlight(spotlight)
{}

// -------------------------------------------------------------------------------------------------
bool DeviceCommandHelper::sendVibrateCommand(uint8_t intensity, uint8_t length)
{
  bool commandSent = false;
  for (const auto& device : m_spotlight.connectedDevices()) {
    commandSent = sendVibrateCommand(device.id, intensity, length) || commandSent;
  }
  return commandSent;
}

// -------------------------------------------------------------------------------------------------
bool DeviceCommandHelper::sendVibrateCommand(const DeviceId& deviceId, uint8_t intensity,
                                             uint8_t length)
{
  const auto connection = m_spotlight.deviceConnection(deviceId);
  if (!connection || !connection->hasHidppSupport()) {
    return false;
  }

  bool commandSent = false;
  for (const auto& subConnection : connection->subDevices() | std::views::values)
  {
    if (!subConnection || !subConnection->hasFlags(DeviceFlag::Vibrate)) {
      continue;
    }

    if (const auto hidppConnection = std::dynamic_pointer_cast<SubHidppConnection>(subConnection))
    {
      hidppConnection->sendVibrateCommand(intensity, length,
                                          [](HidppConnectionInterface::MsgResult, hidpp::Message&&) {});
      commandSent = true;
    }
  }

  return commandSent;
}

} // namespace projecteur
