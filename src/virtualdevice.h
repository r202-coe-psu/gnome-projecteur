// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

// Virtual Device to emit custom events from Projecteur.
// The spotlight.cc grabs mouse inputs from Logitech Spotlight device.
// This module is used when the input events are supposed to be forwarded to the system.

#pragma once

#include "unique-fd.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

struct input_event;

namespace projecteur {

/// Device that can act as virtual keyboard or mouse
class VirtualDevice
{
private:
  struct Token {};
  UniqueFd m_uinpFd;
  std::string m_userName;
  std::string m_deviceName;

public:
  enum class Type {
    Mouse,
    Keyboard
  };

  /// Return a VirtualDevice shared_ptr or an empty shared_ptr if the creation fails.
  [[nodiscard]] static std::shared_ptr<VirtualDevice> create(
    Type deviceType,
    const char* name = "Projecteur_input_device",
    uint16_t virtualVendorId = 0xfeed,
    uint16_t virtualProductId = 0xc0de,
    uint16_t virtualVersionId = 1,
    const char* location = "/dev/uinput");

  VirtualDevice(Token, UniqueFd fd, std::string name, std::string sysfsName);
  ~VirtualDevice();

  VirtualDevice(const VirtualDevice&) = delete;
  VirtualDevice& operator=(const VirtualDevice&) = delete;

  void emitEvents(const struct input_event input_events[], size_t num);
  void emitEvents(const std::vector<struct input_event>& events);
};

} // namespace projecteur
