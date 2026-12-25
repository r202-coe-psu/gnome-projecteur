// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "application.h"

#include "dbuscontrol.h"
#include "device-command-helper.h"
#include "i18n.h"
#include "log.h"
#include "presentationtimer.h"
#include "projecteur-GitVersion.h"
#include "settings.h"
#include "spotlight.h"
#include "ui/preferenceswindow.h"

#include <algorithm>
#include <charconv>
#include <optional>
#include <print>
#include <ranges>

#include <adwaita.h>
#include <giomm/notification.h>
#include <giomm/settingsschemasource.h>
#include <glibmm/miscutils.h>
#include <giomm/simpleaction.h>
#include <giomm/themedicon.h>

#ifndef PROJECTEUR_APPLICATION_ID
#define PROJECTEUR_APPLICATION_ID "org.projecteur.Projecteur"
#endif

namespace projecteur {
namespace {
  using log::Category;

  // -----------------------------------------------------------------------------------------------
  std::string toLower(std::string_view s)
  {
    std::string result(s);
    std::ranges::transform(result, result.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
  }

  // -----------------------------------------------------------------------------------------------
  std::string trimmed(std::string_view s)
  {
    constexpr std::string_view ws = " \t\r\n";
    const auto first = s.find_first_not_of(ws);
    if (first == std::string_view::npos) { return {}; }
    return std::string(s.substr(first, s.find_last_not_of(ws) - first + 1));
  }

  // -----------------------------------------------------------------------------------------------
  std::optional<int> parseInt(std::string_view s)
  {
    while (!s.empty() && (s.front() == ' ' || s.front() == '+')) { s.remove_prefix(1); }
    int value = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (ec != std::errc() || ptr == s.data()) { return std::nullopt; }
    return value;
  }
} // namespace

// -------------------------------------------------------------------------------------------------
Glib::RefPtr<Application> Application::create()
{
  return Glib::make_refptr_for_instance<Application>(new Application());
}

// -------------------------------------------------------------------------------------------------
Application::Application()
  : Gtk::Application(PROJECTEUR_APPLICATION_ID, Gio::Application::Flags::HANDLES_COMMAND_LINE)
{
  Glib::set_application_name(_("Projecteur"));
  cli::addOptions(*this);
  signal_handle_local_options().connect(sigc::mem_fun(*this, &Application::onHandleLocalOptions),
                                        false);
}

// -------------------------------------------------------------------------------------------------
Application::~Application() = default;

// -------------------------------------------------------------------------------------------------
int Application::onHandleLocalOptions(const Glib::RefPtr<Glib::VariantDict>& options)
{
  if (const auto exitCode = cli::handleLocalOptions(options, m_options)) {
    return *exitCode;
  }

  // Fail early (before registering on the bus) if the settings schema is missing.
  if (const auto source = Gio::SettingsSchemaSource::get_default();
      !source || !source->lookup(Settings::SchemaId, true)) {
    std::println(stderr, "{}",
                 i18n("The GSettings schema '{}' is not installed. Install Projecteur, or run it "
                      "from the build directory with GSETTINGS_SCHEMA_DIR=<build>/data.",
                      Settings::SchemaId));
    return 1;
  }
  return -1; // continue: register and forward the command line to the primary instance
}

// -------------------------------------------------------------------------------------------------
bool Application::dbus_register_vfunc(const Glib::RefPtr<Gio::DBus::Connection>& connection,
                                      const Glib::ustring& objectPath)
{
  if (!Gtk::Application::dbus_register_vfunc(connection, objectPath)) { return false; }

  // Called before the bus name is acquired, also in instances that turn out to be remote
  // (dbus_unregister_vfunc() follows then). Registering here means no method call can arrive
  // for an object that is not exported yet.
  m_control = std::make_unique<DbusControl>(
    DbusControl::Callbacks{
      .showPreferences = [this]() { showPreferences(true); },
      .showAbout = [this]() { showAbout(); },
      .applyCommands = [this](const std::vector<std::string>& commands) { applyCommands(commands); },
      .quit = [this]() { quit(); },
    },
    !m_options.hideSysTrayIcon);
  m_control->registerObject(connection);
  return true;
}

// -------------------------------------------------------------------------------------------------
void Application::dbus_unregister_vfunc(const Glib::RefPtr<Gio::DBus::Connection>& connection,
                                        const Glib::ustring& objectPath)
{
  m_control.reset();
  Gtk::Application::dbus_unregister_vfunc(connection, objectPath);
}

// -------------------------------------------------------------------------------------------------
void Application::on_startup()
{
  Gtk::Application::on_startup();
  adw_init();

  // Keep running in the background without windows; the panel menu of the GNOME Shell
  // extension and the D-Bus interface are the main entry points.
  hold();

  try {
    m_settings = m_options.configFile.empty() ? std::make_unique<Settings>()
                                              : std::make_unique<Settings>(m_options.configFile);
  }
  catch (const std::exception& e) {
    log::error(Category::Main, "{}", e.what());
    std::println(stderr, "{}", e.what());
    release();
    quit();
    return;
  }

  m_spotlight = std::make_unique<Spotlight>(
    Spotlight::Options{m_options.enableUInput, m_options.additionalDevices}, *m_settings);
  m_deviceCommandHelper = std::make_unique<DeviceCommandHelper>(*m_spotlight);
  m_presentationTimer =
    std::make_unique<PresentationTimer>(*m_settings, *m_spotlight, *m_deviceCommandHelper);

  m_settings->setOverlayDisabled(m_options.disableOverlay);

  if (m_control) {
    m_control->attach(*m_settings, *m_spotlight, *m_presentationTimer);
  } else {
    log::error(Category::Main, "Could not register the Projecteur D-Bus control object.");
  }

  setupActions();
  setupNotifications();

  log::debug(Category::Main, "Started Projecteur {} (desktop: {}, session: {})", version_string(),
             Glib::getenv("XDG_CURRENT_DESKTOP"), Glib::getenv("XDG_SESSION_TYPE"));
}

// -------------------------------------------------------------------------------------------------
void Application::on_shutdown()
{
  if (m_spotlight) { m_spotlight->setSpotActive(false); }
  m_preferences.reset();
  if (m_control) {
    m_control->unregisterObject();
    m_control->detach();
  }
  m_presentationTimer.reset();
  m_deviceCommandHelper.reset();
  m_spotlight.reset();   // ungrabs all devices
  m_settings.reset();
  Gtk::Application::on_shutdown();
}

// -------------------------------------------------------------------------------------------------
void Application::on_activate()
{
  // org.freedesktop.Application.Activate, e.g. launching Projecteur from the app grid.
  showPreferences(true);
}

// -------------------------------------------------------------------------------------------------
int Application::on_command_line(const Glib::RefPtr<Gio::ApplicationCommandLine>& commandLine)
{
  if (!initialized()) { return 1; }

  const auto options = commandLine->get_options_dict();
  if (const auto commands = cli::commands(options); !commands.empty()) {
    applyCommands(commands);
    return 0;
  }

  if (options->contains("show-dialog")) {
    showPreferences(true);
  } else if (!commandLine->is_remote() && m_options.dialogMinimizeOnly) {
    showPreferences(true);
    if (m_preferences) { m_preferences->minimize(); }
  }
  return 0;
}

// -------------------------------------------------------------------------------------------------
void Application::setupActions()
{
  const auto addAction = [this](const char* name, auto callback) {
    add_action(name, std::move(callback));
  };

  addAction("preferences", [this]() { showPreferences(true); });
  addAction("about", [this]() { showAbout(); });
  addAction("quit", [this]() { quit(); });
  addAction("toggle-spotlight", [this]() { m_control->toggleSpotlight(); });
  addAction("start-timer", [this]() { m_presentationTimer->start(); });
  addAction("restart-timer", [this]() { m_presentationTimer->restart(); });
  addAction("reset-timer", [this]() { m_presentationTimer->reset(); });
  addAction("next-preset", [this]() { m_control->loadNextPreset(); });
  addAction("previous-preset", [this]() { m_control->loadPreviousPreset(); });

  set_accel_for_action("app.quit", "<Control>q");
}

// -------------------------------------------------------------------------------------------------
void Application::sendNotification(const std::string& id, const std::string& title,
                                   const std::string& body, const std::string& iconName)
{
  auto notification = Gio::Notification::create(title);
  notification->set_body(body);
  notification->set_icon(Gio::ThemedIcon::create(iconName));
  send_notification(id, notification);
}

// -------------------------------------------------------------------------------------------------
void Application::setupNotifications()
{
  m_presentationTimer->stateChanged.connect([this](PresentationTimer::State state) {
    if (state == PresentationTimer::State::Completed) {
      sendNotification("presentation-timer-finished", _("Presentation timer finished"),
                       _("The configured presentation time has elapsed."), "alarm-symbolic");
    }
  });

  m_spotlight->deviceConnected.connect([this](const DeviceId&, const std::string& name) {
    sendNotification("presenter-connected", _("Presenter connected"),
                     i18n("{} is ready.", name), "input-mouse-symbolic");
  });

  m_spotlight->deviceDisconnected.connect([this](const DeviceId&, const std::string& name) {
    m_batteryWarnings.erase(name);
    sendNotification("presenter-disconnected", _("Presenter disconnected"),
                     i18n("{} is no longer available.", name), "input-mouse-symbolic");
  });

  m_spotlight->deviceAccessError.connect([this](const std::string& name, const std::string& path) {
    if (!m_inaccessiblePaths.insert(path).second) { return; }
    sendNotification(
      "device-access-error", _("Presenter access failed"),
      i18n("{} cannot access {}. Check the installed udev rules and device permissions.", name, path),
      "dialog-warning-symbolic");
  });

  m_spotlight->subDeviceConnected.connect(
    [this](const DeviceId&, const std::string&, const std::string& path) {
      m_inaccessiblePaths.erase(path);
    });

  m_control->batteryStateChanged.connect(
    [this](const std::string& name, int level, const std::string& status) {
      std::string warningKey;
      std::string title;
      std::string text;
      std::string iconName;

      if (status == "invalid-battery" || status == "thermal-error" || status == "charging-error") {
        warningKey = "error:" + status;
        title = _("Presenter battery problem");
        text = i18n("{} reported a battery error: {}.", name, status);
        iconName = "dialog-warning-symbolic";
      } else if (level >= 0 && level <= 20 && status == "discharging") {
        warningKey = "low";
        title = _("Presenter battery low");
        text = i18n("{} has {}% battery remaining.", name, level);
        iconName = "battery-level-20-symbolic";
      }

      if (warningKey.empty()) {
        m_batteryWarnings.erase(name);
        return;
      }
      if (const auto it = m_batteryWarnings.find(name);
          it != m_batteryWarnings.end() && it->second == warningKey) {
        return;
      }
      m_batteryWarnings.insert_or_assign(name, warningKey);
      sendNotification("presenter-battery", title, text, iconName);
    });
}

// -------------------------------------------------------------------------------------------------
void Application::showPreferences(bool show)
{
  if (!initialized()) { return; }

  if (!show) {
    if (m_preferences) { m_preferences->set_visible(false); }
    return;
  }

  if (!m_preferences) {
    m_preferences = std::make_unique<ui::PreferencesWindow>(
      *this, *m_settings, *m_spotlight, *m_presentationTimer, m_options.dialogMinimizeOnly);
    add_window(*m_preferences);
  }
  m_preferences->present();
}

// -------------------------------------------------------------------------------------------------
void Application::showAbout()
{
  AdwDialog* about = adw_about_dialog_new();
  auto* dialog = ADW_ABOUT_DIALOG(about);
  adw_about_dialog_set_application_name(dialog, _("Projecteur"));
  adw_about_dialog_set_application_icon(dialog, PROJECTEUR_APPLICATION_ID);
  adw_about_dialog_set_version(dialog, version_string());
  adw_about_dialog_set_developer_name(dialog, "Guillaume Binet, Jahn Fuchs");
  adw_about_dialog_set_website(dialog, "https://github.com/gbin/Projecteur");
  adw_about_dialog_set_issue_url(dialog, "https://github.com/gbin/Projecteur/issues");
  adw_about_dialog_set_license_type(dialog, GTK_LICENSE_MIT_X11);
  adw_about_dialog_set_copyright(dialog, "© 2018–2021 Jahn Fuchs\n© 2026 Guillaume Binet and Projecteur contributors");
  adw_about_dialog_set_comments(
    dialog, _("A virtual laser pointer and live magnifier for presentations with Logitech "
              "Spotlight and other presenter devices."));

  const char* developers[] = {
    "Guillaume Binet (maintainer)", "Jahn Fuchs (original author)", nullptr};
  adw_about_dialog_set_developers(dialog, developers);

  const char* contributors[] = {
    "Ricardo Jesus https://github.com/rj-jesus",
    "Mayank Suman https://github.com/mayanksuman",
    "Tiziano Müller https://github.com/dev-zero",
    "Torsten Maehne https://github.com/maehne",
    "TBK https://github.com/TBK",
    "Louie Lu https://github.com/mlouielu",
    "fmuelle4711 https://github.com/fmuelle4711",
    "Deniz Bahadir https://github.com/Bagira80",
    "Tomáš Chvátal https://github.com/scarabeusiv",
    "Brandon Johnson https://github.com/dbrandonjohnson",
    "Stuart Prescott https://github.com/llimeht",
    "Crista Renouard https://github.com/Lumnicence",
    "freddii https://github.com/freddii",
    "Matthias Blümel https://github.com/Blaimi",
    "Grzegorz Szymaszek https://github.com/gszy",
    "TheAssassin https://github.com/TheAssassin",
    nullptr};
  adw_about_dialog_add_credit_section(dialog, _("Contributors"), contributors);

  GtkWidget* parent = (m_preferences && m_preferences->get_visible())
                        ? GTK_WIDGET(m_preferences->gobj()) : nullptr;
  adw_dialog_present(about, parent);
}

// -------------------------------------------------------------------------------------------------
void Application::applyCommands(const std::vector<std::string>& commands)
{
  if (!initialized()) { return; }
  for (const auto& command : commands) {
    if (const auto t = trimmed(command); !t.empty()) { applyCommand(t); }
  }
}

// -------------------------------------------------------------------------------------------------
void Application::applyCommand(std::string_view command)
{
  const auto eq = command.find('=');
  const auto cmdKey = trimmed(command.substr(0, eq));
  const auto cmdValue = (eq == std::string_view::npos) ? std::string{}
                                                       : trimmed(command.substr(eq + 1));

  if (cmdKey == "quit")
  {
    log::debug(Category::Command, "Received quit command.");
    quit();
  }
  else if (cmdKey == "vibrate") // with args intensity (0-255), length (0-10)
  {
    std::vector<std::string> args;
    for (const auto part : std::string_view(cmdValue) | std::views::split(',')) {
      if (auto arg = trimmed(std::string_view(part.begin(), part.end())); !arg.empty()) {
        args.push_back(std::move(arg));
      }
    }
    const auto intensity = static_cast<uint8_t>(
      std::clamp(args.size() >= 1 ? parseInt(args[0]).value_or(128) : 128, 0, 255));
    const auto length = static_cast<uint8_t>(
      std::clamp(args.size() >= 2 ? parseInt(args[1]).value_or(0) : 0, 0, 10));

    log::debug(Category::Command, "Received command vibrate = intensity:{}, length:{}", intensity,
               length);
    m_deviceCommandHelper->sendVibrateCommand(intensity, length);
  }
  else if (cmdKey == "spot.size.adjust")
  {
    if (const auto sizeAdjust = parseInt(cmdValue)) {
      log::debug(Category::Command, "Received command spot.size.adjust = {:+}", *sizeAdjust);
      m_settings->setSpotSize(m_settings->spotSize() + *sizeAdjust);
    } else {
      log::debug(Category::Command, "Received invalid value for command spot.size.adjust");
    }
  }
  else if (cmdKey == "spot")
  {
    const auto value = toLower(cmdValue);
    if (value.empty()) {
      log::debug(Category::Command, "Received empty command value for command spot");
    } else if (value == "toggle") {
      m_spotlight->setSpotActive(!m_spotlight->spotActive());
    } else {
      const bool active = (value == "on" || value == "1" || value == "true");
      log::debug(Category::Command, "Received command spot = {}", active);
      m_spotlight->setSpotActive(active);
    }
  }
  else if (cmdKey == "settings" || cmdKey == "preferences")
  {
    const auto value = toLower(cmdValue);
    const bool show = !(value == "hide" || value == "0");
    log::debug(Category::Command, "Received command settings = {}", show);
    showPreferences(show);
  }
  else if (cmdKey == "preset")
  {
    log::debug(Category::Command, "Received command preset = {}", cmdValue);
    if (!cmdValue.empty()) { m_settings->loadPreset(cmdValue); }
  }
  else if (!cmdValue.empty())
  {
    if (m_settings->setStringProperty(cmdKey, cmdValue)) {
      log::debug(Category::Command, "Received command '{}'='{}'", cmdKey, cmdValue);
    } else {
      log::warning(Category::Command, "Received unknown command key ({})", cmdKey);
    }
  }
}

} // namespace projecteur
