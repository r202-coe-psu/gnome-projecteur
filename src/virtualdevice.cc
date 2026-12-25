// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "virtualdevice.h"

#include "log.h"

#include <cstdio>
#include <filesystem>

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

// KEY_MACRO1 is only defined in newer linux versions
#ifndef KEY_MACRO1
#define KEY_MACRO1 0x290
#endif

namespace projecteur {
namespace {
  using log::Category;
} // namespace

// -------------------------------------------------------------------------------------------------
VirtualDevice::VirtualDevice(Token /* token */, UniqueFd fd, std::string name, std::string sysfsName)
  : m_uinpFd(std::move(fd))
  , m_userName(std::move(name))
  , m_deviceName(std::move(sysfsName))
{}

// -------------------------------------------------------------------------------------------------
VirtualDevice::~VirtualDevice()
{
  if (m_uinpFd)
  {
    ioctl(m_uinpFd.get(), UI_DEV_DESTROY);
    m_uinpFd.reset();
    log::debug(Category::VirtualDevice, "uinput Device Closed ({}; {})", m_userName, m_deviceName);
  }
}

// -------------------------------------------------------------------------------------------------
// Setup a uinput device that can send mouse or keyboard events.
std::shared_ptr<VirtualDevice> VirtualDevice::create(Type deviceType,
                                                     const char* name,
                                                     uint16_t virtualVendorId,
                                                     uint16_t virtualProductId,
                                                     uint16_t virtualVersionId,
                                                     const char* location)
{
  if (std::error_code ec; !std::filesystem::exists(location, ec)) {
    log::warning(Category::VirtualDevice, "File not found: {}", location);
    log::warning(Category::VirtualDevice, "Please check if uinput kernel module is loaded");
    return {};
  }

  UniqueFd fd(::open(location, O_WRONLY | O_NDELAY | O_CLOEXEC));
  if (!fd) {
    log::warning(Category::VirtualDevice, "Unable to open: {}", location);
    log::warning(Category::VirtualDevice, "Please check if current user has write access");
    return {};
  }

  struct uinput_user_dev uinp {};
  std::snprintf(uinp.name, sizeof(uinp.name), "%s", name);
  uinp.id.bustype = BUS_USB;
  uinp.id.vendor = virtualVendorId;
  uinp.id.product = virtualProductId;
  uinp.id.version = virtualVersionId;

  // Setup the uinput device
  // (see all in Linux's input-event-codes.h)
  ioctl(fd.get(), UI_SET_EVBIT, EV_SYN);
  ioctl(fd.get(), UI_SET_EVBIT, EV_KEY);
  ioctl(fd.get(), UI_SET_EVBIT, EV_REL);

  // Set all relative event code bits on virtual device
  for (int i = 0; i < REL_CNT; ++i) {
    ioctl(fd.get(), UI_SET_RELBIT, i);
  }

  // Thank's to Matthias Blümel / https://github.com/Blaimi
  // for the detailed investigation on the uinput issue on newer
  // Linux distributions.
  // See https://github.com/jahnf/Projecteur/issues/175#issuecomment-1432112896

  if (deviceType == Type::Mouse) {
    // Set key code bits for a virtual mouse
    for (int i = BTN_MISC; i < KEY_OK; ++i) {
      ioctl(fd.get(), UI_SET_KEYBIT, i);
    }
  } else if (deviceType == Type::Keyboard) {
    // Set key code bits for a virtual keyboard
    for (int i = 1; i < BTN_MISC; ++i) {
      ioctl(fd.get(), UI_SET_KEYBIT, i);
    }
    for (int i = KEY_OK; i < KEY_MACRO1; ++i) {
      ioctl(fd.get(), UI_SET_KEYBIT, i);
    }
    // will set key bits from i = KEY_MACRO1 to i < KEY_CNT also work?
  }

  // Create input device into input sub-system
  const auto bytesWritten = ::write(fd.get(), &uinp, sizeof(uinp));
  if (bytesWritten != static_cast<ssize_t>(sizeof(uinp)) || ioctl(fd.get(), UI_DEV_CREATE) != 0)
  {
    log::warning(Category::VirtualDevice, "Unable to create Virtual (UINPUT) device.");
    return {};
  }

  // Log the device name
  char sysfsDeviceName[16]{};
  ioctl(fd.get(), UI_GET_SYSNAME(sizeof(sysfsDeviceName)), sysfsDeviceName);
  log::info(Category::VirtualDevice, "Created uinput device: {}; /sys/devices/virtual/input/{}",
            name, sysfsDeviceName);

  return std::make_shared<VirtualDevice>(Token{}, std::move(fd), name, sysfsDeviceName);
}

// -------------------------------------------------------------------------------------------------
void VirtualDevice::emitEvents(const struct input_event input_events[], size_t num)
{
  if (num == 0) { return; }

  const auto sz = static_cast<ssize_t>(sizeof(input_event) * num);
  if (::write(m_uinpFd.get(), input_events, static_cast<size_t>(sz)) != sz) {
    log::error(Category::VirtualDevice, "Error while writing to virtual device.");
  }
}

// -------------------------------------------------------------------------------------------------
void VirtualDevice::emitEvents(const std::vector<struct input_event>& events)
{
  emitEvents(events.data(), events.size());
}

} // namespace projecteur
