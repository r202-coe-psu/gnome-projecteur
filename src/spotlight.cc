// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "spotlight.h"

#include "device-hidpp.h"
#include "deviceinput.h"
#include "log.h"
#include "settings.h"
#include "virtualdevice.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <ranges>

#include <fcntl.h>
#include <glibmm/main.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace projecteur {
namespace {
  using log::Category;
  using namespace std::chrono_literals;
  const auto hexId = formatHexId;

  bool isLogitechSpotlight(const DeviceId& id)
  {
    return id.vendorId == 0x46d
      && (id.productId == 0xc53e
          || id.productId == 0xb503
          || id.productId == 0xc548
          || id.productId == 0xb506);
  }

  // When a Spotlight move event arrives too close to a slide navigation key, it is suppressed.
  constexpr auto leakedMoveSuppression = 250ms;
  // Spotlight stays active for this duration after the last mouse move event.
  constexpr auto spotlightActiveTimeout = 600ms;
  // From detecting a change with inotify, the device needs some time to be ready for open,
  // otherwise opening the device will fail.
  // TODO: This interval seems to work, but it is arbitrary - there should be a better way.
  constexpr auto delayedConnectionTimerInterval = 800ms;
  constexpr auto holdMoveEventInterval = 30ms;
} // end anonymous namespace

// -------------------------------------------------------------------------------------------------
// Hold button state. Very much Logitech Spotlight specific.
struct HoldButtonStatus
{
  void setButtonsPressed(bool nextPressed, bool backPressed)
  {
    using SpecialKeys::Key;
    if (!m_nextPressed && nextPressed) {
      m_moveKeyEvSeq = SpecialKeys::eventSequenceInfo(Key::NextHoldMove).keyEventSeq;
    } else if (!m_backPressed && backPressed) {
      m_moveKeyEvSeq = SpecialKeys::eventSequenceInfo(Key::BackHoldMove).keyEventSeq;
    } else if (m_nextPressed && !nextPressed && backPressed) {
      m_moveKeyEvSeq = SpecialKeys::eventSequenceInfo(Key::BackHoldMove).keyEventSeq;
    } else if (m_backPressed && !backPressed && nextPressed) {
      m_moveKeyEvSeq = SpecialKeys::eventSequenceInfo(Key::NextHoldMove).keyEventSeq;
    }

    m_nextPressed = nextPressed;
    m_backPressed = backPressed;

    if (!nextPressed && !backPressed) { m_moveKeyEvSeq.clear(); }
  }

  [[nodiscard]] bool nextPressed() const { return m_nextPressed; }
  [[nodiscard]] bool backPressed() const { return m_backPressed; }

  void reset() { m_nextPressed = m_backPressed = false; m_moveKeyEvSeq.clear(); }

  [[nodiscard]] const KeyEventSequence& moveKeyEventSeq() const { return m_moveKeyEvSeq; }

private:
  bool m_nextPressed = false;
  bool m_backPressed = false;

  KeyEventSequence m_moveKeyEvSeq;
};

// -------------------------------------------------------------------------------------------------
Spotlight::Spotlight(Options options, Settings& settings)
  : m_options(std::move(options))
  , m_settings(settings)
  , m_activeTimer(spotlightActiveTimeout, true)
  , m_connectionTimer(delayedConnectionTimerInterval, true)
  , m_holdMoveEventTimer(holdMoveEventInterval, true)
  , m_holdButtonStatus(std::make_unique<HoldButtonStatus>())
{
  m_activeTimer.timeout.connect([this]() { setSpotActive(false); });

  if (m_options.enableUInput) {
    m_virtualMouseDevice = VirtualDevice::create(VirtualDevice::Type::Mouse,
                                                 "Projecteur_virtual_mouse");
    m_virtualKeyDevice = VirtualDevice::create(VirtualDevice::Type::Keyboard,
                                               "Projecteur_virtual_keyboard");
  }
  else {
    log::info(Category::Device, "Virtual device initialization was skipped.");
  }

  m_connectionTimer.timeout.connect([this]() {
    log::debug(Category::Device, "New connection check triggered");
    connectDevices();
  });

  m_settings.presetLoaded.connect(sigc::track_object(
    [this](const std::string& preset) { m_lastPreset = preset; }, *this));

  // Try to find already attached device(s) and connect to it.
  connectDevices();
  setupDevEventInotify();
}

// -------------------------------------------------------------------------------------------------
Spotlight::~Spotlight() = default;

// -------------------------------------------------------------------------------------------------
bool Spotlight::anySpotlightDeviceConnected() const
{
  return std::ranges::any_of(m_deviceConnections | std::views::values,
                             [](const auto& dc) { return dc->subDeviceCount() > 0; });
}

// -------------------------------------------------------------------------------------------------
uint32_t Spotlight::connectedDeviceCount() const
{
  return static_cast<uint32_t>(std::ranges::count_if(
    m_deviceConnections | std::views::values,
    [](const auto& dc) { return dc->subDeviceCount() > 0; }));
}

// -------------------------------------------------------------------------------------------------
void Spotlight::setSpotActive(bool active)
{
  if (m_spotActive == active) { return; }
  m_spotActive = active;
  if (!m_spotActive) { m_activeTimer.stop(); }
  spotActiveChanged.emit(m_spotActive);
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<DeviceConnection> Spotlight::deviceConnection(const DeviceId& deviceId) const
{
  const auto it = m_deviceConnections.find(deviceId);
  return (it != m_deviceConnections.end()) ? it->second : nullptr;
}

// -------------------------------------------------------------------------------------------------
std::vector<Spotlight::ConnectedDeviceInfo> Spotlight::connectedDevices() const
{
  std::vector<ConnectedDeviceInfo> devices;
  devices.reserve(m_deviceConnections.size());
  for (const auto& [id, dc] : m_deviceConnections) {
    devices.emplace_back(ConnectedDeviceInfo{id, dc->deviceName()});
  }
  return devices;
}

// -------------------------------------------------------------------------------------------------
void Spotlight::scheduleRemoval(const std::string& devicePath)
{
  const bool anyConnectedBefore = anySpotlightDeviceConnected();
  postSelf([this, devicePath, anyConnectedBefore]() {
    removeDeviceConnection(devicePath);
    if (!anySpotlightDeviceConnected() && anyConnectedBefore) {
      anySpotlightDeviceConnectedChanged.emit(false);
    }
  });
}

// -------------------------------------------------------------------------------------------------
void Spotlight::setupInputMapper(const std::shared_ptr<DeviceConnection>& dc)
{
  // Load Input mapping settings when first sub-device gets added.
  auto* const im = dc->inputMapper().get();
  const auto id = dc->deviceId();

  im->setKeyEventInterval(m_settings.deviceInputSeqInterval(id));
  im->setConfiguration(m_settings.deviceInputMapConfig(id));

  im->configurationChanged.connect(sigc::track_object([this, id, im]() {
    m_settings.setDeviceInputMapConfig(id, im->configuration());
  }, *this));

  im->actionMapped.connect(sigc::track_object([this](const std::shared_ptr<Action>& action)
  {
    switch (action->type())
    {
    case Action::Type::CyclePresets:
    {
      const auto presets = m_settings.presets();
      auto it = std::ranges::find(presets, m_lastPreset);
      if (it == presets.cend() || ++it == presets.cend()) {
        it = presets.cbegin();
      }

      if (it != presets.cend())
      {
        m_lastPreset = *it;
        m_settings.loadPreset(m_lastPreset);
      }
      break;
    }
    case Action::Type::ToggleSpotlight:
      m_settings.setOverlayDisabled(!m_settings.overlayDisabled());
      break;
    case Action::Type::ScrollHorizontal:
    case Action::Type::ScrollVertical:
    {
      if (!m_virtualMouseDevice) { return; }

      const bool horizontal = action->type() == Action::Type::ScrollHorizontal;
      const int param = horizontal ? static_cast<ScrollHorizontalAction*>(action.get())->param
                                   : static_cast<ScrollVerticalAction*>(action.get())->param;
      if (param != 0)
      {
        const uint16_t wheelCode = horizontal ? REL_HWHEEL : REL_WHEEL;
        const std::vector<input_event> scrollInputEvents = {
          {{}, EV_REL, wheelCode, param},
          {{}, EV_SYN, SYN_REPORT, 0},
        };
        m_virtualMouseDevice->emitEvents(scrollInputEvents);
      }
      break;
    }
    case Action::Type::VolumeControl:
    {
      if (!m_virtualMouseDevice) { return; }

      const auto param = static_cast<VolumeControlAction*>(action.get())->param;
      const uint16_t keyCode = (param > 0) ? KEY_VOLUMEUP : KEY_VOLUMEDOWN;
      const std::vector<input_event> curVolInputEvents = {
        {{}, EV_KEY, keyCode, 1}, {{}, EV_SYN, SYN_REPORT, 0},
        {{}, EV_KEY, keyCode, 0}, {{}, EV_SYN, SYN_REPORT, 0},
      };
      if (param != 0) { m_virtualMouseDevice->emitEvents(curVolInputEvents); }
      break;
    }
    case Action::Type::KeySequence:
      break; // handled by the input mapper itself
    }
  }, *this));
}

// -------------------------------------------------------------------------------------------------
size_t Spotlight::connectDevices()
{
  const auto scanResult = DeviceScan::getDevices(m_options.additionalDevices);

  for (const auto& dev : scanResult.devices)
  {
    auto& dc = m_deviceConnections[dev.id];
    if (!dc) {
      dc = std::make_shared<DeviceConnection>(dev.id, dev.getName(), m_virtualMouseDevice,
                                              m_virtualKeyDevice);
    }

    const bool anyConnectedBefore = anySpotlightDeviceConnected();
    for (const auto& scanSubDevice : dev.subDevices)
    {
      const bool requiresWriteAccess = scanSubDevice.type == DeviceScan::SubDevice::Type::Hidraw;
      if (!scanSubDevice.deviceReadable || (requiresWriteAccess && !scanSubDevice.deviceWritable))
      {
        log::warning(Category::Device, "Sub-device not accessible: {} ({}:{}) {}", dc->deviceName(),
                     hexId(dev.id.vendorId), hexId(dev.id.productId), scanSubDevice.deviceFile);
        postSelf([this, name = dc->deviceName(), path = scanSubDevice.deviceFile]() {
          deviceAccessError.emit(name, path);
        });
        continue;
      }
      if (dc->hasSubDevice(scanSubDevice.deviceFile)) { continue; }

      std::shared_ptr<SubDeviceConnection> subDeviceConnection =
      [&scanSubDevice, &dc, this]() -> std::shared_ptr<SubDeviceConnection>
      {
        // Input event sub devices
        if (scanSubDevice.type == DeviceScan::SubDevice::Type::Event) {
          auto devCon = SubEventConnection::create(scanSubDevice, *dc);
          if (addInputEventHandler(devCon)) { return devCon; }
        }
        // Hidraw sub devices
        else if (scanSubDevice.type == DeviceScan::SubDevice::Type::Hidraw)
        {
          if (dc->hasHidppSupport())
          {
            if (auto hidppCon = SubHidppConnection::create(scanSubDevice, *dc))
            {
              auto* const conn = hidppCon.get();
              hidppCon->featureSetInitialized.connect(sigc::track_object([this, conn]() {
                registerForNotifications(conn);
              }, *this));

              // Remove device on socketReadError
              hidppCon->socketReadError.connect(sigc::track_object([this, conn](int) {
                conn->disconnect();
                scheduleRemoval(conn->path());
              }, *this));

              return hidppCon;
            }
          }
          else if (auto hidrawConn = SubHidrawConnection::create(scanSubDevice, *dc))
          {
            auto* const conn = hidrawConn.get();
            // Remove device on socketReadError
            hidrawConn->socketReadError.connect(sigc::track_object([this, conn](int) {
              conn->disconnect();
              scheduleRemoval(conn->path());
            }, *this));

            return hidrawConn;
          }
        }
        return nullptr;
      }();

      if (!subDeviceConnection) { continue; }

      if (dc->subDeviceCount() == 0) {
        setupInputMapper(dc);
      }

      dc->addSubDevice(std::move(subDeviceConnection));
      if (dc->subDeviceCount() == 1)
      {
        postSelf([this, id = dev.id, devName = dc->deviceName(), anyConnectedBefore]() {
          log::info(Category::Device, "Connected device: {} ({}:{})", devName, hexId(id.vendorId),
                    hexId(id.productId));
          deviceConnected.emit(id, devName);
          if (!anyConnectedBefore) { anySpotlightDeviceConnectedChanged.emit(true); }
        });
      }

      log::debug(Category::Device, "Connected sub-device: {} ({}:{}) {}", dc->deviceName(),
                 hexId(dev.id.vendorId), hexId(dev.id.productId), scanSubDevice.deviceFile);
      subDeviceConnected.emit(dev.id, dc->deviceName(), scanSubDevice.deviceFile);
    }

    if (dc->subDeviceCount() == 0) {
      m_deviceConnections.erase(dev.id);
    }
  }
  return m_deviceConnections.size();
}

// -------------------------------------------------------------------------------------------------
void Spotlight::removeDeviceConnection(const std::string& devicePath)
{
  for (auto it = m_deviceConnections.begin(); it != m_deviceConnections.end();)
  {
    if (!it->second) {
      it = m_deviceConnections.erase(it);
      continue;
    }

    auto& dc = it->second;
    if (dc->removeSubDevice(devicePath)) {
      subDeviceDisconnected.emit(it->first, dc->deviceName(), devicePath);
    }

    if (dc->subDeviceCount() == 0)
    {
      log::info(Category::Device, "Disconnected device: {} ({}:{})", dc->deviceName(),
                hexId(it->first.vendorId), hexId(it->first.productId));
      deviceDisconnected.emit(it->first, dc->deviceName());
      it = m_deviceConnections.erase(it);
    }
    else {
      ++it;
    }
  }
}

// -------------------------------------------------------------------------------------------------
void Spotlight::onEventDataAvailable(int fd, SubEventConnection& connection)
{
  const bool isNonBlocking = connection.hasFlags(DeviceFlag::NonBlocking);
  while (true)
  {
    auto& buf = connection.inputBuffer();
    auto& ev = buf.current();
    if (::read(fd, &ev, sizeof(ev)) != static_cast<ssize_t>(sizeof(ev)))
    {
      if (errno != EAGAIN)
      {
        const auto path = connection.path();
        connection.disconnect();
        scheduleRemoval(path);
      }
      break;
    }
    ++buf;

    const bool isSlideNavigationKey =
      ev.type == EV_KEY
      && (ev.code == KEY_RIGHT || ev.code == KEY_LEFT
          || ev.code == KEY_PAGEDOWN || ev.code == KEY_PAGEUP);
    if (isSlideNavigationKey) {
      if (isLogitechSpotlight(connection.deviceId())) {
        m_lastLogitechSlideNavigation = std::chrono::steady_clock::now();
      }
      if (ev.value == 1) {
        slideNavigationPressed.emit();
      }
    }

    if (ev.type == EV_SYN)
    {
      // Check for relative events -> set Spotlight active
      const auto& firstEv = buf[0];
      const bool isMouseMoveEvent = firstEv.type == EV_REL
                                    && (firstEv.code == REL_X || firstEv.code == REL_Y);

      if (isMouseMoveEvent)
      { // Skip input mapping for mouse move events completely
        // Note: During a Next or Back button press the Logitech Spotlight device can send
        // move events via hid++ notifications. It seems that just when releasing the
        // next or back button sometimes a mouse move event 'leaks' through here as
        // relative input event causing the spotlight to be activated.
        // Suppress only moves immediately adjacent to slide navigation; skipping the
        // first move after every idle period makes genuine activation feel delayed.
        const bool suppressLeakedMove =
          isLogitechSpotlight(connection.deviceId())
          && m_lastLogitechSlideNavigation
          && std::chrono::steady_clock::now() - *m_lastLogitechSlideNavigation < leakedMoveSuppression;

        if (!suppressLeakedMove && !spotActive()) {
          setSpotActive(true);
        }

        m_activeTimer.start();
        if (m_virtualMouseDevice) {
          // forward events to virtual mouse device
          m_virtualMouseDevice->emitEvents(buf.data(), buf.pos());
        }
      }
      else
      { // Forward events to input mapper for the device
        connection.inputMapper()->addEvents(buf.data(), buf.pos());
      }
      buf.reset();
    }
    else if (buf.pos() >= buf.size())
    { // No idea if this will ever happen, but log it to make sure we get notified.
      log::warning(Category::Device, "Discarded {} input events without EV_SYN.", buf.size());
      connection.inputMapper()->resetState();
      buf.reset();
    }

    if (!isNonBlocking) { break; }
  } // end while loop
}

// -------------------------------------------------------------------------------------------------
void Spotlight::registerForNotifications(SubHidppConnection* connection)
{
  using namespace hidpp;

  // Logitech button next and back press and hold + movement
  const auto rcIndex = connection->featureSet().featureIndex(FeatureCode::ReprogramControlsV4);
  if (rcIndex == 0) { return; }

  connection->registerNotificationCallback(this, rcIndex, makeSafeCallback(
  [this, connection](const Message& msg)
  {
    // Logitech Spotlight:
    //   * Next Button = 0xda
    //   * Back Button = 0xdc
    // Byte 5 and 7 indicate pressed buttons
    // Back and next can be pressed at the same time

    constexpr uint8_t ButtonNext = 0xda;
    constexpr uint8_t ButtonBack = 0xdc;
    const auto isNextPressed = msg[5] == ButtonNext || msg[7] == ButtonNext;
    const auto isBackPressed = msg[5] == ButtonBack || msg[7] == ButtonBack;

    if (!m_holdButtonStatus->nextPressed() && isNextPressed)
    {
      for (const auto& ke : SpecialKeys::eventSequenceInfo(SpecialKeys::Key::NextHold).keyEventSeq) {
        connection->inputMapper()->addEvents(ke);
      }
    }

    if (!m_holdButtonStatus->backPressed() && isBackPressed)
    {
      for (const auto& ke : SpecialKeys::eventSequenceInfo(SpecialKeys::Key::BackHold).keyEventSeq) {
        connection->inputMapper()->addEvents(ke);
      }
    }

    m_holdButtonStatus->setButtonsPressed(isNextPressed, isBackPressed);
  }), 0 /* function 0 */);

  connection->registerNotificationCallback(this, rcIndex, makeSafeCallback(
  [this, connection](const Message& msg)
  {
    // Block some of the move events
    // TODO This works quiet okay in combination with adjusting x and y values,
    // but needs to be a more solid option to accumulate the mass of move events
    // and consolidate them to a number of meaningful action special key events.
    if (m_holdMoveEventTimer.isActive()) { return; }
    m_holdMoveEventTimer.start();

    // byte 4 : -1 for left movement, 0 for right movement
    // byte 5 : horizontal movement speed -128 to 127
    // byte 6 : -1 for up movement, 0 for down movement
    // byte 7 : vertical movement speed -128 to 127

    const auto intcast = [](uint8_t v) -> int { return static_cast<int8_t>(v); };

    const int x = intcast(msg[5]);
    const int y = intcast(msg[7]);

    const auto getReducedParam = [](int param) -> int {
      constexpr int divider = 5;
      constexpr int minimum = 5;
      constexpr int maximum = 10;
      if (std::abs(param) < minimum) { return 0; }
      const int sign = (param > 0) ? 1 : -1;
      const int clamped = (std::abs(param) > maximum) ? sign * maximum : param;
      return static_cast<int>(std::floor(static_cast<double>(clamped) / divider));
    };

    const int adjustedX = getReducedParam(x);
    const int adjustedY = getReducedParam(y);

    if (adjustedX == 0 && adjustedY == 0) { return; }
    GlobalActions::scrollHorizontal()->param = -adjustedX;
    GlobalActions::scrollVertical()->param = adjustedY;
    GlobalActions::volumeControl()->param = -adjustedY;

    if (!connection->inputMapper()->recordingMode())
    {
      for (const auto& keyEvent : m_holdButtonStatus->moveKeyEventSeq()) {
        connection->inputMapper()->addEvents(keyEvent);
      }
    }
  }), 1 /* function 1 */);
}

// -------------------------------------------------------------------------------------------------
bool Spotlight::addInputEventHandler(const std::shared_ptr<SubEventConnection>& connection)
{
  if (!connection || connection->type() != ConnectionType::Event || !connection->isConnected()) {
    return false;
  }

  // The watch is owned by the connection, so capturing the raw pointer is safe.
  auto* const conn = connection.get();
  connection->watchReadable([this, conn](int fd) { onEventDataAvailable(fd, *conn); });
  return true;
}

// -------------------------------------------------------------------------------------------------
bool Spotlight::setupDevEventInotify()
{
  UniqueFd fd(inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
  if (!fd) {
    log::error(Category::Device,
               "inotify_init() failed. Detection of new attached devices will not work.");
    return false;
  }

  if (inotify_add_watch(fd.get(), "/dev/input", IN_CREATE | IN_DELETE) < 0) {
    log::error(Category::Device, "inotify_add_watch for /dev/input returned with failure.");
    return false;
  }

  m_inotifyFd = std::move(fd);
  m_inotifyWatch = Glib::signal_io().connect(
    [this](Glib::IOCondition) {
      onInotifyEvent(m_inotifyFd.get());
      return true;
    },
    m_inotifyFd.get(), Glib::IOCondition::IO_IN);
  return true;
}

// -------------------------------------------------------------------------------------------------
void Spotlight::onInotifyEvent(int fd)
{
  int bytesAvailable = 0;
  if (ioctl(fd, FIONREAD, &bytesAvailable) < 0 || bytesAvailable <= 0) {
    return; // Error or no bytes available
  }

  // inotify events must be read with suitable alignment
  std::vector<inotify_event> buffer(static_cast<size_t>(bytesAvailable) / sizeof(inotify_event) + 2);
  auto* const raw = reinterpret_cast<char*>(buffer.data());
  const auto bytesRead = ::read(fd, raw, buffer.size() * sizeof(inotify_event));
  if (bytesRead <= 0) { return; }

  for (const char* at = raw; at < raw + bytesRead;)
  {
    const auto* event = reinterpret_cast<const inotify_event*>(at);
    if ((event->mask & IN_CREATE) && event->len > 0
        && std::string_view(event->name).starts_with("event"))
    {
      // Trigger new device scan and connect if a new event device was created.
      m_connectionTimer.start();
    }
    at += sizeof(inotify_event) + event->len;
  }
}

} // namespace projecteur
