// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "devicescan.h"

#include "i18n.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <string_view>
#include <system_error>

#include <linux/input.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace projecteur {
namespace {
  // -----------------------------------------------------------------------------------------------
  // List of supported devices
  const std::array<SupportedDevice, 4> supportedDefaultDevices{{
    {0x46d, 0xc53e, false, "Logitech Spotlight (USB)"},
    {0x46d, 0xb503, true, "Logitech Spotlight (Bluetooth)"},
    {0x46d, 0xc548, false, "Logitech Spotlight 2 (USB-C receiver)"},
    {0x46d, 0xb506, true, "Logitech Spotlight 2 (Bluetooth)"},
  }};

  // -----------------------------------------------------------------------------------------------
  auto matches(uint16_t vendorId, uint16_t productId)
  {
    return [vendorId, productId](const SupportedDevice& d) {
      return vendorId == d.vendorId && productId == d.productId;
    };
  }

  // -----------------------------------------------------------------------------------------------
  bool isDeviceSupported(uint16_t vendorId, uint16_t productId)
  {
    return std::ranges::any_of(supportedDefaultDevices, matches(vendorId, productId))
           || isExtraDeviceSupported(vendorId, productId);
  }

  // -----------------------------------------------------------------------------------------------
  bool isAdditionallySupported(uint16_t vendorId, uint16_t productId,
                               const std::vector<SupportedDevice>& devices)
  {
    return std::ranges::any_of(devices, matches(vendorId, productId));
  }

  // -----------------------------------------------------------------------------------------------
  // Return the defined device name for vendor/productId if defined in
  // any of the supported device lists (default, extra, additional)
  std::string getUserDeviceName(uint16_t vendorId, uint16_t productId,
                                const std::vector<SupportedDevice>& additionalDevices)
  {
    if (const auto it = std::ranges::find_if(supportedDefaultDevices, matches(vendorId, productId));
        it != supportedDefaultDevices.cend() && !it->name.empty()) {
      return it->name;
    }

    if (auto extraName = getExtraDeviceName(vendorId, productId); !extraName.empty()) {
      return extraName;
    }

    if (const auto it = std::ranges::find_if(additionalDevices, matches(vendorId, productId));
        it != additionalDevices.cend() && !it->name.empty()) {
      return it->name;
    }
    return {};
  }

  // -----------------------------------------------------------------------------------------------
  std::string_view trimmed(std::string_view s)
  {
    constexpr std::string_view ws = " \t\r\n";
    const auto first = s.find_first_not_of(ws);
    if (first == std::string_view::npos) { return {}; }
    const auto last = s.find_last_not_of(ws);
    return s.substr(first, last - first + 1);
  }

  // -----------------------------------------------------------------------------------------------
  std::string readFile(const fs::path& filename)
  {
    std::ifstream f(filename, std::ios::binary);
    if (!f) { return {}; }
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
  }

  // -----------------------------------------------------------------------------------------------
  template <typename T>
  T parseHex(std::string_view s)
  {
    s = trimmed(s);
    T value{};
    std::from_chars(s.data(), s.data() + s.size(), value, 16);
    return value;
  }

  // -----------------------------------------------------------------------------------------------
  uint64_t readULongLongFromDeviceFile(const fs::path& filename)
  {
    // e.g. capabilities/ev: a hexadecimal bitmask
    return parseHex<uint64_t>(readFile(filename));
  }

  // -----------------------------------------------------------------------------------------------
  std::string readStringFromDeviceFile(const fs::path& filename)
  {
    return std::string(trimmed(readFile(filename)));
  }

  // -----------------------------------------------------------------------------------------------
  /// Calls `f(property, value)` for every `PROPERTY=value` line of a uevent file.
  template <typename F>
  void forEachProperty(const fs::path& filename, F&& f)
  {
    const auto contents = readFile(filename);
    for (const auto lineRange : contents | std::views::split('\n')) {
      const std::string_view line(lineRange.begin(), lineRange.end());
      const auto eq = line.find('=');
      if (eq == std::string_view::npos || eq == 0) { continue; }
      f(line.substr(0, eq), line.substr(eq + 1));
    }
  }

  // -----------------------------------------------------------------------------------------------
  std::string readPropertyFromDeviceFile(const fs::path& filename, std::string_view property)
  {
    std::string result;
    forEachProperty(filename, [&](std::string_view key, std::string_view value) {
      if (result.empty() && key == property) { result = value; }
    });
    return result;
  }

  // -----------------------------------------------------------------------------------------------
  DeviceScan::Device deviceFromUEventFile(const fs::path& filename)
  {
    DeviceScan::Device spotlightDevice;
    forEachProperty(filename, [&spotlightDevice](std::string_view key, std::string_view value) {
      if (key == "HID_ID") {
        // Format: BUS:VENDOR:PRODUCT, e.g. 0003:0000046D:0000C53E
        std::array<std::string_view, 3> ids{};
        size_t i = 0;
        for (const auto part : value | std::views::split(':')) {
          if (i == ids.size()) { break; }
          ids[i++] = std::string_view(part.begin(), part.end());
        }
        switch (parseHex<uint16_t>(ids[0])) {
        case BUS_USB: spotlightDevice.id.busType = BusType::Usb; break;
        case BUS_BLUETOOTH: spotlightDevice.id.busType = BusType::Bluetooth; break;
        default: spotlightDevice.id.busType = BusType::Unknown;
        }
        // Values are 32 bit in the uevent file, ids are 16 bit.
        spotlightDevice.id.vendorId = static_cast<uint16_t>(parseHex<uint32_t>(ids[1]));
        spotlightDevice.id.productId = static_cast<uint16_t>(parseHex<uint32_t>(ids[2]));
      }
      else if (key == "HID_NAME") {
        spotlightDevice.name = value;
      }
      else if (key == "HID_PHYS") {
        spotlightDevice.id.phys = value.substr(0, value.find('/'));
      }
    });
    return spotlightDevice;
  }

  // -----------------------------------------------------------------------------------------------
  /// Sorted list of sub directories (or symlinks to directories) of `dir`.
  std::vector<fs::path> subDirectories(const fs::path& dir)
  {
    std::vector<fs::path> result;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
      if (std::error_code typeEc; entry.is_directory(typeEc)) { result.push_back(entry.path()); }
    }
    std::ranges::sort(result);
    return result;
  }

  bool isReadable(const std::string& path) { return ::access(path.c_str(), R_OK) == 0; }
  bool isWritable(const std::string& path) { return ::access(path.c_str(), W_OK) == 0; }
} // end anonymous namespace

namespace DeviceScan {
  // -----------------------------------------------------------------------------------------------
  ScanResult getDevices(const std::vector<SupportedDevice>& additionalDevices)
  {
    const fs::path hidDevicePath = "/sys/bus/hid/devices";

    ScanResult result;
    std::error_code ec;

    if (!fs::exists(hidDevicePath, ec)) {
      result.errorMessages.push_back(
        i18n("HID device path '{}' does not exist.", hidDevicePath.string()));
      return result;
    }

    if (::access(hidDevicePath.c_str(), X_OK) != 0) {
      result.errorMessages.push_back(
        i18n("HID device path '{}': Cannot list files.", hidDevicePath.string()));
      return result;
    }

    for (const auto& hidDir : subDirectories(hidDevicePath))
    {
      const auto uEventFile = hidDir / "uevent";
      if (!fs::exists(uEventFile, ec)) { continue; }

      // Get basic information from uevent file
      Device newDevice = deviceFromUEventFile(uEventFile);
      const auto& deviceId = newDevice.id;
      // Skip unsupported devices
      if (deviceId.vendorId == 0 || deviceId.productId == 0) { continue; }
      if (!isDeviceSupported(deviceId.vendorId, deviceId.productId)
          && !isAdditionallySupported(deviceId.vendorId, deviceId.productId, additionalDevices)) {
        continue;
      }

      // Check if device is already in list (and we have another sub-device for it)
      auto findIt = std::ranges::find_if(result.devices, [&newDevice](const Device& existing) {
        return existing.id == newDevice.id;
      });

      Device& rootDevice = [&]() -> Device& {
        if (findIt == result.devices.end()) {
          newDevice.userName = getUserDeviceName(newDevice.id.vendorId, newDevice.id.productId,
                                                 additionalDevices);
          return result.devices.emplace_back(std::move(newDevice));
        }
        return *findIt;
      }();

      int eventSubDeviceCount = 0;

      // Iterate over 'input' sub-directory, check for input-hid device nodes
      for (const auto& inputDir : subDirectories(hidDir / "input"))
      {
        SubDevice subDevice;
        for (const auto& eventDir : subDirectories(inputDir))
        {
          if (!eventDir.filename().string().starts_with("event")) { continue; }
          subDevice.type = SubDevice::Type::Event;
          subDevice.deviceFile = readPropertyFromDeviceFile(eventDir / "uevent", "DEVNAME");
          if (!subDevice.deviceFile.empty()) {
            subDevice.deviceFile = (fs::path("/dev") / subDevice.deviceFile).string();
            break;
          }
        }

        if (subDevice.deviceFile.empty()) { continue; }
        subDevice.phys = readStringFromDeviceFile(inputDir / "phys");
        ++eventSubDeviceCount;

        // Check if device supports relative events
        const auto supportedEvents = readULongLongFromDeviceFile(inputDir / "capabilities/ev");
        const bool hasRelativeEvents = (supportedEvents & (1ull << EV_REL)) != 0;

        // Check if device supports relative x and y event types
        const auto supportedRelEv = readULongLongFromDeviceFile(inputDir / "capabilities/rel");
        const bool hasRelXEvents = (supportedRelEv & (1ull << REL_X)) != 0;
        const bool hasRelYEvents = (supportedRelEv & (1ull << REL_Y)) != 0;

        subDevice.hasRelativeEvents = hasRelativeEvents && hasRelXEvents && hasRelYEvents;
        subDevice.deviceReadable = isReadable(subDevice.deviceFile);
        subDevice.deviceWritable = isWritable(subDevice.deviceFile);

        rootDevice.subDevices.emplace_back(std::move(subDevice));
      }

      // Spotlight (Bluetooth) have hidraw interface in the same folder. However
      // for other connection, it has separate folder for hidraw device and input device.
      if (rootDevice.id.busType != BusType::Bluetooth && eventSubDeviceCount > 0) { continue; }

      // Iterate over 'hidraw' sub-directory, check for hidraw device node
      for (const auto& hidrawDir : subDirectories(hidDir / "hidraw"))
      {
        if (!hidrawDir.filename().string().starts_with("hidraw")) { continue; }
        SubDevice subDevice;
        subDevice.deviceFile = readPropertyFromDeviceFile(hidrawDir / "uevent", "DEVNAME");
        if (subDevice.deviceFile.empty()) { continue; }

        subDevice.type = SubDevice::Type::Hidraw;
        subDevice.deviceFile = (fs::path("/dev") / subDevice.deviceFile).string();
        subDevice.deviceReadable = isReadable(subDevice.deviceFile);
        subDevice.deviceWritable = isWritable(subDevice.deviceFile);
        rootDevice.subDevices.emplace_back(std::move(subDevice));
      }
    }

    for (const auto& dev : result.devices)
    {
      const bool allReadable = std::ranges::all_of(dev.subDevices, &SubDevice::deviceReadable);
      const bool allWriteable = std::ranges::all_of(dev.subDevices, &SubDevice::deviceWritable);
      result.numDevicesReadable += allReadable ? 1 : 0;
      result.numDevicesWritable += allWriteable ? 1 : 0;
    }

    return result;
  }
} // end namespace DeviceScan
} // namespace projecteur
