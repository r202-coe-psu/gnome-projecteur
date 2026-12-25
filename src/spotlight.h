// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "asynchronous.h"
#include "devicescan.h"
#include "timer.h"
#include "unique-fd.h"

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <sigc++/sigc++.h>

namespace projecteur {

class DeviceConnection;
class Settings;
class SubEventConnection;
class SubHidppConnection;
class VirtualDevice;
struct HoldButtonStatus;

/// Device manager: handles presenter device connections and indicates if a device is sending
/// mouse move events (the spotlight is active).
class Spotlight : public sigc::trackable, public async::Async<Spotlight>
{
public:
  struct Options {
    bool enableUInput = true; // enable virtual uinput device
    std::vector<SupportedDevice> additionalDevices;
  };

  Spotlight(Options options, Settings& settings);
  ~Spotlight();

  Spotlight(const Spotlight&) = delete;
  Spotlight& operator=(const Spotlight&) = delete;

  [[nodiscard]] bool spotActive() const { return m_spotActive; }
  void setSpotActive(bool active);

  struct ConnectedDeviceInfo {
    DeviceId id;
    std::string name;
  };

  [[nodiscard]] bool anySpotlightDeviceConnected() const;
  [[nodiscard]] uint32_t connectedDeviceCount() const;
  [[nodiscard]] std::vector<ConnectedDeviceInfo> connectedDevices() const;
  [[nodiscard]] std::shared_ptr<DeviceConnection> deviceConnection(const DeviceId& deviceId) const;

  // --- signals
  sigc::signal<void(const DeviceId&, const std::string& name)> deviceConnected;
  sigc::signal<void(const DeviceId&, const std::string& name)> deviceDisconnected;
  sigc::signal<void(const DeviceId&, const std::string& name, const std::string& path)> subDeviceConnected;
  sigc::signal<void(const DeviceId&, const std::string& name, const std::string& path)> subDeviceDisconnected;
  sigc::signal<void(const std::string& name, const std::string& path)> deviceAccessError;
  sigc::signal<void(bool)> anySpotlightDeviceConnectedChanged;
  sigc::signal<void(bool)> spotActiveChanged;
  sigc::signal<void()> slideNavigationPressed;

private:
  bool addInputEventHandler(const std::shared_ptr<SubEventConnection>& connection);
  void registerForNotifications(SubHidppConnection* connection);
  bool setupDevEventInotify();
  void onInotifyEvent(int fd);
  size_t connectDevices();
  void removeDeviceConnection(const std::string& devicePath);
  /// Disconnect a sub device after a read error, and remove it on the next main loop iteration.
  void scheduleRemoval(const std::string& devicePath);
  void onEventDataAvailable(int fd, SubEventConnection& connection);
  void setupInputMapper(const std::shared_ptr<DeviceConnection>& dc);

  const Options m_options;
  Settings& m_settings;
  std::map<DeviceId, std::shared_ptr<DeviceConnection>> m_deviceConnections;
  Timer m_activeTimer;
  Timer m_connectionTimer;
  Timer m_holdMoveEventTimer;
  bool m_spotActive = false;
  std::shared_ptr<VirtualDevice> m_virtualMouseDevice;
  std::shared_ptr<VirtualDevice> m_virtualKeyDevice;
  std::unique_ptr<HoldButtonStatus> m_holdButtonStatus;
  std::string m_lastPreset; ///< last preset loaded by a CyclePresets action
  std::optional<std::chrono::steady_clock::time_point> m_lastLogitechSlideNavigation;

  UniqueFd m_inotifyFd;
  sigc::scoped_connection m_inotifyWatch;
};

} // namespace projecteur
