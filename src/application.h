// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "commandline.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <gtkmm/application.h>

namespace projecteur {

class DbusControl;
class DeviceCommandHelper;
class PresentationTimer;
class Settings;
class Spotlight;
namespace ui { class PreferencesWindow; }

/// The Projecteur application: a single instance GApplication (org.projecteur.Projecteur) that
/// keeps running in the background, owns the device handling and exposes it on D-Bus.
class Application : public Gtk::Application
{
public:
  static Glib::RefPtr<Application> create();
  ~Application() override;

  void applyCommands(const std::vector<std::string>& commands);
  void showPreferences(bool show = true);
  void showAbout();

  [[nodiscard]] Settings& settings() { return *m_settings; }
  [[nodiscard]] Spotlight& spotlight() { return *m_spotlight; }
  [[nodiscard]] PresentationTimer& presentationTimer() { return *m_presentationTimer; }
  [[nodiscard]] DeviceCommandHelper& deviceCommandHelper() { return *m_deviceCommandHelper; }
  [[nodiscard]] DbusControl& control() { return *m_control; }

protected:
  Application();

  void on_startup() override;
  void on_activate() override;
  int on_command_line(const Glib::RefPtr<Gio::ApplicationCommandLine>& commandLine) override;
  void on_shutdown() override;
  bool dbus_register_vfunc(const Glib::RefPtr<Gio::DBus::Connection>& connection,
                           const Glib::ustring& objectPath) override;
  void dbus_unregister_vfunc(const Glib::RefPtr<Gio::DBus::Connection>& connection,
                             const Glib::ustring& objectPath) override;

private:
  int onHandleLocalOptions(const Glib::RefPtr<Glib::VariantDict>& options);
  void applyCommand(std::string_view command);
  void setupActions();
  void setupNotifications();
  void sendNotification(const std::string& id, const std::string& title, const std::string& body,
                        const std::string& iconName);
  [[nodiscard]] bool initialized() const { return m_presentationTimer != nullptr; }

  cli::StartupOptions m_options;
  std::unique_ptr<DbusControl> m_control;
  std::unique_ptr<Settings> m_settings;
  std::unique_ptr<Spotlight> m_spotlight;
  std::unique_ptr<DeviceCommandHelper> m_deviceCommandHelper;
  std::unique_ptr<PresentationTimer> m_presentationTimer;
  std::unique_ptr<ui::PreferencesWindow> m_preferences;

  std::set<std::string> m_inaccessiblePaths;
  std::map<std::string, std::string> m_batteryWarnings; ///< device name -> warning key
};

} // namespace projecteur
