// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "device.h"

#include "deviceinput.h"
#include "log.h"

#include <cerrno>
#include <cstring>
#include <ranges>

#include <fcntl.h>
#include <glibmm/main.h>
#include <linux/hidraw.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace projecteur {
namespace {
  using log::Category;
  const auto hexId = formatHexId;

  std::string toHex(std::span<const uint8_t> bytes)
  {
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const auto b : bytes) { std::format_to(std::back_inserter(result), "{:02x}", b); }
    return result;
  }

  /// Set O_NONBLOCK, returns true if the descriptor is non blocking afterwards.
  bool setNonBlocking(int fd)
  {
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return (::fcntl(fd, F_GETFL, 0) & O_NONBLOCK) == O_NONBLOCK;
  }
} // end anonymous namespace

// -------------------------------------------------------------------------------------------------
const char* toString(BusType bt, bool withClass)
{
  switch (bt) {
    ENUM_CASE_STRINGIFY3(BusType, Unknown, withClass);
    ENUM_CASE_STRINGIFY3(BusType, Usb, withClass);
    ENUM_CASE_STRINGIFY3(BusType, Bluetooth, withClass);
  }
  return withClass ? "BusType::(unknown)" : "(unknown)";
}

// -------------------------------------------------------------------------------------------------
const char* toString(ConnectionType ct, bool withClass)
{
  switch (ct) {
    ENUM_CASE_STRINGIFY3(ConnectionType, Event, withClass);
    ENUM_CASE_STRINGIFY3(ConnectionType, Hidraw, withClass);
  }
  return withClass ? "ConnectionType::(unknown)" : "(unknown)";
}

// -------------------------------------------------------------------------------------------------
const char* toString(ConnectionMode cm, bool withClass)
{
  switch (cm) {
    ENUM_CASE_STRINGIFY3(ConnectionMode, ReadOnly, withClass);
    ENUM_CASE_STRINGIFY3(ConnectionMode, WriteOnly, withClass);
    ENUM_CASE_STRINGIFY3(ConnectionMode, ReadWrite, withClass);
  }
  return withClass ? "ConnectionMode::(unknown)" : "(unknown)";
}

// -------------------------------------------------------------------------------------------------
DeviceConnection::DeviceConnection(const DeviceId& id, std::string name,
                                   std::shared_ptr<VirtualDevice> vmouse,
                                   std::shared_ptr<VirtualDevice> vkeyboard)
  : m_deviceId(id)
  , m_deviceName(std::move(name))
  , m_inputMapper(std::make_shared<InputMapper>(std::move(vmouse), std::move(vkeyboard)))
{
}

// -------------------------------------------------------------------------------------------------
DeviceConnection::~DeviceConnection()
{
  // Close all device nodes (and release grabbed devices) deterministically.
  for (const auto& sdc : m_subDeviceConnections | std::views::values) {
    if (sdc) { sdc->disconnect(); }
  }
}

// -------------------------------------------------------------------------------------------------
bool DeviceConnection::hasSubDevice(const std::string& path) const
{
  const auto it = m_subDeviceConnections.find(path);
  return it != m_subDeviceConnections.end() && it->second && it->second->isConnected();
}

// -------------------------------------------------------------------------------------------------
void DeviceConnection::addSubDevice(std::shared_ptr<SubDeviceConnection> sdc)
{
  if (!sdc) { return; }

  const auto path = sdc->path();
  m_flagsConnections[path] = sdc->flagsChanged.connect([this, path](DeviceFlags) {
    subDeviceFlagsChanged.emit(m_deviceId, path);
  });

  m_subDeviceConnections[path] = std::move(sdc);
  subDeviceConnected.emit(m_deviceId, path);
}

// -------------------------------------------------------------------------------------------------
bool DeviceConnection::removeSubDevice(const std::string& path)
{
  const auto it = m_subDeviceConnections.find(path);
  if (it == m_subDeviceConnections.end()) { return false; }

  if (it->second) { it->second->disconnect(); } // Important: releases fd and main loop watch
  m_flagsConnections.erase(path);
  log::debug(Category::Device, "Disconnected sub-device: {} ({}:{}) {}", m_deviceName,
             hexId(m_deviceId.vendorId), hexId(m_deviceId.productId), path);
  subDeviceDisconnected.emit(m_deviceId, path);
  m_subDeviceConnections.erase(it);
  return true;
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<SubDeviceConnection> DeviceConnection::subDevice(const std::string& devicePath) const
{
  const auto it = m_subDeviceConnections.find(devicePath);
  return (it == m_subDeviceConnections.cend()) ? nullptr : it->second;
}

// -------------------------------------------------------------------------------------------------
bool DeviceConnection::hasHidppSupport() const {
  // HID++ only for Logitech devices
  return m_deviceId.vendorId == 0x046d;
}

// -------------------------------------------------------------------------------------------------
SubDeviceConnectionDetails::SubDeviceConnectionDetails(const DeviceId& dId,
                                                       const DeviceScan::SubDevice& sd,
                                                       ConnectionType type, ConnectionMode mode)
  : deviceId(dId), type(type), mode(mode), devicePath(sd.deviceFile)
{}

// -------------------------------------------------------------------------------------------------
SubDeviceConnection::SubDeviceConnection(const DeviceId& dId, const DeviceScan::SubDevice& sd,
                                         ConnectionType type, ConnectionMode mode)
  : m_details(dId, sd, type, mode) {}

// -------------------------------------------------------------------------------------------------
SubDeviceConnection::~SubDeviceConnection()
{
  m_readWatch.disconnect();
}

// -------------------------------------------------------------------------------------------------
DeviceFlags SubDeviceConnection::setFlags(DeviceFlags f, bool set)
{
  const auto previousFlags = flags();
  if (set) {
    m_details.deviceFlags |= f;
  } else {
    m_details.deviceFlags &= ~f;
  }

  if (m_details.deviceFlags != previousFlags) {
    flagsChanged.emit(m_details.deviceFlags);
  }
  return m_details.deviceFlags;
}

// -------------------------------------------------------------------------------------------------
bool SubDeviceConnection::isConnected() const {
  return false;
}

// -------------------------------------------------------------------------------------------------
void SubDeviceConnection::disconnect()
{
  m_readWatch.disconnect();
  if (m_fd) {
    log::debug(Category::Device, "Closing file descriptor for '{}'", path());
    m_fd.reset();
  }
}

// -------------------------------------------------------------------------------------------------
void SubDeviceConnection::watchReadable(std::function<void(int fd)> onReadable)
{
  m_readWatch.disconnect();
  if (!m_fd || !onReadable) { return; }

  const int fd = m_fd.get();
  m_readWatch = Glib::signal_io().connect(
    [fd, onReadable = std::move(onReadable)](Glib::IOCondition) {
      // Errors (e.g. ENODEV after unplugging) are detected by the handler's read(). The handler
      // may disconnect() this watch; the slot stays valid until the dispatch returns.
      onReadable(fd);
      return true;
    },
    fd, Glib::IOCondition::IO_IN | Glib::IOCondition::IO_PRI | Glib::IOCondition::IO_ERR
          | Glib::IOCondition::IO_HUP);
}

// -------------------------------------------------------------------------------------------------
const std::shared_ptr<InputMapper>& SubDeviceConnection::inputMapper() const {
  return m_inputMapper;
}

// -------------------------------------------------------------------------------------------------
SubEventConnection::SubEventConnection(Token /* token */,
                                       const DeviceId& dId, const DeviceScan::SubDevice& sd)
  : SubDeviceConnection(dId, sd, ConnectionType::Event, ConnectionMode::ReadOnly) {}

// -------------------------------------------------------------------------------------------------
SubEventConnection::~SubEventConnection()
{
  SubEventConnection::disconnect();
}

// -------------------------------------------------------------------------------------------------
bool SubEventConnection::isConnected() const {
  return m_fd.valid();
}

// -------------------------------------------------------------------------------------------------
void SubEventConnection::disconnect()
{
  if (m_fd && m_details.grabbed) {
    ioctl(m_fd.get(), EVIOCGRAB, 0);
  }
  SubDeviceConnection::disconnect();
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<SubEventConnection> SubEventConnection::create(const DeviceScan::SubDevice& sd,
                                                               const DeviceConnection& dc)
{
  UniqueFd evfd(::open(sd.deviceFile.c_str(), O_RDONLY | O_CLOEXEC, 0));

  if (!evfd) {
    log::warning(Category::Device, "Cannot open event device '{}' for read.", sd.deviceFile);
    return {};
  }

  struct input_id id{};
  ioctl(evfd.get(), EVIOCGID, &id); // get the event sub-device id

  // Check against given device id
  if (id.vendor != dc.deviceId().vendorId || id.product != dc.deviceId().productId)
  {
    log::debug(Category::Device, "Device id mismatch: {} ({}:{})", sd.deviceFile, hexId(id.vendor),
               hexId(id.product));
    return {};
  }

  unsigned long bitmask = 0;
  if (ioctl(evfd.get(), EVIOCGBIT(0, sizeof(bitmask)), &bitmask) < 0)
  {
    log::warning(Category::Device, "Cannot get device properties: {} ({}:{})", sd.deviceFile,
                 hexId(id.vendor), hexId(id.product));
    return {};
  }

  auto connection = std::make_shared<SubEventConnection>(Token{}, dc.deviceId(), sd);
  auto& details = connection->m_details;

  if (bitmask & (1ul << EV_SYN)) { details.deviceFlags |= DeviceFlag::SynEvents; }
  if (bitmask & (1ul << EV_REP)) { details.deviceFlags |= DeviceFlag::RepEvents; }
  if (bitmask & (1ul << EV_KEY)) { details.deviceFlags |= DeviceFlag::KeyEvents; }
  if (bitmask & (1ul << EV_REL))
  {
    unsigned long relEvents = 0;
    ioctl(evfd.get(), EVIOCGBIT(EV_REL, sizeof(relEvents)), &relEvents);
    const bool hasRelXEvents = (relEvents & (1ul << REL_X)) != 0;
    const bool hasRelYEvents = (relEvents & (1ul << REL_Y)) != 0;
    if (hasRelXEvents && hasRelYEvents) {
      details.deviceFlags |= DeviceFlag::RelativeEvents;
    }
  }

  details.grabbed = [&dc, &evfd, &sd]()
  {
    // Grab device inputs if a virtual device exists.
    if (dc.inputMapper()->hasVirtualDevice())
    {
      const int res = ioctl(evfd.get(), EVIOCGRAB, 1);
      if (res == 0) { return true; }

      // Grab not successful
      log::error(Category::Device, "Error grabbing device: {} (return value: {})", sd.deviceFile,
                 res);
      ioctl(evfd.get(), EVIOCGRAB, 0);
    }
    return false;
  }();

  if (setNonBlocking(evfd.get())) {
    details.deviceFlags |= DeviceFlag::NonBlocking;
  }

  connection->m_fd = std::move(evfd);
  connection->m_inputMapper = dc.inputMapper();
  return connection;
}

// -------------------------------------------------------------------------------------------------
SubHidrawConnection::SubHidrawConnection(Token /* token */,
                                         const DeviceId& dId, const DeviceScan::SubDevice& sd)
  : SubDeviceConnection(dId, sd, ConnectionType::Hidraw, ConnectionMode::ReadWrite) {}

// -------------------------------------------------------------------------------------------------
SubHidrawConnection::~SubHidrawConnection() = default;

// -------------------------------------------------------------------------------------------------
bool SubHidrawConnection::isConnected() const {
  return m_fd.valid() && isWatching();
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<SubHidrawConnection> SubHidrawConnection::create(const DeviceScan::SubDevice& sd,
                                                                 const DeviceConnection& dc)
{
  auto devfd = openHidrawSubDevice(sd, dc.deviceId());
  if (!devfd) { return {}; }

  auto connection = std::make_shared<SubHidrawConnection>(Token{}, dc.deviceId(), sd);
  auto* const conn = connection.get();
  connection->setupFileDescriptor(std::move(devfd),
                                  [conn](int fd) { conn->onHidrawDataAvailable(fd); });
  return connection;
}

// -------------------------------------------------------------------------------------------------
UniqueFd SubHidrawConnection::openHidrawSubDevice(const DeviceScan::SubDevice& sd,
                                                  const DeviceId& devId)
{
  UniqueFd devfd(::open(sd.deviceFile.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC, 0));

  if (!devfd) {
    log::warning(Category::Device, "Cannot open hidraw device '{}' for read/write.", sd.deviceFile);
    return {};
  }

  { // Get Report Descriptor Size and Descriptor -- currently unused, but if it fails
    // we don't use the device
    int descriptorSize = 0;
    if (ioctl(devfd.get(), HIDIOCGRDESCSIZE, &descriptorSize) < 0)
    {
      log::warning(Category::Device,
                   "Cannot retrieve report descriptor size of hidraw device '{}'.", sd.deviceFile);
      return {};
    }

    struct hidraw_report_descriptor reportDescriptor {};
    reportDescriptor.size = static_cast<__u32>(descriptorSize);
    if (ioctl(devfd.get(), HIDIOCGRDESC, &reportDescriptor) < 0)
    {
      log::warning(Category::Device, "Cannot retrieve report descriptor of hidraw device '{}'.",
                   sd.deviceFile);
      return {};
    }
  }

  struct hidraw_devinfo devinfo {};
  // get the hidraw sub-device id info
  if (ioctl(devfd.get(), HIDIOCGRAWINFO, &devinfo) < 0)
  {
    log::warning(Category::Device, "Cannot get info from hidraw device '{}'.", sd.deviceFile);
    return {};
  }

  // Check against given device id
  if (static_cast<uint16_t>(devinfo.vendor) != devId.vendorId
      || static_cast<uint16_t>(devinfo.product) != devId.productId)
  {
    log::debug(Category::Device, "Device id mismatch: {} ({}:{})", sd.deviceFile,
               hexId(static_cast<uint16_t>(devinfo.vendor)),
               hexId(static_cast<uint16_t>(devinfo.product)));
    return {};
  }

  return devfd;
}

// -------------------------------------------------------------------------------------------------
ssize_t SubHidrawConnection::sendData(std::span<const uint8_t> msg)
{
  return sendData(msg.data(), msg.size());
}

// -------------------------------------------------------------------------------------------------
ssize_t SubHidrawConnection::sendData(const void* msg, size_t msgLen)
{
  constexpr ssize_t errorResult = -1;

  if (mode() != ConnectionMode::ReadWrite || !m_fd) { return errorResult; }
  const auto res = ::write(m_fd.get(), msg, msgLen);

  if (res >= 0 && static_cast<size_t>(res) == msgLen) {
    log::debug(Category::Hid, "{} bytes written to {} ({})", res, path(),
               toHex({static_cast<const uint8_t*>(msg), msgLen}));
  } else {
    log::warning(Category::Hid, "Writing to '{}' failed. ({})", path(), res);
  }

  return res;
}

// -------------------------------------------------------------------------------------------------
void SubHidrawConnection::setupFileDescriptor(UniqueFd fd, std::function<void(int)> onReadable)
{
  if (setNonBlocking(fd.get())) {
    m_details.deviceFlags |= DeviceFlag::NonBlocking;
  }
  m_fd = std::move(fd);
  watchReadable(std::move(onReadable));
}

// -------------------------------------------------------------------------------------------------
void SubHidrawConnection::onHidrawDataAvailable(int fd)
{
  std::array<uint8_t, 20> readVal{};
  const auto res = ::read(fd, readVal.data(), readVal.size());
  if (res < 0) {
    if (errno != EAGAIN) {
      socketReadError.emit(errno);
    }
    return;
  }

  // For generic hidraw devices without known protocols, just print out the
  // received data into the debug log
  log::debug(Category::Hid, "Received {} from {}",
             toHex(std::span(readVal).first(static_cast<size_t>(res))), path());
}

// -------------------------------------------------------------------------------------------------
const char* toString(DeviceFlag f, bool withClass)
{
  switch (f) {
    ENUM_CASE_STRINGIFY3(DeviceFlag, NoFlags, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, NonBlocking, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, SynEvents, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, RepEvents, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, RelativeEvents, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, KeyEvents, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, Hidpp, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, Vibrate, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, ReportBattery, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, NextHold, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, BackHold, withClass);
    ENUM_CASE_STRINGIFY3(DeviceFlag, PointerSpeed, withClass);
  }
  return withClass ? "DeviceFlag::(unknown)" : "(unknown)";
}

// -------------------------------------------------------------------------------------------------
std::string toString(DeviceFlags flags, std::string_view separator, bool withClass)
{
  std::string result;
  for (const auto& flag : toStringList(flags, withClass)) {
    if (!result.empty()) { result += separator; }
    result += flag;
  }
  return result;
}

// -------------------------------------------------------------------------------------------------
std::vector<std::string> toStringList(DeviceFlags flags, bool withClass)
{
  if (flags == DeviceFlags::NoFlags) {
    return {ENUM_STRINGIFY3(DeviceFlag, NoFlags, withClass)};
  }

  std::vector<std::string> list;
  for (size_t i = 0; i < sizeof(std::underlying_type_t<DeviceFlag>) * 8; ++i)
  {
    const auto singleFlag = static_cast<std::underlying_type_t<DeviceFlag>>(1u << i);
    if ((to_integral(flags) & singleFlag) == singleFlag) {
      list.emplace_back(toString(to_enum<DeviceFlag>(singleFlag), withClass));
    }
  }
  return list;
}

} // namespace projecteur
