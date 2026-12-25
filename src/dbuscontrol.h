// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "timer.h"

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <giomm/dbusconnection.h>
#include <giomm/dbusintrospection.h>
#include <giomm/dbusinterfacevtable.h>
#include <sigc++/sigc++.h>

namespace projecteur {

class PresentationTimer;
class Settings;
class Spotlight;
struct DeviceId;

/// The org.projecteur.Projecteur D-Bus interface (see data/org.projecteur.Projecteur.xml),
/// used by the GNOME Shell extension and scripts.
///
/// The object is registered on the application's D-Bus connection while the application is
/// registering (before the bus name is acquired) and attached to the application components
/// once they are created in the startup phase.
class DbusControl : public sigc::trackable
{
public:
  static constexpr const char* ObjectPath = "/org/projecteur/Projecteur/Control";
  static constexpr const char* InterfaceName = "org.projecteur.Projecteur";

  /// Application level operations the control object forwards.
  struct Callbacks {
    std::function<void()> showPreferences;
    std::function<void()> showAbout;
    std::function<void(const std::vector<std::string>&)> applyCommands;
    std::function<void()> quit;
  };

  DbusControl(Callbacks callbacks, bool trayVisible);
  ~DbusControl();

  DbusControl(const DbusControl&) = delete;
  DbusControl& operator=(const DbusControl&) = delete;

  /// Export the object on `connection`. Returns false on failure.
  bool registerObject(const Glib::RefPtr<Gio::DBus::Connection>& connection);
  void unregisterObject();

  /// Connect to the application components. Until then method calls fail with an error.
  void attach(Settings& settings, Spotlight& spotlight, PresentationTimer& presentationTimer);
  /// Forget the application components (before they are destroyed at shutdown).
  void detach();

  // --- properties
  [[nodiscard]] bool overlayEnabled() const;
  [[nodiscard]] bool spotlightActive() const;
  [[nodiscard]] std::vector<Glib::ustring> connectedDevices() const;
  [[nodiscard]] std::vector<int> connectedDeviceBatteryLevels() const;
  [[nodiscard]] std::vector<Glib::ustring> connectedDeviceBatteryStatuses() const;
  [[nodiscard]] std::vector<Glib::ustring> presets() const;
  [[nodiscard]] const std::string& currentPreset() const { return m_currentPreset; }

  // --- actions
  void setSpotlightActive(bool active);
  void toggleSpotlight();
  bool loadPreset(const std::string& preset);
  void loadNextPreset();
  void loadPreviousPreset();

  sigc::signal<void(const std::string&)> currentPresetChanged;
  /// (device name, battery level, battery status name) - used for battery notifications.
  sigc::signal<void(const std::string&, int, const std::string&)> batteryStateChanged;

private:
  void onMethodCall(const Glib::RefPtr<Gio::DBus::Connection>& connection,
                    const Glib::ustring& sender, const Glib::ustring& objectPath,
                    const Glib::ustring& interfaceName, const Glib::ustring& methodName,
                    const Glib::VariantContainerBase& parameters,
                    const Glib::RefPtr<Gio::DBus::MethodInvocation>& invocation);
  void onGetProperty(Glib::VariantBase& property,
                     const Glib::RefPtr<Gio::DBus::Connection>& connection,
                     const Glib::ustring& sender, const Glib::ustring& objectPath,
                     const Glib::ustring& interfaceName, const Glib::ustring& propertyName);
  [[nodiscard]] Glib::VariantBase propertyValue(const Glib::ustring& name) const;

  void emitPropertiesChanged(std::initializer_list<const char*> properties);
  void emitSignal(const char* name, const Glib::VariantBase& value);
  void emitBatteryPropertiesChanged();
  void requestBatteryUpdates();
  void watchBatteryConnection(const DeviceId& id, const std::string& path);
  void loadRelativePreset(int offset);
  void setCurrentPreset(const std::string& preset);

  Callbacks m_callbacks;
  const bool m_trayVisible;
  Settings* m_settings = nullptr;
  Spotlight* m_spotlight = nullptr;
  PresentationTimer* m_presentationTimer = nullptr;

  Glib::RefPtr<Gio::DBus::Connection> m_connection;
  Glib::RefPtr<Gio::DBus::NodeInfo> m_introspection;
  /// giomm passes a pointer to the vtable to GDBus: it must live as long as the registration.
  std::unique_ptr<Gio::DBus::InterfaceVTable> m_vtable;
  guint m_registrationId = 0;

  std::string m_currentPreset;
  std::set<std::string> m_watchedBatteryPaths; ///< HID++ sub-device paths
  std::vector<sigc::scoped_connection> m_attachedConnections;
  Timer m_batteryTimer;
};

} // namespace projecteur
