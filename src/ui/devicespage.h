// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "device-defs.h"

#include <memory>
#include <optional>
#include <vector>

#include <adwaita.h>
#include <gtkmm/box.h>
#include <gtkmm/stack.h>

namespace projecteur {
class DeviceConnection;
class Settings;
class Spotlight;
} // namespace projecteur

namespace projecteur::ui {

class InputMappingEditor;

/// Preferences page for connected presenters: button mapping, timer feedback and details.
class DevicesPage : public Gtk::Box
{
public:
  DevicesPage(Settings& settings, Spotlight& spotlight);
  ~DevicesPage() override;

private:
  void updateDeviceList();
  void showDevice(std::optional<DeviceId> id);
  void scheduleDetailsUpdate();
  void updateDetails();
  void updateTimerFeedbackGroup();
  void watchConnection(const std::shared_ptr<DeviceConnection>& connection);

  Settings& m_settings;
  Spotlight& m_spotlight;

  Gtk::Stack* m_stack = nullptr;
  Gtk::Box* m_content = nullptr;      ///< groups of the selected device
  AdwComboRow* m_deviceRow = nullptr;
  GtkStringList* m_deviceNames = nullptr;
  GtkWidget* m_timerGroup = nullptr;
  std::vector<GtkWidget*> m_timerRows;
  GtkWidget* m_detailsGroup = nullptr;
  std::vector<GtkWidget*> m_detailRows;
  InputMappingEditor* m_mappingEditor = nullptr;

  std::vector<DeviceId> m_deviceIds;
  std::optional<DeviceId> m_current;
  bool m_updatingDeviceList = false; ///< ignore selection changes while updating the model
  std::shared_ptr<DeviceConnection> m_connection;

  std::vector<sigc::scoped_connection> m_spotlightConnections;
  std::vector<sigc::scoped_connection> m_deviceConnections;
  sigc::scoped_connection m_detailsTimer;
};

} // namespace projecteur::ui
