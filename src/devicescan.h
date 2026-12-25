// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "device-defs.h"

#include <cstdint>
#include <string>
#include <vector>

namespace projecteur {

// -------------------------------------------------------------------------------------------------
struct SupportedDevice
{
  uint16_t vendorId = 0;
  uint16_t productId = 0;
  bool isBluetooth = false;
  std::string name = {};
};

/// Defined in the generated extra-devices.cc (see devices.conf).
[[nodiscard]] bool isExtraDeviceSupported(uint16_t vendorId, uint16_t productId);
[[nodiscard]] std::string getExtraDeviceName(uint16_t vendorId, uint16_t productId);

// -------------------------------------------------------------------------------------------------
namespace DeviceScan {

  struct SubDevice { // Structure for device scan results
    enum class Type : uint8_t { Unknown, Event, Hidraw };
    std::string deviceFile;
    std::string phys;
    Type type = Type::Unknown;
    bool hasRelativeEvents = false;
    bool deviceReadable = false;
    bool deviceWritable = false;
  };

  struct Device { // Structure for device scan results
    [[nodiscard]] const std::string& getName() const { return userName.empty() ? name : userName; }
    std::string name;
    std::string userName;
    DeviceId id;
    std::vector<SubDevice> subDevices;
  };

  struct ScanResult {
    std::vector<Device> devices;
    uint16_t numDevicesReadable = 0;
    uint16_t numDevicesWritable = 0;
    std::vector<std::string> errorMessages;
  };

  /// Scan for supported devices and check if they are accessible
  [[nodiscard]] ScanResult getDevices(const std::vector<SupportedDevice>& additionalDevices = {});

} // namespace DeviceScan
} // namespace projecteur
