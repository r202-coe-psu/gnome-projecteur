// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "ui/preferenceswindow.h"

#include "application.h"
#include "dbuscontrol.h"
#include "i18n.h"
#include "presentationtimer.h"
#include "settings.h"
#include "spotlight.h"
#include "ui/devicespage.h"
#include "ui/settingsbinding.h"
#include "ui/shortcutdialog.h"

#include <algorithm>
#include <cmath>
#include <format>

#include <giomm/menu.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/menubutton.h>

#ifndef PROJECTEUR_EXTENSION_UUID
#define PROJECTEUR_EXTENSION_UUID "projecteur@gbin.github.com"
#endif

namespace projecteur::ui {
namespace {
  using Key = Settings::Key;

  constexpr const char* ShellExtensionsBusName = "org.gnome.Shell.Extensions";
  constexpr const char* ShellExtensionsPath = "/org/gnome/Shell/Extensions";
  constexpr const char* ShellExtensionsInterface = "org.gnome.Shell.Extensions";

  // GNOME Shell's ExtensionState values
  constexpr int ExtensionStateActive = 1;
  constexpr int ExtensionStateError = 3;
  constexpr int ExtensionStateOutOfDate = 4;
  constexpr int ExtensionStateUnavailable = -1; ///< GNOME Shell not reachable

  // -----------------------------------------------------------------------------------------------
  GtkWidget* switchRow(const char* title, const char* subtitle = nullptr)
  {
    GtkWidget* row = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    if (subtitle) { adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle); }
    return row;
  }

  // -----------------------------------------------------------------------------------------------
  GtkWidget* spinRow(const char* title, const char* subtitle, double min, double max, double step,
                     guint digits = 0)
  {
    GtkWidget* row = adw_spin_row_new_with_range(min, max, step);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    if (subtitle) { adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle); }
    adw_spin_row_set_digits(ADW_SPIN_ROW(row), digits);
    return row;
  }

  // -----------------------------------------------------------------------------------------------
  GtkWidget* comboRow(const char* title, const char* subtitle, const std::vector<const char*>& items)
  {
    GtkWidget* row = adw_combo_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    if (subtitle) { adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle); }
    std::vector<const char*> strings = items;
    strings.push_back(nullptr);
    GtkStringList* model = gtk_string_list_new(strings.data());
    adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(model));
    g_object_unref(model);
    return row;
  }

  // -----------------------------------------------------------------------------------------------
  GtkWidget* colorRow(GSettings* settings, const char* title, const char* key)
  {
    GtkWidget* row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    GtkColorDialog* dialog = gtk_color_dialog_new();
    gtk_color_dialog_set_with_alpha(dialog, FALSE);
    GtkWidget* button = gtk_color_dialog_button_new(dialog); // takes ownership of the dialog
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    bindColor(settings, key, button, "rgba");
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
    adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), button);
    return row;
  }

  // -----------------------------------------------------------------------------------------------
  GtkWidget* opacityRow(GSettings* settings, const char* key)
  {
    GtkWidget* row = spinRow(_("Opacity"), _("Percent"), 0, 100, 5);
    bindFractionToPercent(settings, key, row, "value");
    return row;
  }

  // -----------------------------------------------------------------------------------------------
  GtkWidget* expanderRow(GSettings* settings, const char* title, const char* subtitle, const char* key)
  {
    GtkWidget* row = adw_expander_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(row), subtitle);
    adw_expander_row_set_show_enable_switch(ADW_EXPANDER_ROW(row), TRUE);
    g_settings_bind(settings, key, row, "enable-expansion", G_SETTINGS_BIND_DEFAULT);
    return row;
  }

  // -----------------------------------------------------------------------------------------------
  GtkWidget* group(const char* title, const char* description = nullptr)
  {
    GtkWidget* g = adw_preferences_group_new();
    if (title) { adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(g), title); }
    if (description) { adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(g), description); }
    return g;
  }

  void add(GtkWidget* g, GtkWidget* row) { adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), row); }

  // -----------------------------------------------------------------------------------------------
  std::string formatDuration(int seconds)
  {
    return std::format("{}:{:02}", seconds / 60, seconds % 60);
  }

  // -----------------------------------------------------------------------------------------------
  int extensionStateFromInfo(GVariant* info)
  {
    GVariant* state = g_variant_lookup_value(info, "state", nullptr);
    if (!state) { return 0; }
    int result = 0;
    if (g_variant_is_of_type(state, G_VARIANT_TYPE_DOUBLE)) {
      result = static_cast<int>(g_variant_get_double(state));
    } else if (g_variant_is_of_type(state, G_VARIANT_TYPE_INT32)) {
      result = g_variant_get_int32(state);
    } else if (g_variant_is_of_type(state, G_VARIANT_TYPE_UINT32)) {
      result = static_cast<int>(g_variant_get_uint32(state));
    }
    g_variant_unref(state);
    return result;
  }
} // namespace

// -------------------------------------------------------------------------------------------------
PreferencesWindow::PreferencesWindow(Application& application, Settings& settings,
                                     Spotlight& spotlight, PresentationTimer& presentationTimer,
                                     bool minimizeOnly)
  : m_application(application)
  , m_settings(settings)
  , m_spotlight(spotlight)
  , m_presentationTimer(presentationTimer)
{
  set_title(_("Projecteur Preferences"));
  set_icon_name("org.projecteur.Projecteur");
  set_default_size(720, 780);
  set_hide_on_close(true);
  // The AdwHeaderBar inside the toolbar view is the title bar: replace GTK's default one.
  set_titlebar(*Gtk::make_managed<Gtk::Box>());

  if (minimizeOnly) {
    signal_close_request().connect([this]() {
      minimize();
      return true; // do not close
    }, false);
  }

  // --- pages
  GtkWidget* viewStack = adw_view_stack_new();
  adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(viewStack), createSpotlightPage(), "spotlight",
                                      _("Spotlight"), "find-location-symbolic");
  auto* devicesPage = Gtk::make_managed<DevicesPage>(settings, spotlight);
  adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(viewStack), GTK_WIDGET(devicesPage->gobj()),
                                      "devices", _("Devices"), "input-mouse-symbolic");
  adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(viewStack), createGeneralPage(), "general",
                                      _("General"), "preferences-system-symbolic");

  // --- header bar
  GtkWidget* headerBar = adw_header_bar_new();
  GtkWidget* switcher = adw_view_switcher_new();
  adw_view_switcher_set_stack(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_STACK(viewStack));
  adw_view_switcher_set_policy(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_SWITCHER_POLICY_WIDE);
  adw_header_bar_set_title_widget(ADW_HEADER_BAR(headerBar), switcher);

  auto menu = Gio::Menu::create();
  menu->append(_("_About Projecteur"), "app.about");
  menu->append(_("_Quit"), "app.quit");
  auto* menuButton = Gtk::make_managed<Gtk::MenuButton>();
  menuButton->set_icon_name("open-menu-symbolic");
  menuButton->set_tooltip_text(_("Main Menu"));
  menuButton->set_menu_model(menu);
  menuButton->set_primary(true);
  adw_header_bar_pack_end(ADW_HEADER_BAR(headerBar), GTK_WIDGET(menuButton->gobj()));

  // --- extension banner: the overlay is drawn by the GNOME Shell extension
  m_extensionBanner = ADW_BANNER(adw_banner_new(""));
  adw_banner_set_button_label(m_extensionBanner, _("Enable"));
  g_signal_connect(m_extensionBanner, "button-clicked", G_CALLBACK(+[](AdwBanner*, gpointer self) {
    static_cast<PreferencesWindow*>(self)->enableExtension();
  }), this);

  GtkWidget* toolbarView = adw_toolbar_view_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbarView), headerBar);
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbarView), GTK_WIDGET(m_extensionBanner));
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbarView), viewStack);
  set_child(*Glib::wrap(toolbarView));

  // --- follow the GNOME Shell extension state
  try {
    m_sessionBus = Gio::DBus::Connection::get_sync(Gio::DBus::BusType::SESSION);
    m_extensionSignal = m_sessionBus->signal_subscribe(
      sigc::track_object(
        [this](const Glib::RefPtr<Gio::DBus::Connection>&, const Glib::ustring&, const Glib::ustring&,
               const Glib::ustring&, const Glib::ustring&, const Glib::VariantContainerBase& parameters) {
          const gchar* uuid = nullptr;
          GVariant* info = nullptr;
          g_variant_get(const_cast<GVariant*>(parameters.gobj()), "(&s@a{sv})", &uuid, &info);
          if (uuid && std::string_view(uuid) == PROJECTEUR_EXTENSION_UUID) {
            setExtensionState(extensionStateFromInfo(info), true);
          }
          g_variant_unref(info);
        }, *this),
      ShellExtensionsBusName, ShellExtensionsInterface, "ExtensionStateChanged", ShellExtensionsPath);
  }
  catch (const Glib::Error&) {
    m_sessionBus.reset();
  }
  checkExtensionState();
  signal_show().connect([this]() { checkExtensionState(); });
}

// -------------------------------------------------------------------------------------------------
PreferencesWindow::~PreferencesWindow()
{
  for (gpointer widget : {static_cast<gpointer>(m_presetRow), static_cast<gpointer>(m_testRow),
                          static_cast<gpointer>(m_extensionBanner),
                          static_cast<gpointer>(m_extensionButton)}) {
    if (widget) { g_signal_handlers_disconnect_by_data(widget, this); }
  }
  if (m_sessionBus && m_extensionSignal != 0) {
    m_sessionBus->signal_unsubscribe(m_extensionSignal);
  }
  m_connections.clear();
}

// -------------------------------------------------------------------------------------------------
GtkWidget* PreferencesWindow::createSpotlightPage()
{
  GSettings* gs = m_settings.gsettings()->gobj();
  GtkWidget* page = adw_preferences_page_new();

  // --- overlay
  GtkWidget* overlayGroup = group(nullptr);
  GtkWidget* overlayRow = switchRow(_("Spotlight Overlay"),
                                    _("Show the spotlight when the presenter pointer moves"));
  g_settings_bind(gs, Key::OverlayDisabled, overlayRow, "active", G_SETTINGS_BIND_INVERT_BOOLEAN);
  add(overlayGroup, overlayRow);

  GtkWidget* multiScreenRow = switchRow(_("Shade All Monitors"),
                                        _("Otherwise only the monitor with the spotlight is shaded"));
  g_settings_bind(gs, Key::MultiScreenOverlay, multiScreenRow, "active", G_SETTINGS_BIND_DEFAULT);
  add(overlayGroup, multiScreenRow);

  m_testRow = ADW_SWITCH_ROW(switchRow(_("Test Spotlight"), _("Show the spotlight now")));
  adw_switch_row_set_active(m_testRow, m_spotlight.spotActive());
  g_signal_connect(m_testRow, "notify::active", G_CALLBACK(+[](GObject* row, GParamSpec*, gpointer self) {
    auto* window = static_cast<PreferencesWindow*>(self);
    window->m_spotlight.setSpotActive(adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
  }), this);
  m_connections.emplace_back(m_spotlight.spotActiveChanged.connect([this](bool active) {
    if (adw_switch_row_get_active(m_testRow) != active) { adw_switch_row_set_active(m_testRow, active); }
  }));
  add(overlayGroup, GTK_WIDGET(m_testRow));
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(overlayGroup));

  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(createPresetsGroup()));
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(createShapeGroup()));
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(createEffectsGroup()));

  // --- cursor
  GtkWidget* cursorGroup = group(nullptr);
  GtkWidget* cursorRow = comboRow(_("Mouse Cursor"), _("Cursor shape while the spotlight is shown"),
                                  {_("Hidden"), _("Default"), _("Crosshair"), _("Pointer")});
  bindChoice(gs, Key::Cursor, cursorRow, "selected", {"hidden", "default", "crosshair", "pointer"});
  add(cursorGroup, cursorRow);
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(cursorGroup));

  // --- reset
  GtkWidget* resetGroup = group(nullptr);
  auto* resetButton = Gtk::make_managed<Gtk::Button>(_("Reset to Defaults"));
  resetButton->set_halign(Gtk::Align::CENTER);
  resetButton->add_css_class("pill");
  resetButton->signal_clicked().connect([this]() { m_settings.setDefaults(); });
  add(resetGroup, GTK_WIDGET(resetButton->gobj()));
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(resetGroup));

  return page;
}

// -------------------------------------------------------------------------------------------------
GtkWidget* PreferencesWindow::createPresetsGroup()
{
  GtkWidget* presetsGroup = group(_("Presets"), _("Store and recall complete spotlight setups."));

  m_presetRow = ADW_COMBO_ROW(adw_combo_row_new());
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(m_presetRow), _("Preset"));
  m_presetNames = gtk_string_list_new(nullptr);
  adw_combo_row_set_model(m_presetRow, G_LIST_MODEL(m_presetNames));
  g_object_unref(m_presetNames);
  g_signal_connect(m_presetRow, "notify::selected", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer self) {
    auto* window = static_cast<PreferencesWindow*>(self);
    if (window->m_updatingPresets) { return; }
    const auto index = adw_combo_row_get_selected(window->m_presetRow);
    gtk_widget_set_sensitive(window->m_deletePresetButton, index > 0);
    if (index > 0 && index <= window->m_presets.size()) {
      window->m_settings.loadPreset(window->m_presets[index - 1]);
    }
  }), this);

  auto* saveButton = Gtk::make_managed<Gtk::Button>();
  saveButton->set_icon_name("document-save-symbolic");
  saveButton->set_tooltip_text(_("Save the current spotlight settings as a new preset"));
  saveButton->set_valign(Gtk::Align::CENTER);
  saveButton->add_css_class("flat");
  saveButton->signal_clicked().connect([this]() { savePresetDialog(); });

  auto* deleteButton = Gtk::make_managed<Gtk::Button>();
  deleteButton->set_icon_name("user-trash-symbolic");
  deleteButton->set_tooltip_text(_("Delete the selected preset"));
  deleteButton->set_valign(Gtk::Align::CENTER);
  deleteButton->add_css_class("flat");
  deleteButton->signal_clicked().connect([this]() {
    const auto index = adw_combo_row_get_selected(m_presetRow);
    if (index > 0 && index <= m_presets.size()) { m_settings.removePreset(m_presets[index - 1]); }
  });
  m_deletePresetButton = GTK_WIDGET(deleteButton->gobj());

  adw_action_row_add_suffix(ADW_ACTION_ROW(m_presetRow), GTK_WIDGET(saveButton->gobj()));
  adw_action_row_add_suffix(ADW_ACTION_ROW(m_presetRow), m_deletePresetButton);
  add(presetsGroup, GTK_WIDGET(m_presetRow));

  m_connections.emplace_back(m_settings.presetsChanged.connect([this]() { updatePresetRow(); }));
  m_connections.emplace_back(
    m_application.control().currentPresetChanged.connect([this](const std::string&) { updatePresetRow(); }));
  updatePresetRow();
  return presetsGroup;
}

// -------------------------------------------------------------------------------------------------
void PreferencesWindow::updatePresetRow()
{
  m_presets = m_settings.presets();
  const auto& current = m_application.control().currentPreset();

  std::vector<const char*> names{_("Custom")};
  for (const auto& preset : m_presets) { names.push_back(preset.c_str()); }
  names.push_back(nullptr);

  const auto it = std::ranges::find(m_presets, current);
  const auto selected = (current.empty() || it == m_presets.end())
                          ? 0u : static_cast<guint>(std::distance(m_presets.begin(), it) + 1);

  m_updatingPresets = true;
  gtk_string_list_splice(m_presetNames, 0, g_list_model_get_n_items(G_LIST_MODEL(m_presetNames)),
                         names.data());
  adw_combo_row_set_selected(m_presetRow, selected);
  m_updatingPresets = false;
  gtk_widget_set_sensitive(m_deletePresetButton, selected > 0);
}

// -------------------------------------------------------------------------------------------------
void PreferencesWindow::savePresetDialog()
{
  AdwDialog* dialog = adw_alert_dialog_new(_("Save Preset"),
                                           _("Save the current spotlight settings as a preset."));
  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("_Cancel"), "save", _("_Save"),
                                 nullptr);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "save", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "save");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");

  GtkWidget* entry = gtk_entry_new();
  gtk_entry_set_max_length(GTK_ENTRY(entry), 35);
  gtk_editable_set_text(GTK_EDITABLE(entry), _("New Preset"));
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), entry);
  g_object_set_data(G_OBJECT(dialog), "entry", entry);

  g_signal_connect(dialog, "response", G_CALLBACK(+[](AdwAlertDialog* d, const char* response, gpointer self) {
    if (std::string_view(response) != "save") { return; }
    auto* window = static_cast<PreferencesWindow*>(self);
    auto* e = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(d), "entry"));
    std::string name = gtk_editable_get_text(GTK_EDITABLE(e));
    name.erase(0, name.find_first_not_of(" \t"));
    name.erase(name.find_last_not_of(" \t") + 1);
    if (name.empty()) { name = _("New Preset"); }

    // Item with same name already exists: append a number
    if (window->m_settings.hasPreset(name)) {
      for (int i = 2; i < 1000; ++i) {
        if (auto candidate = std::format("{} ({})", name, i); !window->m_settings.hasPreset(candidate)) {
          name = std::move(candidate);
          break;
        }
      }
    }
    window->m_settings.savePreset(name);
    window->m_settings.loadPreset(name); // selects it as the current preset
  }), this);

  adw_dialog_present(dialog, GTK_WIDGET(gobj()));
  gtk_widget_grab_focus(entry);
}

// -------------------------------------------------------------------------------------------------
GtkWidget* PreferencesWindow::createShapeGroup()
{
  GSettings* gs = m_settings.gsettings()->gobj();
  GtkWidget* shapeGroup = group(_("Shape"));

  GtkWidget* sizeRow = spinRow(_("Size"), _("Percent of the screen height"),
                               Settings::Ranges::spotSize.min, Settings::Ranges::spotSize.max, 1);
  bindIntToDouble(gs, Key::SpotSize, sizeRow, "value");
  add(shapeGroup, sizeRow);

  std::vector<const char*> shapeNames;
  std::vector<std::string> shapeNicks;
  for (const auto& shape : Settings::spotShapes()) {
    shapeNames.push_back(_(shape.displayName));
    shapeNicks.emplace_back(shape.name);
  }
  GtkWidget* typeRow = comboRow(_("Type"), nullptr, shapeNames);
  bindChoice(gs, Key::SpotShape, typeRow, "selected", shapeNicks);
  add(shapeGroup, typeRow);

  for (const auto& shape : Settings::spotShapes()) {
    for (const auto& parameter : shape.parameters) {
      GtkWidget* row = spinRow(_(parameter.displayName), nullptr, parameter.min, parameter.max, 1);
      bindIntToDouble(gs, parameter.key, row, "value");
      add(shapeGroup, row);
      m_shapeParameterRows.emplace_back(shape.name, row);
    }
  }

  m_rotationRow = spinRow(_("Rotation"), _("Degrees"), Settings::Ranges::spotRotation.min,
                          Settings::Ranges::spotRotation.max, 5);
  g_settings_bind(gs, Key::SpotRotation, m_rotationRow, "value", G_SETTINGS_BIND_DEFAULT);
  add(shapeGroup, m_rotationRow);

  m_connections.emplace_back(
    m_settings.gsettings()->signal_changed(Key::SpotShape).connect([this](const Glib::ustring&) {
      updateShapeRows();
    }));
  updateShapeRows();
  return shapeGroup;
}

// -------------------------------------------------------------------------------------------------
void PreferencesWindow::updateShapeRows()
{
  const auto current = m_settings.gsettings()->get_string(Key::SpotShape).raw();
  for (const auto& [shapeName, row] : m_shapeParameterRows) {
    gtk_widget_set_visible(row, shapeName == current);
  }
  const auto shapes = Settings::spotShapes();
  const auto it = std::ranges::find(shapes, current, [](const auto& s) { return std::string_view(s.name); });
  gtk_widget_set_visible(m_rotationRow, it != shapes.end() && it->allowRotation);
}

// -------------------------------------------------------------------------------------------------
GtkWidget* PreferencesWindow::createEffectsGroup()
{
  GSettings* gs = m_settings.gsettings()->gobj();
  GtkWidget* effectsGroup = group(_("Effects"));

  // --- shade
  GtkWidget* shade = expanderRow(gs, _("Shade"), _("Darken the screen around the spotlight"),
                                 Key::ShowSpotShade);
  adw_expander_row_add_row(ADW_EXPANDER_ROW(shade), colorRow(gs, _("Color"), Key::ShadeColor));
  adw_expander_row_add_row(ADW_EXPANDER_ROW(shade), opacityRow(gs, Key::ShadeOpacity));
  add(effectsGroup, shade);

  // --- laser dot
  GtkWidget* dot = expanderRow(gs, _("Laser Dot"), _("Show a dot in the spotlight center"),
                               Key::ShowCenterDot);
  GtkWidget* dotModeRow = comboRow(_("Appearance"), nullptr, {_("Solid"), _("Diffuse")});
  bindChoice(gs, Key::DotMode, dotModeRow, "selected", {"solid", "diffuse"});
  adw_expander_row_add_row(ADW_EXPANDER_ROW(dot), dotModeRow);
  GtkWidget* trailRow = switchRow(_("Trail"), _("Leave a short fading trail"));
  g_settings_bind(gs, Key::DotTrailEnabled, trailRow, "active", G_SETTINGS_BIND_DEFAULT);
  adw_expander_row_add_row(ADW_EXPANDER_ROW(dot), trailRow);
  GtkWidget* dotSizeRow = spinRow(_("Size"), _("Pixels"), Settings::Ranges::dotSize.min,
                                  Settings::Ranges::dotSize.max, 1);
  bindIntToDouble(gs, Key::DotSize, dotSizeRow, "value");
  adw_expander_row_add_row(ADW_EXPANDER_ROW(dot), dotSizeRow);
  adw_expander_row_add_row(ADW_EXPANDER_ROW(dot), colorRow(gs, _("Color"), Key::DotColor));
  adw_expander_row_add_row(ADW_EXPANDER_ROW(dot), opacityRow(gs, Key::DotOpacity));
  add(effectsGroup, dot);

  // --- border
  GtkWidget* border = expanderRow(gs, _("Border"), _("Outline the spotlight"), Key::ShowBorder);
  GtkWidget* borderSizeRow = spinRow(_("Width"), _("Percent of the spot size"),
                                     Settings::Ranges::borderSize.min,
                                     Settings::Ranges::borderSize.max, 1);
  bindIntToDouble(gs, Key::BorderSize, borderSizeRow, "value");
  adw_expander_row_add_row(ADW_EXPANDER_ROW(border), borderSizeRow);
  adw_expander_row_add_row(ADW_EXPANDER_ROW(border), colorRow(gs, _("Color"), Key::BorderColor));
  adw_expander_row_add_row(ADW_EXPANDER_ROW(border), opacityRow(gs, Key::BorderOpacity));
  add(effectsGroup, border);

  // --- zoom
  GtkWidget* zoom = expanderRow(gs, _("Zoom"), _("Magnify the content inside the spotlight"),
                                Key::ZoomEnabled);
  GtkWidget* factorRow = spinRow(_("Level"), _("Magnification factor"),
                                 Settings::Ranges::zoomFactor.min, Settings::Ranges::zoomFactor.max,
                                 0.5, 1);
  g_settings_bind(gs, Key::ZoomFactor, factorRow, "value", G_SETTINGS_BIND_DEFAULT);
  adw_expander_row_add_row(ADW_EXPANDER_ROW(zoom), factorRow);
  GtkWidget* zoomModeRow = comboRow(_("Mode"), nullptr,
                                    {_("Smooth (images)"), _("Text and UI"), _("Pixel perfect")});
  bindChoice(gs, Key::ZoomMode, zoomModeRow, "selected", {"smooth", "text", "pixel"});
  adw_expander_row_add_row(ADW_EXPANDER_ROW(zoom), zoomModeRow);
  add(effectsGroup, zoom);

  return effectsGroup;
}

// -------------------------------------------------------------------------------------------------
GtkWidget* PreferencesWindow::createGeneralPage()
{
  GSettings* gs = m_settings.gsettings()->gobj();
  GtkWidget* page = adw_preferences_page_new();

  // --- presentation timer
  GtkWidget* timerGroup = group(_("Presentation Timer"),
                                _("Compatible presenters vibrate when the time is up."));
  GtkWidget* enabledRow = switchRow(_("Start on Next Slide"),
                                    _("Start the countdown with the next presenter button press"));
  g_settings_bind(gs, Key::TimerEnabled, enabledRow, "active", G_SETTINGS_BIND_DEFAULT);
  add(timerGroup, enabledRow);

  GtkWidget* durationRow = spinRow(_("Duration"), _("Minutes"),
                                   PresentationTimer::MinimumDurationSeconds / 60.0,
                                   PresentationTimer::MaximumDurationSeconds / 60.0, 1);
  g_settings_bind_with_mapping(
    gs, Key::TimerDurationSeconds, durationRow, "value", G_SETTINGS_BIND_DEFAULT,
    +[](GValue* value, GVariant* variant, gpointer) -> gboolean {
      g_value_set_double(value, std::round(g_variant_get_int32(variant) / 60.0));
      return TRUE;
    },
    +[](const GValue* value, const GVariantType*, gpointer) -> GVariant* {
      return g_variant_new_int32(static_cast<gint32>(std::lround(g_value_get_double(value) * 60.0)));
    },
    nullptr, nullptr);
  add(timerGroup, durationRow);

  m_timerRow = ADW_ACTION_ROW(adw_action_row_new());
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(m_timerRow), _("Timer"));
  auto* startButton = Gtk::make_managed<Gtk::Button>();
  startButton->set_icon_name("media-playback-start-symbolic");
  startButton->set_tooltip_text(_("Start or restart the timer"));
  startButton->set_valign(Gtk::Align::CENTER);
  startButton->add_css_class("flat");
  startButton->signal_clicked().connect([this]() {
    if (!m_presentationTimer.enabled()) { m_presentationTimer.setEnabled(true); }
    m_presentationTimer.restart();
  });
  auto* resetButton = Gtk::make_managed<Gtk::Button>();
  resetButton->set_icon_name("edit-undo-symbolic");
  resetButton->set_tooltip_text(_("Reset the timer"));
  resetButton->set_valign(Gtk::Align::CENTER);
  resetButton->add_css_class("flat");
  resetButton->signal_clicked().connect([this]() { m_presentationTimer.reset(); });
  adw_action_row_add_suffix(m_timerRow, GTK_WIDGET(startButton->gobj()));
  adw_action_row_add_suffix(m_timerRow, GTK_WIDGET(resetButton->gobj()));
  add(timerGroup, GTK_WIDGET(m_timerRow));

  m_connections.emplace_back(m_presentationTimer.stateChanged.connect(
    [this](PresentationTimer::State) { updateTimerRow(); }));
  m_connections.emplace_back(
    m_presentationTimer.remainingSecondsChanged.connect([this](int) { updateTimerRow(); }));
  m_connections.emplace_back(m_presentationTimer.enabledChanged.connect([this](bool) { updateTimerRow(); }));
  updateTimerRow();
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(timerGroup));

  // --- shortcut (handled by the GNOME Shell extension)
  GtkWidget* shortcutGroup = group(
    _("Keyboard Shortcut"),
    _("More actions can be bound to custom shortcuts in GNOME Settings with the command "
      "“gapplication action org.projecteur.Projecteur ACTION”, where ACTION is one of "
      "toggle-spotlight, next-preset, previous-preset, restart-timer, reset-timer or preferences."));
  m_shortcutRow = ADW_ACTION_ROW(adw_action_row_new());
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(m_shortcutRow), _("Toggle Spotlight"));
  auto* shortcutButton = Gtk::make_managed<Gtk::Button>(_("Set…"));
  shortcutButton->set_valign(Gtk::Align::CENTER);
  shortcutButton->signal_clicked().connect([this, shortcutButton]() {
    captureAccelerator(*shortcutButton, [this](const std::string& accelerator) {
      std::vector<Glib::ustring> value;
      if (!accelerator.empty()) { value.emplace_back(accelerator); }
      m_settings.gsettings()->set_string_array(Key::ToggleSpotlightShortcut, value);
    });
  });
  adw_action_row_add_suffix(m_shortcutRow, GTK_WIDGET(shortcutButton->gobj()));
  add(shortcutGroup, GTK_WIDGET(m_shortcutRow));
  m_connections.emplace_back(m_settings.gsettings()->signal_changed(Key::ToggleSpotlightShortcut)
                               .connect([this](const Glib::ustring&) { updateShortcutRow(); }));
  updateShortcutRow();
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(shortcutGroup));

  // --- GNOME Shell extension
  GtkWidget* extensionGroup = group(
    _("GNOME Shell Extension"),
    _("The spotlight overlay, live zoom and the panel menu are provided by the Projecteur GNOME "
      "Shell extension."));
  m_extensionRow = ADW_ACTION_ROW(adw_action_row_new());
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(m_extensionRow), _("Projecteur Extension"));
  m_extensionButton = gtk_button_new_with_label(_("Enable"));
  gtk_widget_set_valign(m_extensionButton, GTK_ALIGN_CENTER);
  g_signal_connect(m_extensionButton, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) {
    static_cast<PreferencesWindow*>(self)->enableExtension();
  }), this);
  adw_action_row_add_suffix(m_extensionRow, m_extensionButton);
  add(extensionGroup, GTK_WIDGET(m_extensionRow));
  adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(extensionGroup));

  return page;
}

// -------------------------------------------------------------------------------------------------
void PreferencesWindow::updateTimerRow()
{
  const auto remaining = formatDuration(m_presentationTimer.remainingSeconds());
  std::string status;
  switch (m_presentationTimer.state()) {
  case PresentationTimer::State::Idle:
    status = m_presentationTimer.enabled() ? i18n("Waiting for the next slide · {}", remaining)
                                           : i18n("Stopped · {}", remaining);
    break;
  case PresentationTimer::State::Running: status = i18n("Running · {} remaining", remaining); break;
  case PresentationTimer::State::Completed: status = _("Time is up"); break;
  }
  adw_action_row_set_subtitle(m_timerRow, status.c_str());
}

// -------------------------------------------------------------------------------------------------
void PreferencesWindow::updateShortcutRow()
{
  const auto accelerators = m_settings.gsettings()->get_string_array(Key::ToggleSpotlightShortcut);
  std::string text = _("Disabled");
  if (!accelerators.empty()) {
    guint key = 0;
    GdkModifierType mods{};
    if (gtk_accelerator_parse(accelerators.front().c_str(), &key, &mods)) {
      g_autofree char* label = gtk_accelerator_get_label(key, mods);
      text = label;
    }
  }
  adw_action_row_set_subtitle(m_shortcutRow, text.c_str());
}

// -------------------------------------------------------------------------------------------------
void PreferencesWindow::checkExtensionState()
{
  if (!m_sessionBus) {
    setExtensionState(ExtensionStateUnavailable, false);
    return;
  }

  m_sessionBus->call(
    ShellExtensionsPath, ShellExtensionsInterface, "GetExtensionInfo",
    Glib::VariantContainerBase::create_tuple(Glib::Variant<Glib::ustring>::create(PROJECTEUR_EXTENSION_UUID)),
    sigc::track_object([this](Glib::RefPtr<Gio::AsyncResult>& result) {
      try {
        const auto reply = m_sessionBus->call_finish(result);
        GVariant* info = g_variant_get_child_value(const_cast<GVariant*>(reply.gobj()), 0);
        const bool installed = g_variant_n_children(info) > 0;
        setExtensionState(extensionStateFromInfo(info), installed);
        g_variant_unref(info);
      } catch (const Glib::Error&) {
        setExtensionState(ExtensionStateUnavailable, false);
      }
    }, *this),
    ShellExtensionsBusName);
}

// -------------------------------------------------------------------------------------------------
void PreferencesWindow::enableExtension()
{
  if (!m_sessionBus) { return; }
  m_sessionBus->call(
    ShellExtensionsPath, ShellExtensionsInterface, "EnableExtension",
    Glib::VariantContainerBase::create_tuple(Glib::Variant<Glib::ustring>::create(PROJECTEUR_EXTENSION_UUID)),
    sigc::track_object([this](Glib::RefPtr<Gio::AsyncResult>& result) {
      try { m_sessionBus->call_finish(result); } catch (const Glib::Error&) {}
      checkExtensionState();
    }, *this),
    ShellExtensionsBusName);
}

// -------------------------------------------------------------------------------------------------
void PreferencesWindow::setExtensionState(int state, bool installed)
{
  std::string status;
  std::string banner;
  bool canEnable = false;

  if (state == ExtensionStateUnavailable) {
    status = _("GNOME Shell is not running");
    banner = _("The spotlight overlay requires GNOME Shell.");
  } else if (!installed) {
    status = _("Not installed, or installed after you logged in");
    banner = _("The Projecteur GNOME Shell extension is not loaded. Log out and back in after "
               "installing Projecteur.");
  } else if (state == ExtensionStateActive) {
    status = _("Enabled");
  } else if (state == ExtensionStateError) {
    status = _("Error");
    banner = _("The Projecteur GNOME Shell extension reported an error.");
  } else if (state == ExtensionStateOutOfDate) {
    status = _("Not compatible with this GNOME Shell version");
    banner = status;
  } else {
    status = _("Disabled");
    banner = _("The Projecteur GNOME Shell extension is disabled, the spotlight cannot be shown.");
    canEnable = true;
  }

  if (m_extensionRow) {
    adw_action_row_set_subtitle(m_extensionRow, status.c_str());
    gtk_widget_set_visible(m_extensionButton, canEnable);
  }
  adw_banner_set_title(m_extensionBanner, banner.c_str());
  adw_banner_set_button_label(m_extensionBanner, canEnable ? _("Enable") : nullptr);
  adw_banner_set_revealed(m_extensionBanner, !banner.empty());
}

} // namespace projecteur::ui
