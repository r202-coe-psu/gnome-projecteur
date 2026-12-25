// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <compare>
#include <cstdint>
#include <format>
#include <string>

namespace projecteur {

/// Bus on which device is connected
enum class BusType : uint8_t { Unknown, Usb, Bluetooth };

enum class ConnectionType : uint8_t { Event, Hidraw };

enum class ConnectionMode : uint8_t { ReadOnly, WriteOnly, ReadWrite };

// -------------------------------------------------------------------------------------------------
[[nodiscard]] const char* toString(BusType bt, bool withClass = true);
[[nodiscard]] const char* toString(ConnectionType ct, bool withClass = true);
[[nodiscard]] const char* toString(ConnectionMode cm, bool withClass = true);

/// Format a USB vendor or product id as 4 lowercase hex digits, e.g. "046d".
[[nodiscard]] inline std::string formatHexId(uint16_t id)
{
  return std::format("{:04x}", id);
}

// -------------------------------------------------------------------------------------------------
struct DeviceId
{
  uint16_t vendorId = 0;
  uint16_t productId = 0;
  BusType busType = BusType::Unknown;
  /// Should be sufficient to differentiate between two devices of the same type.
  std::string phys{};

  friend auto operator<=>(const DeviceId&, const DeviceId&) = default;
  friend bool operator==(const DeviceId&, const DeviceId&) = default;

  /// Key used for per-device settings: "vvvv:pppp".
  [[nodiscard]] std::string settingsKey() const
  {
    return std::format("{}:{}", formatHexId(vendorId), formatHexId(productId));
  }
};

} // namespace projecteur
