// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "asynchronous.h"
#include "devicescan.h"
#include "enum-helper.h"
#include "unique-fd.h"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <linux/input.h>
#include <sigc++/sigc++.h>

namespace projecteur {

// -------------------------------------------------------------------------------------------------
class InputMapper;
class SubDeviceConnection;
class VirtualDevice;

// -------------------------------------------------------------------------------------------------
/// The main device connection class, which usually consists of one or multiple sub devices.
class DeviceConnection : public sigc::trackable
{
public:
  using DevicePath = std::string;
  using ConnectionMap = std::map<DevicePath, std::shared_ptr<SubDeviceConnection>>;

  DeviceConnection(const DeviceId& id, std::string name,
                   std::shared_ptr<VirtualDevice> vmouse, std::shared_ptr<VirtualDevice> vkeyboard);
  ~DeviceConnection();

  DeviceConnection(const DeviceConnection&) = delete;
  DeviceConnection& operator=(const DeviceConnection&) = delete;

  [[nodiscard]] const std::string& deviceName() const { return m_deviceName; }
  [[nodiscard]] const DeviceId& deviceId() const { return m_deviceId; }
  [[nodiscard]] const std::shared_ptr<InputMapper>& inputMapper() const { return m_inputMapper; }
  [[nodiscard]] bool hasHidppSupport() const;

  [[nodiscard]] size_t subDeviceCount() const { return m_subDeviceConnections.size(); }
  [[nodiscard]] bool hasSubDevice(const std::string& path) const;
  void addSubDevice(std::shared_ptr<SubDeviceConnection>);
  bool removeSubDevice(const std::string& path);
  [[nodiscard]] const ConnectionMap& subDevices() const { return m_subDeviceConnections; }
  [[nodiscard]] std::shared_ptr<SubDeviceConnection> subDevice(const std::string& devicePath) const;

  // --- signals: (device id, sub-device path)
  sigc::signal<void(const DeviceId&, const std::string&)> subDeviceConnected;
  sigc::signal<void(const DeviceId&, const std::string&)> subDeviceDisconnected;
  sigc::signal<void(const DeviceId&, const std::string&)> subDeviceFlagsChanged;

protected:
  DeviceId m_deviceId;
  std::string m_deviceName;
  std::shared_ptr<InputMapper> m_inputMapper;
  ConnectionMap m_subDeviceConnections;
  std::map<DevicePath, sigc::scoped_connection> m_flagsConnections;
};

// -------------------------------------------------------------------------------------------------
enum class DeviceFlag : uint32_t {
  NoFlags = 0,
  NonBlocking    = 1 << 0,
  SynEvents      = 1 << 1,
  RepEvents      = 1 << 2,
  RelativeEvents = 1 << 3,
  KeyEvents      = 1 << 4,

  Hidpp          = 1 << 15, ///< Device supports hidpp requests
  Vibrate        = 1 << 16, ///< Device supports vibrate commands
  ReportBattery  = 1 << 17, ///< Device can report battery status
  NextHold       = 1 << 18, ///< Device can be configured to send 'Next Hold' event.
  BackHold       = 1 << 19, ///< Device can be configured to send 'Back Hold' event.
  PointerSpeed   = 1 << 20, ///< Device allows changing pointer speed.
};
ENUM(DeviceFlag, DeviceFlags)

// -------------------------------------------------------------------------------------------------
[[nodiscard]] const char* toString(DeviceFlag flag, bool withClass = true);
[[nodiscard]] std::string toString(DeviceFlags flags, std::string_view separator,
                                   bool withClass = true);
[[nodiscard]] std::vector<std::string> toStringList(DeviceFlags flags, bool withClass = true);

// -------------------------------------------------------------------------------------------------
struct SubDeviceConnectionDetails {
  SubDeviceConnectionDetails(const DeviceId& dId, const DeviceScan::SubDevice& sd,
                             ConnectionType type, ConnectionMode mode);

  DeviceId deviceId;
  ConnectionType type;
  ConnectionMode mode;
  bool grabbed = false;
  DeviceFlags deviceFlags = DeviceFlags::NoFlags;
  std::string devicePath;
};

// -------------------------------------------------------------------------------------------------
template <size_t Size, typename T = struct input_event>
struct InputBuffer {
  [[nodiscard]] auto pos() const { return pos_; }
  void reset() { pos_ = 0; }
  auto data() { return data_.data(); }
  [[nodiscard]] auto size() const { return data_.size(); }
  T& current() { return data_.at(pos_); }
  InputBuffer& operator++() { ++pos_; return *this; }
  T& operator[](size_t pos) { return data_[pos]; }
  T& first() { return data_[0]; }
private:
  std::array<T, Size> data_{};
  size_t pos_ = 0;
};

// -------------------------------------------------------------------------------------------------
/// A connection to one device node (event or hidraw) of a device. Owns the file descriptor.
class SubDeviceConnection : public async::Async<SubDeviceConnection>
{
public:
  virtual ~SubDeviceConnection() = 0;

  [[nodiscard]] virtual bool isConnected() const;
  /// Removes the main loop watch and closes the file descriptor (ungrabs grabbed devices).
  virtual void disconnect();

  [[nodiscard]] auto type() const { return m_details.type; }
  [[nodiscard]] auto mode() const { return m_details.mode; }
  [[nodiscard]] auto isGrabbed() const { return m_details.grabbed; }
  [[nodiscard]] auto flags() const { return m_details.deviceFlags; }
  [[nodiscard]] const std::string& path() const { return m_details.devicePath; }
  [[nodiscard]] const DeviceId& deviceId() const { return m_details.deviceId; }

  [[nodiscard]] bool hasFlags(DeviceFlags f) const { return (flags() & f) == f; }

  [[nodiscard]] const std::shared_ptr<InputMapper>& inputMapper() const;

  // --- signals
  sigc::signal<void(DeviceFlags)> flagsChanged;
  sigc::signal<void(int)> socketReadError; ///< errno of a failed read

protected:
  SubDeviceConnection(const DeviceId& dId, const DeviceScan::SubDevice& sd, ConnectionType type,
                      ConnectionMode mode);
  DeviceFlags setFlags(DeviceFlags f, bool set = true);

  /// Watch the file descriptor; `onReadable(fd)` is called from the main loop whenever data (or
  /// an error/hang-up) is pending. The handler must read the data (or disconnect()).
  void watchReadable(std::function<void(int fd)> onReadable);
  [[nodiscard]] bool isWatching() const { return m_readWatch.connected(); }

  SubDeviceConnectionDetails m_details;
  std::shared_ptr<InputMapper> m_inputMapper; ///< Shared input mapper from parent device.
  UniqueFd m_fd;

private:
  sigc::connection m_readWatch;
};

// -------------------------------------------------------------------------------------------------
/// Connection to an input event device (/dev/input/eventX).
class SubEventConnection : public SubDeviceConnection
{
  class Token {};

public:
  [[nodiscard]] static std::shared_ptr<SubEventConnection> create(const DeviceScan::SubDevice& sd,
                                                                  const DeviceConnection& dc);

  SubEventConnection(Token, const DeviceId&, const DeviceScan::SubDevice&);
  ~SubEventConnection() override;
  [[nodiscard]] bool isConnected() const override;
  void disconnect() override;
  auto& inputBuffer() { return m_inputEventBuffer; }

  /// Start delivering input data to `onReadable(fd)`.
  using SubDeviceConnection::watchReadable;

protected:
  InputBuffer<12> m_inputEventBuffer;
};

// -------------------------------------------------------------------------------------------------
class HidrawConnectionInterface
{
public:
  virtual ~HidrawConnectionInterface() = default;
  // Generic plain, synchronous sendData interface
  virtual ssize_t sendData(std::span<const uint8_t> msg) = 0;
  virtual ssize_t sendData(const void* msg, size_t msgLen) = 0;
};

// -------------------------------------------------------------------------------------------------
/// Connection to a hidraw device (/dev/hidrawX).
class SubHidrawConnection : public SubDeviceConnection, public HidrawConnectionInterface
{
protected:
  class Token {};

public:
  [[nodiscard]] static std::shared_ptr<SubHidrawConnection> create(const DeviceScan::SubDevice& sd,
                                                                   const DeviceConnection& dc);

  SubHidrawConnection(Token, const DeviceId&, const DeviceScan::SubDevice&);
  ~SubHidrawConnection() override;
  [[nodiscard]] bool isConnected() const override;

  // Generic plain, synchronous sendData implementation for hidraw devices.
  ssize_t sendData(std::span<const uint8_t> msg) override;
  ssize_t sendData(const void* msg, size_t msgLen) override;

protected:
  /// Take ownership of an opened hidraw `fd`, set it non blocking and start watching it.
  void setupFileDescriptor(UniqueFd fd, std::function<void(int fd)> onReadable);
  [[nodiscard]] static UniqueFd openHidrawSubDevice(const DeviceScan::SubDevice& sd,
                                                    const DeviceId& devId);

private:
  void onHidrawDataAvailable(int fd);
};

} // namespace projecteur
