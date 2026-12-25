// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "ui/inputmappingeditor.h"

#include "device-key-lookup.h"
#include "device.h"
#include "i18n.h"
#include "settings.h"
#include "ui/shortcutdialog.h"

#include <algorithm>
#include <format>
#include <map>

#include <adwaita.h>
#include <glibmm/main.h>
#include <gtkmm/button.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/label.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/popover.h>
#include <gtkmm/stringlist.h>
#include <linux/input-event-codes.h>

namespace projecteur::ui {
namespace {
  constexpr size_t MaxRecordingLength = 8;

  // -----------------------------------------------------------------------------------------------
  struct ActionTypeEntry {
    Action::Type type;
    const char* name; ///< untranslated
    const char* icon;
    bool isMoveAction;
  };

  constexpr ActionTypeEntry actionTypes[] = {
    {Action::Type::KeySequence, N_("Key Sequence"), "input-keyboard-symbolic", false},
    {Action::Type::CyclePresets, N_("Cycle Presets"), "view-refresh-symbolic", false},
    {Action::Type::ToggleSpotlight, N_("Toggle Spotlight"), "system-shutdown-symbolic", false},
    {Action::Type::ScrollHorizontal, N_("Scroll Horizontal"), "object-flip-horizontal-symbolic", true},
    {Action::Type::ScrollVertical, N_("Scroll Vertical"), "object-flip-vertical-symbolic", true},
    {Action::Type::VolumeControl, N_("Volume Control"), "audio-volume-high-symbolic", true},
  };

  std::vector<ActionTypeEntry> actionTypesFor(bool specialMoveInput)
  {
    std::vector<ActionTypeEntry> result;
    for (const auto& entry : actionTypes) {
      if (entry.isMoveAction == specialMoveInput) { result.push_back(entry); }
    }
    return result;
  }

  bool isMoveAction(Action::Type type)
  {
    return type == Action::Type::ScrollHorizontal || type == Action::Type::ScrollVertical
           || type == Action::Type::VolumeControl;
  }

  bool isSpecialMoveInput(const KeyEventSequence& sequence)
  {
    return !SpecialKeys::logitechSpotlightHoldMove(sequence).name.empty();
  }

  // -----------------------------------------------------------------------------------------------
  // Returns true if the second Key event 'equals' the first one, with the only difference, that the
  // first one is the key press and the second the release event.
  bool isButtonTap(const KeyEvent& first, const KeyEvent& second)
  {
    return std::equal(first.cbegin(), first.cend(), second.cbegin(), second.cend(),
      [](const DeviceInputEvent& e1, const DeviceInputEvent& e2) {
        if (e1.type != EV_KEY) { return e1 == e2; } // just compare for non key events
        return e2.type == EV_KEY // special handling for key events...
               && e1.code == e2.code
               && e1.value == 1  // event 1 press
               && e2.value == 0; // event 2 release
      });
  }

  // -----------------------------------------------------------------------------------------------
  /// Action used for a new action type (the scroll/volume actions are shared, stateful objects).
  std::shared_ptr<Action> makeAction(Action::Type type)
  {
    switch (type) {
    case Action::Type::ScrollHorizontal: return GlobalActions::scrollHorizontal();
    case Action::Type::ScrollVertical: return GlobalActions::scrollVertical();
    case Action::Type::VolumeControl: return GlobalActions::volumeControl();
    default: return Action::create(type);
    }
  }
} // namespace

// -------------------------------------------------------------------------------------------------
InputMappingEditor::InputMappingEditor(Settings& settings, std::shared_ptr<DeviceConnection> connection)
  : Gtk::Box(Gtk::Orientation::VERTICAL, 24)
  , m_settings(settings)
  , m_connection(std::move(connection))
  , m_inputMapper(m_connection->inputMapper())
{
  for (const auto& [sequence, mapped] : m_inputMapper->configuration()) {
    if (mapped.action) { m_items.push_back({sequence, mapped.action}); }
  }

  // --- Button mapping group
  GtkWidget* group = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), _("Button Mapping"));
  adw_preferences_group_set_description(
    ADW_PREFERENCES_GROUP(group),
    _("Click an input to record presenter buttons, then choose what they do. Unmapped buttons "
      "keep their default behavior."));

  auto* addButton = Gtk::make_managed<Gtk::Button>();
  addButton->set_icon_name("list-add-symbolic");
  addButton->set_tooltip_text(_("Add a new input mapping entry"));
  addButton->add_css_class("flat");
  addButton->set_valign(Gtk::Align::CENTER);
  addButton->signal_clicked().connect([this]() { addItem(); });
  adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(group), GTK_WIDGET(addButton->gobj()));

  m_list = Gtk::make_managed<Gtk::ListBox>();
  m_list->add_css_class("boxed-list");
  m_list->set_selection_mode(Gtk::SelectionMode::NONE);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), GTK_WIDGET(m_list->gobj()));
  append(*Glib::wrap(group));

  // --- Sequence interval
  GtkWidget* timingGroup = adw_preferences_group_new();
  GtkWidget* intervalRow = adw_spin_row_new_with_range(Settings::Ranges::inputSequenceInterval.min,
                                                       Settings::Ranges::inputSequenceInterval.max, 50);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(intervalRow), _("Input Sequence Interval"));
  adw_action_row_set_subtitle(ADW_ACTION_ROW(intervalRow),
                              _("Maximum time in milliseconds between buttons of one sequence"));
  adw_spin_row_set_value(ADW_SPIN_ROW(intervalRow),
                         m_settings.deviceInputSeqInterval(m_connection->deviceId()));
  g_signal_connect(intervalRow, "notify::value", G_CALLBACK(+[](GObject* row, GParamSpec*, gpointer self) {
    auto* editor = static_cast<InputMappingEditor*>(self);
    const auto value = static_cast<int>(adw_spin_row_get_value(ADW_SPIN_ROW(row)));
    editor->m_settings.setDeviceInputSeqInterval(editor->m_connection->deviceId(), value);
    editor->m_inputMapper->setKeyEventInterval(value);
  }), this);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(timingGroup), intervalRow);
  append(*Glib::wrap(timingGroup));

  // --- Recording
  m_connections.emplace_back(m_inputMapper->recordingStarted.connect([this]() { m_recorded.clear(); }));
  m_connections.emplace_back(m_inputMapper->keyEventRecorded.connect([this](const KeyEvent& ke) {
    if (!m_recordingIndex) { return; }
    m_recorded.push_back(ke);
    if (m_recorded.size() >= MaxRecordingLength) {
      setInputSequence(*m_recordingIndex, m_recorded);
      m_inputMapper->setRecordingMode(false);
    } else {
      scheduleRebuild();
    }
  }));
  m_connections.emplace_back(m_inputMapper->recordingFinished.connect([this](bool canceled) {
    if (!canceled && m_recordingIndex && !m_recorded.empty()) {
      setInputSequence(*m_recordingIndex, m_recorded);
    }
    m_inputMapper->setRecordingMode(false);
  }));
  m_connections.emplace_back(m_inputMapper->recordingModeChanged.connect([this](bool recording) {
    if (!recording && m_recordingIndex) {
      m_recordingIndex.reset();
      m_recorded.clear();
      scheduleRebuild();
    }
  }));

  rebuildRows();
}

// -------------------------------------------------------------------------------------------------
InputMappingEditor::~InputMappingEditor()
{
  m_rebuildIdle.disconnect();
  m_connections.clear();
  if (m_recordingIndex) { m_inputMapper->setRecordingMode(false); }
}

// -------------------------------------------------------------------------------------------------
bool InputMappingEditor::isDuplicate(const KeyEventSequence& sequence) const
{
  if (sequence.empty()) { return false; }
  return std::ranges::count(m_items, sequence, &Item::sequence) > 1;
}

// -------------------------------------------------------------------------------------------------
std::string InputMappingEditor::sequenceText(const KeyEventSequence& sequence) const
{
  if (const auto& holdMove = SpecialKeys::logitechSpotlightHoldMove(sequence); !holdMove.name.empty()) {
    return holdMove.name;
  }

  std::string text;
  for (auto it = sequence.cbegin(); it != sequence.cend(); ++it)
  {
    if (it->empty()) { continue; }
    // Check if this event and the next event represent a button press & release
    bool isTap = false;
    if (const auto next = std::next(it); next != sequence.cend() && isButtonTap(*it, *next)) {
      it = next;
      isTap = true;
    }

    const auto& ke = *it;
    const auto& die = (ke.back().code != SYN_REPORT) ? ke.back() : ke.front();
    const auto& name = KeyName::lookup(m_connection->deviceId(), die);
    const auto keyName = name.empty() ? std::format("{:x}", die.code) : name;
    // ↓ = pressed, ↑ = released
    const char* direction = isTap ? "↓↑" : (ke.back().value != 0 ? "↓" : "↑");
    if (!text.empty()) { text += ' '; }
    text += std::format("[{}{}]", keyName, direction);
  }
  return text;
}

// -------------------------------------------------------------------------------------------------
void InputMappingEditor::scheduleRebuild()
{
  if (m_rebuildIdle.connected()) { return; }
  m_rebuildIdle = Glib::signal_idle().connect([this]() {
    rebuildRows();
    return false;
  });
}

// -------------------------------------------------------------------------------------------------
void InputMappingEditor::rebuildRows()
{
  while (auto* row = m_list->get_row_at_index(0)) { m_list->remove(*row); }

  for (size_t i = 0; i < m_items.size(); ++i) {
    m_list->append(*createRow(i));
  }

  if (m_items.empty()) {
    GtkWidget* placeholder = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(placeholder), _("No button mappings"));
    adw_action_row_set_subtitle(ADW_ACTION_ROW(placeholder),
                                _("All presenter buttons send their default events."));
    gtk_widget_add_css_class(placeholder, "dim-label");
    m_list->append(*Glib::wrap(placeholder));
  }
}

// -------------------------------------------------------------------------------------------------
Gtk::Widget* InputMappingEditor::createRow(size_t index)
{
  const auto& item = m_items[index];
  const bool recording = m_recordingIndex == index;
  const bool specialMove = isSpecialMoveInput(item.sequence);

  auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
  box->set_margin(6);

  // --- input sequence: click to record
  auto* inputButton = Gtk::make_managed<Gtk::Button>();
  auto* inputLabel = Gtk::make_managed<Gtk::Label>();
  inputLabel->set_ellipsize(Pango::EllipsizeMode::END);
  inputLabel->set_xalign(0.0f);
  if (recording) {
    inputLabel->set_text(m_recorded.empty() ? _("Press presenter buttons…")
                                            : sequenceText(m_recorded) + " …");
    inputButton->add_css_class("suggested-action");
    inputButton->set_tooltip_text(_("Recording; click to cancel"));
  } else if (item.sequence.empty()) {
    inputLabel->set_markup(std::format("<i>{}</i>", _("Click to record")));
    inputButton->set_tooltip_text(_("Record presenter input"));
  } else {
    inputLabel->set_text(sequenceText(item.sequence));
    inputButton->set_tooltip_text(_("Record presenter input"));
  }
  inputButton->set_child(*inputLabel);
  inputButton->set_hexpand(true);
  inputButton->signal_clicked().connect([this, index, recording]() {
    if (recording) {
      stopRecording();
    } else {
      startRecording(index);
    }
  });
  if (isDuplicate(item.sequence)) {
    inputButton->add_css_class("error");
    inputButton->set_tooltip_text(_("This input sequence is mapped more than once"));
  }

  // --- special move inputs (Logitech Spotlight next/back hold + move)
  auto* inputBox = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 0);
  inputBox->add_css_class("linked");
  inputBox->set_hexpand(true);
  inputBox->append(*inputButton);
  if (const auto& specialInputs = m_inputMapper->specialMoveInputs(); !specialInputs.empty()) {
    auto* menuButton = Gtk::make_managed<Gtk::MenuButton>();
    menuButton->set_tooltip_text(_("Special inputs"));
    auto* popover = Gtk::make_managed<Gtk::Popover>();
    auto* popoverBox = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 0);
    for (const auto& input : specialInputs) {
      auto* entry = Gtk::make_managed<Gtk::Button>(input.name);
      entry->add_css_class("flat");
      entry->signal_clicked().connect([this, index, popover, seq = input.keyEventSeq]() {
        popover->popdown();
        setInputSequence(index, seq);
      });
      popoverBox->append(*entry);
    }
    popover->set_child(*popoverBox);
    menuButton->set_popover(*popover);
    inputBox->append(*menuButton);
  }
  box->append(*inputBox);

  // --- action type
  const auto entries = actionTypesFor(specialMove);
  std::vector<Glib::ustring> names;
  guint selected = 0;
  for (size_t i = 0; i < entries.size(); ++i) {
    names.emplace_back(_(entries[i].name));
    if (item.action && entries[i].type == item.action->type()) { selected = static_cast<guint>(i); }
  }
  auto* typeDropDown = Gtk::make_managed<Gtk::DropDown>(Gtk::StringList::create(names));
  typeDropDown->set_selected(selected);
  typeDropDown->set_valign(Gtk::Align::CENTER);
  typeDropDown->set_tooltip_text(_("Action type"));
  typeDropDown->property_selected().signal_changed().connect([this, index, typeDropDown, entries]() {
    const auto selection = typeDropDown->get_selected();
    if (selection < entries.size()) { setActionType(index, entries[selection].type); }
  });
  box->append(*typeDropDown);

  // --- action parameter
  if (item.action && item.action->type() == Action::Type::KeySequence) {
    const auto& ks = static_cast<const KeySequenceAction&>(*item.action).keySequence;
    auto* keyButton = Gtk::make_managed<Gtk::Button>();
    auto* keyLabel = Gtk::make_managed<Gtk::Label>();
    keyLabel->set_ellipsize(Pango::EllipsizeMode::END);
    keyLabel->set_max_width_chars(18);
    if (ks.empty()) {
      keyLabel->set_markup(std::format("<i>{}</i>", _("Set keys…")));
    } else {
      keyLabel->set_text(ks.toString());
    }
    keyButton->set_child(*keyLabel);
    keyButton->set_tooltip_text(_("Key sequence sent by the virtual keyboard"));
    keyButton->set_valign(Gtk::Align::CENTER);
    keyButton->signal_clicked().connect([this, index, keyButton]() {
      captureKeySequence(*keyButton, [this, index](const NativeKeySequence& sequence) {
        if (index >= m_items.size()) { return; }
        m_items[index].action = std::make_shared<KeySequenceAction>(sequence);
        commit();
        scheduleRebuild();
      });
    });
    box->append(*keyButton);
  }

  // --- remove
  auto* removeButton = Gtk::make_managed<Gtk::Button>();
  removeButton->set_icon_name("user-trash-symbolic");
  removeButton->add_css_class("flat");
  removeButton->set_valign(Gtk::Align::CENTER);
  removeButton->set_tooltip_text(_("Remove this mapping"));
  removeButton->signal_clicked().connect([this, index]() { removeItem(index); });
  box->append(*removeButton);

  auto* row = Gtk::make_managed<Gtk::ListBoxRow>();
  row->set_activatable(false);
  row->set_child(*box);
  return row;
}

// -------------------------------------------------------------------------------------------------
void InputMappingEditor::commit()
{
  InputMapConfig config;
  for (const auto& item : m_items) {
    if (item.sequence.empty() || !item.action) { continue; }
    config.insert_or_assign(item.sequence, MappedAction{item.action});
  }
  m_inputMapper->setConfiguration(std::move(config));
}

// -------------------------------------------------------------------------------------------------
void InputMappingEditor::addItem()
{
  m_items.push_back({{}, std::make_shared<KeySequenceAction>()});
  scheduleRebuild();
  startRecording(m_items.size() - 1);
}

// -------------------------------------------------------------------------------------------------
void InputMappingEditor::removeItem(size_t index)
{
  if (index >= m_items.size()) { return; }
  if (m_recordingIndex) { stopRecording(); }
  m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(index));
  commit();
  scheduleRebuild();
}

// -------------------------------------------------------------------------------------------------
void InputMappingEditor::setInputSequence(size_t index, const KeyEventSequence& sequence)
{
  if (index >= m_items.size()) { return; }
  auto& item = m_items[index];
  item.sequence = sequence;

  // Hold-move inputs can only scroll or change the volume, other inputs cannot.
  const bool specialMove = isSpecialMoveInput(sequence);
  const bool moveAction = item.action && isMoveAction(item.action->type());
  if (!specialMove && (moveAction || !item.action)) {
    item.action = makeAction(Action::Type::KeySequence);
  } else if (specialMove && !moveAction) {
    item.action = makeAction(Action::Type::ScrollVertical);
  }

  commit();
  scheduleRebuild();
}

// -------------------------------------------------------------------------------------------------
void InputMappingEditor::setActionType(size_t index, Action::Type type)
{
  if (index >= m_items.size()) { return; }
  auto& item = m_items[index];
  if (item.action && item.action->type() == type) { return; }
  item.action = makeAction(type);
  commit();
  scheduleRebuild();
}

// -------------------------------------------------------------------------------------------------
void InputMappingEditor::startRecording(size_t index)
{
  if (index >= m_items.size()) { return; }
  m_inputMapper->setRecordingMode(false);
  m_recorded.clear();
  m_recordingIndex = index;
  m_inputMapper->setRecordingMode(true);
  scheduleRebuild();
}

// -------------------------------------------------------------------------------------------------
void InputMappingEditor::stopRecording()
{
  m_inputMapper->setRecordingMode(false); // emits recordingModeChanged -> rows are rebuilt
}

} // namespace projecteur::ui
