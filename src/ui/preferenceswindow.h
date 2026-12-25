// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <string>
#include <vector>

#include <adwaita.h>
#include <giomm/dbusconnection.h>
#include <gtkmm/applicationwindow.h>

namespace projecteur {
class Application;
class PresentationTimer;
class Settings;
class Spotlight;
} // namespace projecteur

namespace projecteur::ui {

/// The Projecteur preferences window (GTK 4 / libadwaita).
class PreferencesWindow : public Gtk::ApplicationWindow
{
public:
  PreferencesWindow(Application& application, Settings& settings, Spotlight& spotlight,
                    PresentationTimer& presentationTimer, bool minimizeOnly);
  ~PreferencesWindow() override;

private:
  GtkWidget* createSpotlightPage();
  GtkWidget* createGeneralPage();
  GtkWidget* createPresetsGroup();
  GtkWidget* createShapeGroup();
  GtkWidget* createEffectsGroup();
  void updateShapeRows();
  void updatePresetRow();
  void updateTimerRow();
  void updateShortcutRow();
  void savePresetDialog();
  void checkExtensionState();
  void enableExtension();
  void setExtensionState(int state, bool installed);

  Application& m_application;
  Settings& m_settings;
  Spotlight& m_spotlight;
  PresentationTimer& m_presentationTimer;

  AdwBanner* m_extensionBanner = nullptr;
  AdwActionRow* m_extensionRow = nullptr;
  GtkWidget* m_extensionButton = nullptr;
  AdwSwitchRow* m_testRow = nullptr;
  AdwComboRow* m_presetRow = nullptr;
  GtkStringList* m_presetNames = nullptr;
  GtkWidget* m_deletePresetButton = nullptr;
  std::vector<std::string> m_presets;
  bool m_updatingPresets = false;
  GtkWidget* m_rotationRow = nullptr;
  std::vector<std::pair<std::string, GtkWidget*>> m_shapeParameterRows; ///< shape name -> row
  AdwActionRow* m_timerRow = nullptr;
  AdwActionRow* m_shortcutRow = nullptr;

  Glib::RefPtr<Gio::DBus::Connection> m_sessionBus;
  guint m_extensionSignal = 0;
  std::vector<sigc::scoped_connection> m_connections;
};

} // namespace projecteur::ui
