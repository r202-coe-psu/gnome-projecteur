// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <cstdint>

namespace projecteur {

class Spotlight;
struct DeviceId;

/// Class that offers easy access to device commands with a given Spotlight instance.
class DeviceCommandHelper
{
public:
  explicit DeviceCommandHelper(Spotlight& spotlight);

  /// Send a vibrate command to all connected devices that support it.
  bool sendVibrateCommand(uint8_t intensity, uint8_t length);
  bool sendVibrateCommand(const DeviceId& deviceId, uint8_t intensity, uint8_t length);

private:
  Spotlight& m_spotlight;
};

} // namespace projecteur
