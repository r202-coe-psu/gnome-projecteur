// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "ui/devicespage.h"

#include "device-hidpp.h"
#include "device.h"
#include "i18n.h"
#include "settings.h"
#include "spotlight.h"
#include "ui/inputmappingeditor.h"

#include <cmath>
#include <ranges>

#include <glibmm/main.h>
#include <gtkmm/button.h>
#include <gtkmm/scrolledwindow.h>

namespace projecteur::ui {
namespace {
  using namespace std::chrono_literals;

  // -----------------------------------------------------------------------------------------------
  GtkWidget* makeInfoRow(const std::string& title, const std::string& value)
  {
    GtkWidget* row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title.c_str());
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), value.c_str());
    adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(row), TRUE);
    gtk_widget_add_css_class(row, "property");
    return row;
  }

  // -----------------------------------------------------------------------------------------------
  std::string batteryStatusText(hidpp::BatteryStatus status)
  {
    using BatteryStatus = hidpp::BatteryStatus;
    switch (status) {
    case BatteryStatus::Discharging: return _("Discharging");
    case BatteryStatus::Charging: return _("Charging");
    case BatteryStatus::AlmostFull: return _("Almost full");
    case BatteryStatus::Full: return _("Full");
    case BatteryStatus::SlowCharging: return _("Slow charging");
    case BatteryStatus::InvalidBattery: return _("Invalid battery");
    case BatteryStatus::ThermalError: return _("Thermal error");
    case BatteryStatus::ChargingError: return _("Charging error");
    case BatteryStatus::Uninitialized: return {};
    }
    return {};
  }

  // -----------------------------------------------------------------------------------------------
  /// First HID++ sub-device with the given flags.
  SubHidppConnection* hidppConnection(const DeviceConnection& connection, DeviceFlags flags)
  {
    for (const auto& sdc : connection.subDevices() | std::views::values) {
      if (auto* hidpp = dynamic_cast<SubHidppConnection*>(sdc.get()); hidpp && hidpp->hasFlags(flags)) {
        return hidpp;
      }
    }
    return nullptr;
  }
} // namespace

// -------------------------------------------------------------------------------------------------
DevicesPage::DevicesPage(Settings& settings, Spotlight& spotlight)
  : Gtk::Box(Gtk::Orientation::VERTICAL)
  , m_settings(settings)
  , m_spotlight(spotlight)
{
  m_stack = Gtk::make_managed<Gtk::Stack>();
  m_stack->set_vexpand(true);
  append(*m_stack);

  // --- empty state
  GtkWidget* status = adw_status_page_new();
  adw_status_page_set_icon_name(ADW_STATUS_PAGE(status), "input-mouse-symbolic");
  adw_status_page_set_title(ADW_STATUS_PAGE(status), _("No Presenter Connected"));
  adw_status_page_set_description(
    ADW_STATUS_PAGE(status),
    _("Connect a supported presenter. If it does not show up, run “projecteur --device-scan” in a "
      "terminal and check that the udev rules are installed."));
  m_stack->add(*Glib::wrap(status), "empty");

  // --- device view
  auto* scrolled = Gtk::make_managed<Gtk::ScrolledWindow>();
  scrolled->set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
  GtkWidget* clamp = adw_clamp_new();
  auto* column = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 24);
  column->set_margin_top(24);
  column->set_margin_bottom(24);
  column->set_margin_start(12);
  column->set_margin_end(12);
  adw_clamp_set_child(ADW_CLAMP(clamp), GTK_WIDGET(column->gobj()));
  scrolled->set_child(*Glib::wrap(clamp));
  m_stack->add(*scrolled, "device");

  GtkWidget* selectorGroup = adw_preferences_group_new();
  m_deviceNames = gtk_string_list_new(nullptr);
  m_deviceRow = ADW_COMBO_ROW(adw_combo_row_new());
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(m_deviceRow), _("Presenter"));
  adw_combo_row_set_model(m_deviceRow, G_LIST_MODEL(m_deviceNames));
  g_object_unref(m_deviceNames); // owned by the combo row
  g_signal_connect(m_deviceRow, "notify::selected", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer self) {
    auto* page = static_cast<DevicesPage*>(self);
    if (page->m_updatingDeviceList) { return; }
    const auto index = adw_combo_row_get_selected(page->m_deviceRow);
    if (index < page->m_deviceIds.size() && page->m_current != page->m_deviceIds[index]) {
      page->showDevice(page->m_deviceIds[index]);
    }
  }), this);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(selectorGroup), GTK_WIDGET(m_deviceRow));
  column->append(*Glib::wrap(selectorGroup));

  m_content = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 24);
  column->append(*m_content);

  // --- presentation timer feedback
  m_timerGroup = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(m_timerGroup), _("Presentation Timer Feedback"));
  adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(m_timerGroup),
    _("Vibrates this presenter when the presentation timer finishes. Set to 0% to disable."));
  column->append(*Glib::wrap(m_timerGroup));

  // --- details
  m_detailsGroup = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(m_detailsGroup), _("Details"));
  column->append(*Glib::wrap(m_detailsGroup));

  // --- follow device connections
  const auto onDeviceChange = [this](const DeviceId&, const std::string&) { updateDeviceList(); };
  m_spotlightConnections.emplace_back(m_spotlight.deviceConnected.connect(onDeviceChange));
  m_spotlightConnections.emplace_back(m_spotlight.deviceDisconnected.connect(onDeviceChange));
  m_spotlightConnections.emplace_back(m_spotlight.subDeviceConnected.connect(
    [this](const DeviceId& id, const std::string&, const std::string&) {
      if (m_current == id) {
        if (m_connection) { watchConnection(m_connection); }
        scheduleDetailsUpdate();
      }
    }));

  updateDeviceList();
}

// -------------------------------------------------------------------------------------------------
DevicesPage::~DevicesPage()
{
  m_detailsTimer.disconnect();
  m_deviceConnections.clear();
  m_spotlightConnections.clear();
  g_signal_handlers_disconnect_by_data(m_deviceRow, this);
}

// -------------------------------------------------------------------------------------------------
void DevicesPage::updateDeviceList()
{
  const auto devices = m_spotlight.connectedDevices();
  m_deviceIds.clear();

  std::vector<const char*> names;
  std::vector<std::string> storage;
  storage.reserve(devices.size());
  for (const auto& device : devices) {
    m_deviceIds.push_back(device.id);
    storage.push_back(device.name);
  }
  for (const auto& name : storage) { names.push_back(name.c_str()); }
  names.push_back(nullptr);

  m_updatingDeviceList = true;
  gtk_string_list_splice(m_deviceNames, 0, g_list_model_get_n_items(G_LIST_MODEL(m_deviceNames)),
                         names.data());
  m_updatingDeviceList = false;

  if (m_deviceIds.empty()) {
    showDevice(std::nullopt);
    return;
  }

  // Keep the current device selected if it is still connected
  const auto it = m_current ? std::ranges::find(m_deviceIds, *m_current) : m_deviceIds.end();
  const auto index = (it == m_deviceIds.end()) ? 0u
                                               : static_cast<guint>(std::distance(m_deviceIds.begin(), it));
  m_updatingDeviceList = true;
  adw_combo_row_set_selected(m_deviceRow, index);
  m_updatingDeviceList = false;
  gtk_widget_set_sensitive(GTK_WIDGET(m_deviceRow), m_deviceIds.size() > 1);

  if (m_current != m_deviceIds[index] || !m_connection) {
    showDevice(m_deviceIds[index]);
  }
}

// -------------------------------------------------------------------------------------------------
void DevicesPage::showDevice(std::optional<DeviceId> id)
{
  m_deviceConnections.clear();
  if (m_mappingEditor) {
    m_content->remove(*m_mappingEditor);
    m_mappingEditor = nullptr;
  }

  m_current = id;
  m_connection = id ? m_spotlight.deviceConnection(*id) : nullptr;
  if (!m_connection) {
    m_current.reset();
    m_stack->set_visible_child("empty");
    return;
  }

  m_mappingEditor = Gtk::make_managed<InputMappingEditor>(m_settings, m_connection);
  m_content->append(*m_mappingEditor);

  watchConnection(m_connection);
  updateTimerFeedbackGroup();
  updateDetails();
  m_stack->set_visible_child("device");
}

// -------------------------------------------------------------------------------------------------
void DevicesPage::watchConnection(const std::shared_ptr<DeviceConnection>& connection)
{
  m_deviceConnections.clear();

  m_deviceConnections.emplace_back(connection->subDeviceFlagsChanged.connect(
    [this](const DeviceId&, const std::string&) {
      updateTimerFeedbackGroup();
      scheduleDetailsUpdate();
    }));
  m_deviceConnections.emplace_back(connection->subDeviceDisconnected.connect(
    [this](const DeviceId&, const std::string&) { scheduleDetailsUpdate(); }));

  for (const auto& sdc : connection->subDevices() | std::views::values) {
    if (auto* hidpp = dynamic_cast<SubHidppConnection*>(sdc.get())) {
      m_deviceConnections.emplace_back(
        hidpp->batteryInfoChanged.connect([this](const hidpp::BatteryInfo&) { scheduleDetailsUpdate(); }));
      m_deviceConnections.emplace_back(hidpp->presenterStateChanged.connect(
        [this](SubHidppConnection::PresenterState) { scheduleDetailsUpdate(); }));
      m_deviceConnections.emplace_back(hidpp->receiverStateChanged.connect(
        [this](SubHidppConnection::ReceiverState) { scheduleDetailsUpdate(); }));
      if (hidpp->hasFlags(DeviceFlag::ReportBattery)) { hidpp->triggerBatteryInfoUpdate(); }
    }
  }
}

// -------------------------------------------------------------------------------------------------
void DevicesPage::updateTimerFeedbackGroup()
{
  for (auto* row : m_timerRows) { adw_preferences_group_remove(ADW_PREFERENCES_GROUP(m_timerGroup), row); }
  m_timerRows.clear();

  auto* hidpp = m_connection ? hidppConnection(*m_connection, DeviceFlag::Vibrate) : nullptr;
  gtk_widget_set_visible(m_timerGroup, hidpp != nullptr);
  if (!hidpp) { return; }

  const auto deviceId = m_connection->deviceId();
  GtkWidget* strengthRow = adw_spin_row_new_with_range(Settings::Ranges::hapticStrength.min,
                                                       Settings::Ranges::hapticStrength.max, 5);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(strengthRow), _("Completion Vibration Strength"));
  adw_action_row_set_subtitle(ADW_ACTION_ROW(strengthRow), _("Percent"));
  adw_spin_row_set_value(ADW_SPIN_ROW(strengthRow), m_settings.devicePresentationTimerHapticStrength(deviceId));
  g_signal_connect(strengthRow, "notify::value", G_CALLBACK(+[](GObject* row, GParamSpec*, gpointer self) {
    auto* page = static_cast<DevicesPage*>(self);
    if (!page->m_connection) { return; }
    page->m_settings.setDevicePresentationTimerHapticStrength(
      page->m_connection->deviceId(), static_cast<int>(adw_spin_row_get_value(ADW_SPIN_ROW(row))));
  }), this);

  auto* testButton = Gtk::make_managed<Gtk::Button>(_("Test"));
  testButton->set_valign(Gtk::Align::CENTER);
  testButton->set_tooltip_text(_("Vibrate the presenter with this strength"));
  testButton->signal_clicked().connect([this, strengthRow]() {
    if (!m_connection) { return; }
    if (auto* vibrating = hidppConnection(*m_connection, DeviceFlag::Vibrate)) {
      const auto strength = adw_spin_row_get_value(ADW_SPIN_ROW(strengthRow));
      const auto intensity = static_cast<uint8_t>(std::lround(strength * 255.0 / 100.0));
      vibrating->sendVibrateCommand(intensity, 0, [](HidppConnectionInterface::MsgResult, hidpp::Message&&) {});
    }
  });
  adw_action_row_add_suffix(ADW_ACTION_ROW(strengthRow), GTK_WIDGET(testButton->gobj()));

  adw_preferences_group_add(ADW_PREFERENCES_GROUP(m_timerGroup), strengthRow);
  m_timerRows.push_back(strengthRow);
}

// -------------------------------------------------------------------------------------------------
void DevicesPage::scheduleDetailsUpdate()
{
  if (m_detailsTimer.connected()) { return; }
  m_detailsTimer = Glib::signal_timeout().connect([this]() {
    updateDetails();
    return false;
  }, 150);
}

// -------------------------------------------------------------------------------------------------
void DevicesPage::updateDetails()
{
  for (auto* row : m_detailRows) { adw_preferences_group_remove(ADW_PREFERENCES_GROUP(m_detailsGroup), row); }
  m_detailRows.clear();
  if (!m_connection) { return; }

  const auto add = [this](const std::string& title, const std::string& value) {
    GtkWidget* row = makeInfoRow(title, value);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(m_detailsGroup), row);
    m_detailRows.push_back(row);
  };

  const auto& id = m_connection->deviceId();
  add(_("Name"), m_connection->deviceName());
  add(_("Vendor / Product ID"), std::format("{}:{}", formatHexId(id.vendorId), formatHexId(id.productId)));
  add(_("Bus"), toString(id.busType, false));
  if (!id.phys.empty()) { add(_("Physical Location"), id.phys); }

  for (const auto& [path, sdc] : m_connection->subDevices()) {
    if (!sdc) { continue; }
    std::string info = std::format("{}, {}", toString(sdc->type(), false), toString(sdc->mode(), false));
    if (sdc->isGrabbed()) { info += std::format(", {}", _("grabbed")); }
    info += "\n" + toString(sdc->flags(), ", ", false);
    add(path, info);
  }

  for (const auto& sdc : m_connection->subDevices() | std::views::values) {
    auto* hidpp = dynamic_cast<SubHidppConnection*>(sdc.get());
    if (!hidpp) { continue; }

    if (hidpp->hasFlags(DeviceFlag::ReportBattery)
        && hidpp->batteryInfo().status != hidpp::BatteryStatus::Uninitialized) {
      const auto& battery = hidpp->batteryInfo();
      add(_("Battery"), i18n("{}% ({})", battery.currentLevel, batteryStatusText(battery.status)));
    }

    std::string hidppInfo;
    if (hidpp->busType() == BusType::Usb) {
      hidppInfo += i18n("Receiver: {}", toString(hidpp->receiverState(), false)) + "\n";
    }
    const auto pv = hidpp->protocolVersion();
    hidppInfo += i18n("Presenter: {}", toString(hidpp->presenterState(), false)) + "\n";
    hidppInfo += i18n("Protocol version: {}.{}", pv.major, pv.minor);
    if (const auto& fw = hidpp->featureSet().mainFirmwareInfo(); fw.isValid()) {
      hidppInfo += "\n" + i18n("Firmware: {} {} (build {})", fw.firmwarePrefix(),
                               fw.firmwareVersion(), fw.firmwareBuild());
    }
    add(_("HID++"), hidppInfo);
  }
}

} // namespace projecteur::ui
