// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "dbuscontrol.h"

#include "device-hidpp.h"
#include "log.h"
#include "presentationtimer.h"
#include "settings.h"
#include "spotlight.h"

#include <algorithm>
#include <map>
#include <ranges>

#include <giomm/dbuserror.h>
#include <giomm/resource.h>

namespace projecteur {
namespace {
  using log::Category;
  using namespace std::chrono_literals;

  constexpr const char* IntrospectionResource = "/org/projecteur/Projecteur/org.projecteur.Projecteur.xml";

  // -----------------------------------------------------------------------------------------------
  const char* batteryStatusName(hidpp::BatteryStatus status)
  {
    using BatteryStatus = hidpp::BatteryStatus;
    switch (status) {
    case BatteryStatus::Discharging: return "discharging";
    case BatteryStatus::Charging: return "charging";
    case BatteryStatus::AlmostFull: return "almost-full";
    case BatteryStatus::Full: return "full";
    case BatteryStatus::SlowCharging: return "slow-charging";
    case BatteryStatus::InvalidBattery: return "invalid-battery";
    case BatteryStatus::ThermalError: return "thermal-error";
    case BatteryStatus::ChargingError: return "charging-error";
    case BatteryStatus::Uninitialized: return "";
    }
    return "";
  }

  // -----------------------------------------------------------------------------------------------
  /// Property name -> legacy change signal name (kept for compatibility with existing scripts)
  const std::map<std::string_view, const char*>& changeSignals()
  {
    static const std::map<std::string_view, const char*> signals{
      {"OverlayEnabled", "overlayEnabledChanged"},
      {"SpotlightActive", "spotlightActiveChanged"},
      {"ConnectedDevices", "connectedDevicesChanged"},
      {"ConnectedDeviceBatteryLevels", "connectedDeviceBatteryLevelsChanged"},
      {"ConnectedDeviceBatteryStatuses", "connectedDeviceBatteryStatusesChanged"},
      {"Presets", "presetsChanged"},
      {"CurrentPreset", "currentPresetChanged"},
      {"TimerEnabled", "timerEnabledChanged"},
      {"TimerState", "timerStateChanged"},
      {"TimerDurationSeconds", "timerDurationSecondsChanged"},
      {"TimerRemainingSeconds", "timerRemainingSecondsChanged"},
    };
    return signals;
  }

  // -----------------------------------------------------------------------------------------------
  template <typename F>
  void forEachHidppConnection(const Spotlight& spotlight, const DeviceId& id, F&& f)
  {
    const auto connection = spotlight.deviceConnection(id);
    if (!connection) { return; }
    for (const auto& subDevice : connection->subDevices() | std::views::values) {
      if (auto* hidpp = dynamic_cast<SubHidppConnection*>(subDevice.get())) {
        if (f(*hidpp)) { return; }
      }
    }
  }

  Glib::VariantContainerBase emptyTuple()
  {
    return Glib::VariantContainerBase(g_variant_new_tuple(nullptr, 0));
  }
} // namespace

// -------------------------------------------------------------------------------------------------
DbusControl::DbusControl(Callbacks callbacks, bool trayVisible)
  : m_callbacks(std::move(callbacks))
  , m_trayVisible(trayVisible)
  , m_batteryTimer(5min)
{
  m_batteryTimer.timeout.connect([this]() { requestBatteryUpdates(); });
}

// -------------------------------------------------------------------------------------------------
DbusControl::~DbusControl()
{
  unregisterObject();
}

// -------------------------------------------------------------------------------------------------
bool DbusControl::registerObject(const Glib::RefPtr<Gio::DBus::Connection>& connection)
{
  if (m_registrationId != 0 || !connection) { return m_registrationId != 0; }

  try {
    const auto xml = Gio::Resource::lookup_data_global(IntrospectionResource);
    gsize size = 0;
    const auto* data = static_cast<const char*>(xml->get_data(size));
    m_introspection = Gio::DBus::NodeInfo::create_for_xml(std::string(data, size));

    m_vtable = std::make_unique<Gio::DBus::InterfaceVTable>(
      sigc::mem_fun(*this, &DbusControl::onMethodCall),
      sigc::mem_fun(*this, &DbusControl::onGetProperty));

    m_registrationId = connection->register_object(
      ObjectPath, m_introspection->lookup_interface(InterfaceName), *m_vtable);
    m_connection = connection;
    log::debug(Category::Command, "Registered D-Bus object {}", ObjectPath);
    return true;
  }
  catch (const Glib::Error& e) {
    log::error(Category::Command, "Could not register the D-Bus control object: {}", e.what());
    return false;
  }
}

// -------------------------------------------------------------------------------------------------
void DbusControl::unregisterObject()
{
  if (m_registrationId != 0 && m_connection) {
    m_connection->unregister_object(m_registrationId);
  }
  m_registrationId = 0;
  m_connection.reset();
}

// -------------------------------------------------------------------------------------------------
void DbusControl::attach(Settings& settings, Spotlight& spotlight, PresentationTimer& timer)
{
  m_settings = &settings;
  m_spotlight = &spotlight;
  m_presentationTimer = &timer;

  // All slots are tracked: they are disconnected automatically when this object goes away, or
  // explicitly by detach().
  const auto tracked = [this](auto f) { return sigc::track_object(std::move(f), *this); };
  const auto keep = [this](sigc::connection c) { m_attachedConnections.emplace_back(c); };

  keep(settings.overlayDisabledChanged.connect(
    tracked([this](bool) { emitPropertiesChanged({"OverlayEnabled"}); })));
  keep(spotlight.spotActiveChanged.connect(
    tracked([this](bool) { emitPropertiesChanged({"SpotlightActive"}); })));

  keep(timer.enabledChanged.connect(tracked([this](bool) { emitPropertiesChanged({"TimerEnabled"}); })));
  keep(timer.stateChanged.connect(
    tracked([this](PresentationTimer::State) { emitPropertiesChanged({"TimerState"}); })));
  keep(timer.durationSecondsChanged.connect(
    tracked([this](int) { emitPropertiesChanged({"TimerDurationSeconds"}); })));
  keep(timer.remainingSecondsChanged.connect(
    tracked([this](int) { emitPropertiesChanged({"TimerRemainingSeconds"}); })));

  const auto updateConnectedDevices = tracked([this](const DeviceId&, const std::string&) {
    emitPropertiesChanged({"ConnectedDevices"});
    emitBatteryPropertiesChanged();
  });
  keep(spotlight.deviceConnected.connect(updateConnectedDevices));
  keep(spotlight.deviceDisconnected.connect(updateConnectedDevices));
  keep(spotlight.subDeviceConnected.connect(tracked(
    [this](const DeviceId& id, const std::string& /* name */, const std::string& path) {
      watchBatteryConnection(id, path);
    })));
  keep(spotlight.subDeviceDisconnected.connect(tracked(
    [this](const DeviceId&, const std::string&, const std::string& path) {
      m_watchedBatteryPaths.erase(path);
    })));

  for (const auto& device : spotlight.connectedDevices()) {
    if (const auto connection = spotlight.deviceConnection(device.id)) {
      for (const auto& path : connection->subDevices() | std::views::keys) {
        watchBatteryConnection(device.id, path);
      }
    }
  }
  requestBatteryUpdates();
  m_batteryTimer.start();

  keep(settings.presetsChanged.connect(tracked([this]() {
    if (!m_currentPreset.empty() && !m_settings->hasPreset(m_currentPreset)) {
      setCurrentPreset({});
    }
    emitPropertiesChanged({"Presets"});
  })));
  keep(settings.spotlightSettingsChanged.connect(tracked([this]() {
    if (!m_currentPreset.empty() && !m_settings->presetMatchesCurrentValues(m_currentPreset)) {
      setCurrentPreset({});
    }
  })));
  keep(settings.presetLoaded.connect(
    tracked([this](const std::string& preset) { setCurrentPreset(preset); })));
}

// -------------------------------------------------------------------------------------------------
void DbusControl::detach()
{
  m_batteryTimer.stop();
  m_attachedConnections.clear();
  m_settings = nullptr;
  m_spotlight = nullptr;
  m_presentationTimer = nullptr;
}

// -------------------------------------------------------------------------------------------------
bool DbusControl::overlayEnabled() const
{
  return m_settings && !m_settings->overlayDisabled();
}

// -------------------------------------------------------------------------------------------------
bool DbusControl::spotlightActive() const
{
  return m_spotlight && m_spotlight->spotActive();
}

// -------------------------------------------------------------------------------------------------
std::vector<Glib::ustring> DbusControl::connectedDevices() const
{
  std::vector<Glib::ustring> result;
  if (!m_spotlight) { return result; }
  for (const auto& device : m_spotlight->connectedDevices()) {
    result.emplace_back(device.name);
  }
  return result;
}

// -------------------------------------------------------------------------------------------------
std::vector<int> DbusControl::connectedDeviceBatteryLevels() const
{
  std::vector<int> result;
  if (!m_spotlight) { return result; }
  for (const auto& device : m_spotlight->connectedDevices())
  {
    int level = -1;
    forEachHidppConnection(*m_spotlight, device.id, [&level](const SubHidppConnection& hidpp) {
      if (hidpp.hasFlags(DeviceFlag::ReportBattery)
          && hidpp.batteryInfo().status != hidpp::BatteryStatus::Uninitialized) {
        level = hidpp.batteryInfo().currentLevel;
        return true;
      }
      return false;
    });
    result.push_back(level);
  }
  return result;
}

// -------------------------------------------------------------------------------------------------
std::vector<Glib::ustring> DbusControl::connectedDeviceBatteryStatuses() const
{
  std::vector<Glib::ustring> result;
  if (!m_spotlight) { return result; }
  for (const auto& device : m_spotlight->connectedDevices())
  {
    std::string status;
    forEachHidppConnection(*m_spotlight, device.id, [&status](const SubHidppConnection& hidpp) {
      if (hidpp.hasFlags(DeviceFlag::ReportBattery)) {
        status = batteryStatusName(hidpp.batteryInfo().status);
      }
      return !status.empty();
    });
    result.emplace_back(status);
  }
  return result;
}

// -------------------------------------------------------------------------------------------------
std::vector<Glib::ustring> DbusControl::presets() const
{
  std::vector<Glib::ustring> result;
  if (!m_settings) { return result; }
  for (const auto& preset : m_settings->presets()) { result.emplace_back(preset); }
  return result;
}

// -------------------------------------------------------------------------------------------------
void DbusControl::setSpotlightActive(bool active)
{
  if (m_spotlight) { m_spotlight->setSpotActive(active); }
}

// -------------------------------------------------------------------------------------------------
void DbusControl::toggleSpotlight()
{
  if (m_settings && !m_settings->overlayDisabled()) {
    setSpotlightActive(!spotlightActive());
  }
}

// -------------------------------------------------------------------------------------------------
bool DbusControl::loadPreset(const std::string& preset)
{
  return m_settings && m_settings->loadPreset(preset);
}

// -------------------------------------------------------------------------------------------------
void DbusControl::loadNextPreset() { loadRelativePreset(1); }
void DbusControl::loadPreviousPreset() { loadRelativePreset(-1); }

// -------------------------------------------------------------------------------------------------
void DbusControl::loadRelativePreset(int offset)
{
  if (!m_settings) { return; }
  const auto names = m_settings->presets();
  if (names.empty()) { return; }

  const auto it = std::ranges::find(names, m_currentPreset);
  const auto size = static_cast<std::ptrdiff_t>(names.size());
  const auto current = (it == names.end()) ? std::ptrdiff_t{-1} : std::distance(names.begin(), it);

  std::ptrdiff_t target = 0;
  if (offset < 0) {
    target = (current <= 0) ? size - 1 : current - 1;
  } else {
    target = (current < 0 || current == size - 1) ? 0 : current + 1;
  }
  loadPreset(names[static_cast<size_t>(target)]);
}

// -------------------------------------------------------------------------------------------------
void DbusControl::setCurrentPreset(const std::string& preset)
{
  if (m_currentPreset == preset) { return; }
  m_currentPreset = preset;
  emitPropertiesChanged({"CurrentPreset"});
  currentPresetChanged.emit(m_currentPreset);
}

// -------------------------------------------------------------------------------------------------
Glib::VariantBase DbusControl::propertyValue(const Glib::ustring& name) const
{
  if (name == "TrayVisible") { return Glib::Variant<bool>::create(m_trayVisible); }
  if (name == "OverlayEnabled") { return Glib::Variant<bool>::create(overlayEnabled()); }
  if (name == "SpotlightActive") { return Glib::Variant<bool>::create(spotlightActive()); }
  if (name == "ConnectedDevices") {
    return Glib::Variant<std::vector<Glib::ustring>>::create(connectedDevices());
  }
  if (name == "ConnectedDeviceBatteryLevels") {
    return Glib::Variant<std::vector<int>>::create(connectedDeviceBatteryLevels());
  }
  if (name == "ConnectedDeviceBatteryStatuses") {
    return Glib::Variant<std::vector<Glib::ustring>>::create(connectedDeviceBatteryStatuses());
  }
  if (name == "Presets") { return Glib::Variant<std::vector<Glib::ustring>>::create(presets()); }
  if (name == "CurrentPreset") { return Glib::Variant<Glib::ustring>::create(m_currentPreset); }

  const bool hasTimer = m_presentationTimer != nullptr;
  if (name == "TimerEnabled") {
    return Glib::Variant<bool>::create(hasTimer && m_presentationTimer->enabled());
  }
  if (name == "TimerState") {
    return Glib::Variant<Glib::ustring>::create(hasTimer ? m_presentationTimer->stateName() : "idle");
  }
  if (name == "TimerDurationSeconds") {
    return Glib::Variant<int>::create(hasTimer ? m_presentationTimer->durationSeconds() : 0);
  }
  if (name == "TimerRemainingSeconds") {
    return Glib::Variant<int>::create(hasTimer ? m_presentationTimer->remainingSeconds() : 0);
  }
  return {};
}

// -------------------------------------------------------------------------------------------------
void DbusControl::onGetProperty(Glib::VariantBase& property,
                                const Glib::RefPtr<Gio::DBus::Connection>& /* connection */,
                                const Glib::ustring& /* sender */,
                                const Glib::ustring& /* objectPath */,
                                const Glib::ustring& /* interfaceName */,
                                const Glib::ustring& propertyName)
{
  property = propertyValue(propertyName);
  if (!property.gobj()) {
    throw Gio::DBus::Error(Gio::DBus::Error::UNKNOWN_PROPERTY,
                           "Unknown property " + propertyName);
  }
}

// -------------------------------------------------------------------------------------------------
void DbusControl::onMethodCall(const Glib::RefPtr<Gio::DBus::Connection>& /* connection */,
                               const Glib::ustring& sender,
                               const Glib::ustring& /* objectPath */,
                               const Glib::ustring& /* interfaceName */,
                               const Glib::ustring& methodName,
                               const Glib::VariantContainerBase& parameters,
                               const Glib::RefPtr<Gio::DBus::MethodInvocation>& invocation)
{
  log::debug(Category::Command, "D-Bus call {} from {}", methodName.raw(), sender.raw());

  if (!m_settings || !m_spotlight || !m_presentationTimer) {
    invocation->return_error(Gio::DBus::Error(Gio::DBus::Error::FAILED,
                                              "Projecteur is still starting up."));
    return;
  }

  auto* params = const_cast<GVariant*>(parameters.gobj());
  const auto boolArg = [params]() {
    gboolean value = FALSE;
    g_variant_get(params, "(b)", &value);
    return value != FALSE;
  };

  if (methodName == "SetOverlayEnabled") {
    m_settings->setOverlayDisabled(!boolArg());
  }
  else if (methodName == "SetSpotlightActive") {
    setSpotlightActive(boolArg());
  }
  else if (methodName == "LoadPreset") {
    const gchar* preset = nullptr;
    g_variant_get(params, "(&s)", &preset);
    const bool loaded = loadPreset(preset ? preset : "");
    invocation->return_value(Glib::VariantContainerBase::create_tuple(Glib::Variant<bool>::create(loaded)));
    return;
  }
  else if (methodName == "SetTimerEnabled") {
    m_presentationTimer->setEnabled(boolArg());
  }
  else if (methodName == "StartTimer") {
    m_presentationTimer->start();
  }
  else if (methodName == "RestartTimer") {
    m_presentationTimer->restart();
  }
  else if (methodName == "ResetTimer") {
    m_presentationTimer->reset();
  }
  else if (methodName == "SetTimerDurationSeconds") {
    gint32 seconds = 0;
    g_variant_get(params, "(i)", &seconds);
    m_presentationTimer->setDurationSeconds(seconds);
  }
  else if (methodName == "ShowPreferences") {
    if (m_callbacks.showPreferences) { m_callbacks.showPreferences(); }
  }
  else if (methodName == "ShowAbout") {
    if (m_callbacks.showAbout) { m_callbacks.showAbout(); }
  }
  else if (methodName == "ApplyCommands") {
    gsize length = 0;
    GVariant* commandsVariant = g_variant_get_child_value(params, 0);
    const gchar** strv = g_variant_get_strv(commandsVariant, &length);
    std::vector<std::string> commands(strv, strv + length);
    g_free(strv);
    g_variant_unref(commandsVariant);
    if (m_callbacks.applyCommands) { m_callbacks.applyCommands(commands); }
  }
  else if (methodName == "Quit") {
    invocation->return_value(emptyTuple());
    if (m_callbacks.quit) { m_callbacks.quit(); }
    return;
  }
  else {
    invocation->return_error(Gio::DBus::Error(Gio::DBus::Error::UNKNOWN_METHOD,
                                              "Unknown method " + methodName));
    return;
  }

  invocation->return_value(emptyTuple());
}

// -------------------------------------------------------------------------------------------------
void DbusControl::emitSignal(const char* name, const Glib::VariantBase& value)
{
  if (!m_connection || m_registrationId == 0) { return; }
  try {
    m_connection->emit_signal(ObjectPath, InterfaceName, name, {},
                              Glib::VariantContainerBase::create_tuple(value));
  } catch (const Glib::Error& e) {
    log::warning(Category::Command, "Could not emit D-Bus signal {}: {}", name, e.what());
  }
}

// -------------------------------------------------------------------------------------------------
void DbusControl::emitPropertiesChanged(std::initializer_list<const char*> properties)
{
  if (!m_connection || m_registrationId == 0) { return; }

  GVariantBuilder changed;
  g_variant_builder_init(&changed, G_VARIANT_TYPE_VARDICT);
  for (const auto* property : properties) {
    const auto value = propertyValue(property);
    if (!value.gobj()) { continue; }
    g_variant_builder_add(&changed, "{sv}", property, const_cast<GVariant*>(value.gobj()));
    if (const auto it = changeSignals().find(property); it != changeSignals().end()) {
      emitSignal(it->second, value);
    }
  }

  try {
    m_connection->emit_signal(
      ObjectPath, "org.freedesktop.DBus.Properties", "PropertiesChanged", {},
      Glib::VariantContainerBase(g_variant_new("(sa{sv}as)", InterfaceName, &changed, nullptr)));
  } catch (const Glib::Error& e) {
    log::warning(Category::Command, "Could not emit PropertiesChanged: {}", e.what());
  }
}

// -------------------------------------------------------------------------------------------------
void DbusControl::emitBatteryPropertiesChanged()
{
  emitPropertiesChanged({"ConnectedDeviceBatteryLevels", "ConnectedDeviceBatteryStatuses"});
}

// -------------------------------------------------------------------------------------------------
void DbusControl::requestBatteryUpdates()
{
  if (!m_spotlight) { return; }
  for (const auto& device : m_spotlight->connectedDevices()) {
    forEachHidppConnection(*m_spotlight, device.id, [](SubHidppConnection& hidpp) {
      if (hidpp.hasFlags(DeviceFlag::ReportBattery)) { hidpp.triggerBatteryInfoUpdate(); }
      return false;
    });
  }
}

// -------------------------------------------------------------------------------------------------
void DbusControl::watchBatteryConnection(const DeviceId& id, const std::string& path)
{
  const auto connection = m_spotlight->deviceConnection(id);
  if (!connection) { return; }
  auto* hidpp = dynamic_cast<SubHidppConnection*>(connection->subDevice(path).get());
  if (!hidpp || m_watchedBatteryPaths.contains(path)) { return; }
  m_watchedBatteryPaths.insert(path);

  const auto deviceName = connection->deviceName();

  // The signals belong to the connection object: they disappear together with it.
  hidpp->batteryInfoChanged.connect(sigc::track_object(
    [this, deviceName](const hidpp::BatteryInfo& info) {
      emitBatteryPropertiesChanged();
      batteryStateChanged.emit(deviceName, info.currentLevel, batteryStatusName(info.status));
    }, *this));

  hidpp->featureSetInitialized.connect(sigc::track_object([this, hidpp, deviceName]() {
    emitBatteryPropertiesChanged();
    const auto& info = hidpp->batteryInfo();
    if (info.status != hidpp::BatteryStatus::Uninitialized) {
      batteryStateChanged.emit(deviceName, info.currentLevel, batteryStatusName(info.status));
    }
    if (hidpp->hasFlags(DeviceFlag::ReportBattery)) {
      hidpp->triggerBatteryInfoUpdate();
    }
  }, *this));

  if (hidpp->hasFlags(DeviceFlag::ReportBattery)) {
    hidpp->triggerBatteryInfoUpdate();
  }
}

} // namespace projecteur
