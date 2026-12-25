// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "deviceinput.h"

#include "enum-helper.h"
#include "i18n.h"
#include "log.h"
#include "settings.h"
#include "timer.h"
#include "virtualdevice.h"

#include <algorithm>
#include <iterator>
#include <list>

#include <linux/input.h>

namespace projecteur {
namespace {
  using log::Category;

  // -----------------------------------------------------------------------------------------------
  void addKeyToString(std::string& str, std::string_view key)
  {
    if (key.empty()) { return; }
    if (!str.empty()) { str += '+'; }
    str += key;
  }

  // -----------------------------------------------------------------------------------------------
  KeyEventSequence makeSpecialKeyEventSequence(uint16_t code)
  {
    // Special key event with 3 button presses of the same key,
    // which should not be able with real events
    KeyEvent pressed{
      {EV_KEY, code, 1},
      {EV_KEY, code, 1},
      {EV_KEY, code, 1},
    };

    return KeyEventSequence{std::move(pressed)};
  }

  // -----------------------------------------------------------------------------------------------
  bool isMouseEvent(const input_event* input_events, size_t num)
  {
    if (num < 2) {
      // no events, or single SYN event
      return false;
    }

    const auto& ev = (input_events[0].type == EV_MSC) ? input_events[1] : input_events[0];
    return ev.type == EV_KEY && ev.code >= BTN_MISC && ev.code < KEY_OK;
  }

  // -----------------------------------------------------------------------------------------------
  // GVariant helpers (GLib C API, the results are wrapped in Glib::VariantBase)
  // -----------------------------------------------------------------------------------------------
  constexpr const char* KeyEventSequenceType = "aa(qqi)";
  constexpr const char* KeySequenceActionType = "(asaa(qqi)aq)";

  GVariant* keyEventSequenceToVariant(const KeyEventSequence& kes)
  {
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE(KeyEventSequenceType));
    for (const auto& ke : kes) {
      g_variant_builder_open(&builder, G_VARIANT_TYPE("a(qqi)"));
      for (const auto& e : ke) {
        g_variant_builder_add(&builder, "(qqi)", static_cast<guint16>(e.type),
                              static_cast<guint16>(e.code), static_cast<gint32>(e.value));
      }
      g_variant_builder_close(&builder);
    }
    return g_variant_builder_end(&builder);
  }

  KeyEventSequence keyEventSequenceFromVariant(GVariant* v)
  {
    KeyEventSequence kes;
    GVariantIter outer;
    g_variant_iter_init(&outer, v);
    while (GVariant* keyEventVariant = g_variant_iter_next_value(&outer)) {
      KeyEvent ke;
      GVariantIter inner;
      g_variant_iter_init(&inner, keyEventVariant);
      guint16 type = 0;
      guint16 code = 0;
      gint32 value = 0;
      while (g_variant_iter_next(&inner, "(qqi)", &type, &code, &value)) {
        ke.emplace_back(type, code, value);
      }
      g_variant_unref(keyEventVariant);
      kes.emplace_back(std::move(ke));
    }
    return kes;
  }

  bool isOfType(const Glib::VariantBase& v, const char* type)
  {
    return v.gobj() && g_variant_is_of_type(const_cast<GVariant*>(v.gobj()), G_VARIANT_TYPE(type));
  }
} // end anonymous namespace

// -------------------------------------------------------------------------------------------------
DeviceInputEvent::DeviceInputEvent(const struct input_event& ie)
  : type(ie.type), code(ie.code), value(ie.value) {}

bool DeviceInputEvent::operator==(const input_event& o) const {
  return type == o.type && code == o.code && value == o.value;
}

// -------------------------------------------------------------------------------------------------
std::string toString(const KeyEvent& ke)
{
  std::string result = "[";
  for (const auto& e : ke) { std::format_to(std::back_inserter(result), "{},", e); }
  result += ']';
  return result;
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<ScrollHorizontalAction> GlobalActions::scrollHorizontal()
{
  static auto scrollHorizontalAction = std::make_shared<ScrollHorizontalAction>();
  return scrollHorizontalAction;
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<ScrollVerticalAction> GlobalActions::scrollVertical()
{
  static auto scrollVerticalAction = std::make_shared<ScrollVerticalAction>();
  return scrollVerticalAction;
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<VolumeControlAction> GlobalActions::volumeControl()
{
  static auto volumeControlAction = std::make_shared<VolumeControlAction>();
  return volumeControlAction;
}

// -------------------------------------------------------------------------------------------------
Glib::VariantBase Action::toVariant() const
{
  // Actions without data store a placeholder (same as the former QDataStream format).
  return Glib::Variant<bool>::create(false);
}

// -------------------------------------------------------------------------------------------------
bool Action::loadVariant(const Glib::VariantBase& /* data */)
{
  return true;
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<Action> Action::create(Type type)
{
  switch (type) {
  case Type::KeySequence: return std::make_shared<KeySequenceAction>();
  case Type::CyclePresets: return std::make_shared<CyclePresetsAction>();
  case Type::ToggleSpotlight: return std::make_shared<ToggleSpotlightAction>();
  case Type::ScrollHorizontal: return std::make_shared<ScrollHorizontalAction>();
  case Type::ScrollVertical: return std::make_shared<ScrollVerticalAction>();
  case Type::VolumeControl: return std::make_shared<VolumeControlAction>();
  }
  return {};
}

// -------------------------------------------------------------------------------------------------
Glib::VariantBase KeySequenceAction::toVariant() const
{
  GVariantBuilder labels;
  g_variant_builder_init(&labels, G_VARIANT_TYPE_STRING_ARRAY);
  for (const auto& label : keySequence.keyLabels()) {
    g_variant_builder_add(&labels, "s", label.c_str());
  }

  GVariantBuilder modifiers;
  g_variant_builder_init(&modifiers, G_VARIANT_TYPE("aq"));
  for (const auto modifier : keySequence.nativeModifiers()) {
    g_variant_builder_add(&modifiers, "q", static_cast<guint16>(modifier));
  }

  return Glib::VariantBase(g_variant_new("(as@aa(qqi)aq)", &labels,
                                         keyEventSequenceToVariant(keySequence.nativeSequence()),
                                         &modifiers));
}

// -------------------------------------------------------------------------------------------------
bool KeySequenceAction::loadVariant(const Glib::VariantBase& data)
{
  if (!isOfType(data, KeySequenceActionType)) { return false; }
  auto* v = const_cast<GVariant*>(data.gobj());

  std::vector<std::string> labels;
  {
    GVariant* labelsVariant = g_variant_get_child_value(v, 0);
    gsize length = 0;
    const gchar** strv = g_variant_get_strv(labelsVariant, &length);
    labels.assign(strv, strv + length);
    g_free(strv);
    g_variant_unref(labelsVariant);
  }

  KeyEventSequence kes;
  {
    GVariant* kesVariant = g_variant_get_child_value(v, 1);
    kes = keyEventSequenceFromVariant(kesVariant);
    g_variant_unref(kesVariant);
  }

  std::vector<uint16_t> modifiers;
  {
    GVariant* modifiersVariant = g_variant_get_child_value(v, 2);
    gsize length = 0;
    const auto* data16 = static_cast<const guint16*>(
      g_variant_get_fixed_array(modifiersVariant, &length, sizeof(guint16)));
    if (data16 != nullptr) { modifiers.assign(data16, data16 + length); }
    g_variant_unref(modifiersVariant);
  }

  keySequence = NativeKeySequence(std::move(labels), std::move(modifiers), std::move(kes));
  return true;
}

// -------------------------------------------------------------------------------------------------
bool MappedAction::operator==(const MappedAction& o) const
{
  if (!action && !o.action) { return true; }
  if (!action || !o.action) { return false; }
  if (action->type() != o.action->type()) { return false; }

  switch (action->type()) {
  case Action::Type::KeySequence:
    return *static_cast<const KeySequenceAction*>(action.get())
           == *static_cast<const KeySequenceAction*>(o.action.get());
  case Action::Type::CyclePresets:
  case Action::Type::ToggleSpotlight:
  case Action::Type::ScrollHorizontal:
  case Action::Type::ScrollVertical:
  case Action::Type::VolumeControl:
    return true; // stateless actions of the same type are equal
  }

  return false;
}

// -------------------------------------------------------------------------------------------------
Glib::VariantBase toVariant(const InputMapConfig& config)
{
  GVariantBuilder builder;
  g_variant_builder_init(&builder, G_VARIANT_TYPE(InputMapConfigVariantType));
  for (const auto& [kes, mapped] : config)
  {
    if (!mapped.action) { continue; }
    const auto data = mapped.action->toVariant();
    g_variant_builder_add(&builder, "(@aa(qqi)uv)", keyEventSequenceToVariant(kes),
                          static_cast<guint32>(to_integral(mapped.action->type())),
                          const_cast<GVariant*>(data.gobj()));
  }
  return Glib::VariantBase(g_variant_builder_end(&builder));
}

// -------------------------------------------------------------------------------------------------
InputMapConfig inputMapConfigFromVariant(const Glib::VariantBase& v)
{
  InputMapConfig config;
  if (!isOfType(v, InputMapConfigVariantType)) {
    if (v.gobj()) {
      log::warning(Category::Input, "Ignoring input map configuration of unexpected type '{}'.",
                   v.get_type_string());
    }
    return config;
  }

  GVariantIter iter;
  g_variant_iter_init(&iter, const_cast<GVariant*>(v.gobj()));
  GVariant* kesVariant = nullptr;
  guint32 type = 0;
  GVariant* data = nullptr;
  while (g_variant_iter_next(&iter, "(@aa(qqi)uv)", &kesVariant, &type, &data))
  {
    auto kes = keyEventSequenceFromVariant(kesVariant);
    g_variant_unref(kesVariant);
    const Glib::VariantBase actionData(data); // takes ownership

    auto action = Action::create(to_enum<Action::Type>(type));
    if (!action || kes.empty()) {
      log::warning(Category::Input, "Skipping input map entry with unknown action type {}.", type);
      continue;
    }
    if (!action->loadVariant(actionData)) {
      log::warning(Category::Input, "Skipping malformed input map entry ({}).",
                   toString(action->type()));
      continue;
    }
    config.emplace(std::move(kes), MappedAction{std::move(action)});
  }
  return config;
}

// -------------------------------------------------------------------------------------------------
namespace {
  struct KeyEventItem {
    explicit KeyEventItem(KeyEvent ke = {}) : keyEvent(std::move(ke)) {}
    const KeyEvent keyEvent;
    std::shared_ptr<Action> action;
    std::vector<KeyEventItem*> nextMap;
  };

  struct DeviceKeyMap
  {
    explicit DeviceKeyMap(const InputMapConfig& config = {}) { reconfigure(config); }

    enum Result : uint8_t {
      Miss, Valid, Hit, PartialHit
    };

    Result feed(const struct input_event input_events[], size_t num);

    [[nodiscard]] auto state() const { return m_pos; }
    void resetState();
    void reconfigure(const InputMapConfig& config = {});
    [[nodiscard]] bool hasConfig() const { return !m_rootItem.nextMap.empty(); }

  private:
    std::list<KeyEventItem> m_items;
    KeyEventItem m_rootItem;
    const KeyEventItem* m_pos = &m_rootItem;
  };
} // end anonymous namespace

// -------------------------------------------------------------------------------------------------
DeviceKeyMap::Result DeviceKeyMap::feed(const struct input_event input_events[], size_t num)
{
  if (!hasConfig()) { return Result::Miss; }
  if (!m_pos) { return Result::Miss; }

  const KeyEvent ke(input_events, input_events + num);
  const auto& nextMap = m_pos->nextMap;
  const auto find_it = std::ranges::find_if(nextMap, [&ke](const KeyEventItem* next) {
    return next && ke == next->keyEvent;
  });

  if (find_it == nextMap.cend()) { return Result::Miss; }

  m_pos = *find_it;

  // Last KeyEvent in possible sequence...
  if (m_pos->nextMap.empty()) {
    return Result::Hit;
  }

  // KeyEvent in Sequence has action attached, but there are other possible sequences...
  if (m_pos->action) {
    return Result::PartialHit;
  }

  return Result::Valid;
}

// -------------------------------------------------------------------------------------------------
void DeviceKeyMap::resetState()
{
  m_pos = &m_rootItem;
}

// -------------------------------------------------------------------------------------------------
void DeviceKeyMap::reconfigure(const InputMapConfig& config)
{
  // -- clear maps + state
  resetState();
  m_rootItem.nextMap.clear();
  m_items.clear();

  // -- fill keymaps
  for (const auto& [kes, mappedAction] : config)
  {
    // sanity check
    if (!mappedAction.action) { continue; }

    KeyEventItem* current = &m_rootItem;

    for (size_t i = 0; i < kes.size(); ++i) {
      const auto& keyEvent = kes[i];
      const auto it = std::ranges::find_if(current->nextMap, [&keyEvent](const KeyEventItem* item) {
        return item && item->keyEvent == keyEvent;
      });

      KeyEventItem* const previous = current;

      if (it != current->nextMap.cend()) {
        current = *it;
      }
      else {
        // Create new item if not found and link previous to current
        current = &m_items.emplace_back(keyEvent);
        previous->nextMap.push_back(current);
      }

      // if last item in key event sequence
      if (i == kes.size() - 1) {
        current->action = mappedAction.action;
      }
    }
  }
}

// -------------------------------------------------------------------------------------------------
// -------------------------------------------------------------------------------------------------
NativeKeySequence::NativeKeySequence(std::vector<std::string> keyLabels,
                                     std::vector<uint16_t> nativeModifiers,
                                     KeyEventSequence kes)
  : m_keyLabels(std::move(keyLabels))
  , m_nativeSequence(std::move(kes))
  , m_nativeModifiers(std::move(nativeModifiers))
{}

// -------------------------------------------------------------------------------------------------
void NativeKeySequence::clear()
{
  m_keyLabels.clear();
  m_nativeModifiers.clear();
  m_nativeSequence.clear();
}

// -------------------------------------------------------------------------------------------------
size_t NativeKeySequence::count() const
{
  return std::max(m_keyLabels.size(), m_nativeModifiers.size());
}

// -------------------------------------------------------------------------------------------------
std::string NativeKeySequence::toString() const
{
  std::string seqString;
  const size_t size = count();
  for (size_t i = 0; i < size; ++i)
  {
    if (i > 0) { seqString += ", "; }
    seqString += toString(i < m_keyLabels.size() ? m_keyLabels[i] : std::string{},
                          i < m_nativeModifiers.size() ? m_nativeModifiers[i]
                                                       : uint16_t{Modifier::NoModifier});
  }
  return seqString;
}

// -------------------------------------------------------------------------------------------------
std::string NativeKeySequence::modifiersToString(uint16_t nativeModifiers)
{
  std::string keyStr;
  const auto has = [nativeModifiers](uint16_t m) { return (nativeModifiers & m) == m; };

  if (has(Modifier::LeftMeta) || has(Modifier::RightMeta)) { addKeyToString(keyStr, "Super"); }
  if (has(Modifier::LeftCtrl) || has(Modifier::RightCtrl)) { addKeyToString(keyStr, "Ctrl"); }
  if (has(Modifier::LeftAlt)) { addKeyToString(keyStr, "Alt"); }
  if (has(Modifier::RightAlt)) { addKeyToString(keyStr, "AltGr"); }
  if (has(Modifier::LeftShift) || has(Modifier::RightShift)) { addKeyToString(keyStr, "Shift"); }
  return keyStr;
}

// -------------------------------------------------------------------------------------------------
std::string NativeKeySequence::toString(const std::string& keyLabel, uint16_t nativeModifiers)
{
  // A label from the UI already contains the modifiers (GTK accelerator label). Labels are only
  // empty for manually created, modifier-only key sequences.
  if (!keyLabel.empty()) { return keyLabel; }
  return modifiersToString(nativeModifiers);
}

// -------------------------------------------------------------------------------------------------
void NativeKeySequence::swap(NativeKeySequence& other) noexcept
{
  m_keyLabels.swap(other.m_keyLabels);
  m_nativeSequence.swap(other.m_nativeSequence);
  m_nativeModifiers.swap(other.m_nativeModifiers);
}

namespace {
  // Create a predefined key sequence: modifier + key pressed, then released.
  NativeKeySequence makePredefined(std::string label, uint16_t modifier, uint16_t modifierCode,
                                   uint16_t keyCode = 0)
  {
    KeyEvent pressed;
    KeyEvent released;
    pressed.emplace_back(EV_KEY, modifierCode, 1);
    released.emplace_back(EV_KEY, modifierCode, 0);
    if (keyCode != 0) {
      pressed.emplace_back(EV_KEY, keyCode, 1);
      released.emplace_back(EV_KEY, keyCode, 0);
    }
    pressed.emplace_back(EV_SYN, SYN_REPORT, 0);
    released.emplace_back(EV_SYN, SYN_REPORT, 0);

    std::vector<std::string> labels;
    if (!label.empty()) { labels.push_back(std::move(label)); }
    return NativeKeySequence(std::move(labels), {modifier},
                             KeyEventSequence{std::move(pressed), std::move(released)});
  }
} // namespace

// -------------------------------------------------------------------------------------------------
const NativeKeySequence& NativeKeySequence::predefined::altTab()
{
  static const auto ks = makePredefined("Alt+Tab", NativeKeySequence::LeftAlt, KEY_LEFTALT, KEY_TAB);
  return ks;
}

// -------------------------------------------------------------------------------------------------
const NativeKeySequence& NativeKeySequence::predefined::altF4()
{
  static const auto ks = makePredefined("Alt+F4", NativeKeySequence::LeftAlt, KEY_LEFTALT, KEY_F4);
  return ks;
}

// -------------------------------------------------------------------------------------------------
const NativeKeySequence& NativeKeySequence::predefined::meta()
{
  static const auto ks = makePredefined({}, NativeKeySequence::LeftMeta, KEY_LEFTMETA);
  return ks;
}

// -------------------------------------------------------------------------------------------------
const char* toString(Action::Type at, bool withClass)
{
  using Type = Action::Type;
  switch (at) {
    ENUM_CASE_STRINGIFY3(Type, KeySequence, withClass);
    ENUM_CASE_STRINGIFY3(Type, CyclePresets, withClass);
    ENUM_CASE_STRINGIFY3(Type, ToggleSpotlight, withClass);
    ENUM_CASE_STRINGIFY3(Type, ScrollHorizontal, withClass);
    ENUM_CASE_STRINGIFY3(Type, ScrollVertical, withClass);
    ENUM_CASE_STRINGIFY3(Type, VolumeControl, withClass);
  }
  return withClass ? "Type::(unknown)" : "(unknown)";
}

// -------------------------------------------------------------------------------------------------
// -------------------------------------------------------------------------------------------------
struct InputMapper::Impl
{
  Impl(InputMapper* parent,
       std::shared_ptr<VirtualDevice> virtualMouse,
       std::shared_ptr<VirtualDevice> virtualKeyboard);

  void sequenceTimeout();
  void resetState();
  void record(const struct input_event input_events[], size_t num);
  void emitNativeKeySequence(const NativeKeySequence& ks);
  void execAction(const std::shared_ptr<Action>& action, DeviceKeyMap::Result r);
  [[nodiscard]] bool hasVirtualDevices() const;

  void forwardEvents(const struct input_event input_events[], size_t num);
  void forwardEvents(const std::vector<struct input_event>& input_events);

  InputMapper* m_parent = nullptr;

  // virtual devices can be empty shared_ptr's if app is started without uinput
  std::shared_ptr<VirtualDevice> m_vmouse;
  std::shared_ptr<VirtualDevice> m_vkeyboard;

  Timer m_seqTimer;
  DeviceKeyMap m_keymap;

  std::pair<DeviceKeyMap::Result, const KeyEventItem*> m_lastState{};
  std::vector<input_event> m_events;
  InputMapConfig m_config;
  bool m_recordingMode = false;

  SpecialMoveInputs m_specialMoveInputs;
};

// -------------------------------------------------------------------------------------------------
InputMapper::Impl::Impl(InputMapper* parent,
                        std::shared_ptr<VirtualDevice> virtualMouse,
                        std::shared_ptr<VirtualDevice> virtualKeyboard)
  : m_parent(parent)
  , m_vmouse(std::move(virtualMouse))
  , m_vkeyboard(std::move(virtualKeyboard))
  , m_seqTimer(std::chrono::milliseconds(Settings::DefaultInputSequenceInterval), true)
{
  m_seqTimer.timeout.connect([this]() { sequenceTimeout(); });
}

// -------------------------------------------------------------------------------------------------
bool InputMapper::Impl::hasVirtualDevices() const
{
  return m_vmouse && m_vkeyboard;
}

// -------------------------------------------------------------------------------------------------
void InputMapper::Impl::execAction(const std::shared_ptr<Action>& action, DeviceKeyMap::Result r)
{
  if (!action || action->empty()) { return; }

  log::debug(Category::Input, "Input map execAction, type = {}, partial_hit = {}",
             toString(action->type()), r == DeviceKeyMap::Result::PartialHit);

  if (action->type() == Action::Type::KeySequence)
  {
    const auto* keySequenceAction = static_cast<const KeySequenceAction*>(action.get());
    log::debug(Category::Input, "Emitting Key Sequence: {}", keySequenceAction->keySequence.toString());
    emitNativeKeySequence(keySequenceAction->keySequence);
  }
  else
  {
    m_parent->actionMapped.emit(action);
  }
}

// -------------------------------------------------------------------------------------------------
void InputMapper::Impl::sequenceTimeout()
{
  if (m_recordingMode)
  {
    m_parent->recordingFinished.emit(false);
    return;
  }

  if (m_lastState.first == DeviceKeyMap::Result::Valid) {
    // Last input event was part of a valid key sequence, but timeout hit
    // So we emit our stored event so far to the virtual device
    if (hasVirtualDevices() && !m_events.empty())
    {
      forwardEvents(m_events);
    }
    resetState();
  }
  else if (m_lastState.first == DeviceKeyMap::Result::PartialHit) {
    // Last input could have triggered an action, but we needed to wait for the timeout, since
    // other sequences could have been possible.
    if (m_lastState.second)
    {
      execAction(m_lastState.second->action, DeviceKeyMap::Result::PartialHit);
    }
    else if (hasVirtualDevices() && !m_events.empty())
    {
      // TODO differentiate between mouse and keyboard events
      forwardEvents(m_events);
      m_events.clear();
    }
    resetState();
  }
}

// -------------------------------------------------------------------------------------------------
void InputMapper::Impl::resetState()
{
  m_keymap.resetState();
  m_events.clear();
}

// -------------------------------------------------------------------------------------------------
void InputMapper::Impl::emitNativeKeySequence(const NativeKeySequence& ks)
{
  if (!m_vkeyboard) { return; }

  std::vector<input_event> events;
  events.reserve(5); // up to 3 modifier keys + 1 key + 1 syn event
  for (const auto& ke : ks.nativeSequence())
  {
    for (const auto& ie : ke) {
      events.emplace_back(input_event{{}, ie.type, ie.code, ie.value});
    }
    m_vkeyboard->emitEvents(events);
    events.clear();
  }
}

// -------------------------------------------------------------------------------------------------
void InputMapper::Impl::record(const struct input_event input_events[], size_t num)
{
  const KeyEvent ev(input_events, input_events + num);

  if (!m_seqTimer.isActive()) {
    m_parent->recordingStarted.emit();
  }
  m_seqTimer.start();
  m_parent->keyEventRecorded.emit(ev);
}

// -------------------------------------------------------------------------------------------------
void InputMapper::Impl::forwardEvents(const std::vector<struct input_event>& input_events)
{
  forwardEvents(input_events.data(), input_events.size());
}

// -------------------------------------------------------------------------------------------------
void InputMapper::Impl::forwardEvents(const struct input_event input_events[], size_t num)
{
  if (!hasVirtualDevices()) { return; }

  const input_event* beg = input_events;
  const input_event* const end = input_events + num;

  const auto isSyn = [](const input_event& e) { return e.type == EV_SYN; };

  // handle each part separated by a SYN event
  const input_event* syn = std::find_if(beg, end, isSyn);

  while (syn != end) {
    const auto len = static_cast<size_t>(std::distance(beg, syn) + 1);

    if (isMouseEvent(beg, len)) {
      m_vmouse->emitEvents(beg, len);
    } else {
      m_vkeyboard->emitEvents(beg, len);
    }

    beg = syn + 1;
    syn = std::find_if(beg, end, isSyn);
  }
}

// -------------------------------------------------------------------------------------------------
// -------------------------------------------------------------------------------------------------
InputMapper::InputMapper(std::shared_ptr<VirtualDevice> virtualMouse,
                         std::shared_ptr<VirtualDevice> virtualKeyboard)
  : impl(std::make_unique<Impl>(this, std::move(virtualMouse), std::move(virtualKeyboard)))
{}

// -------------------------------------------------------------------------------------------------
InputMapper::~InputMapper() = default;

// -------------------------------------------------------------------------------------------------
std::shared_ptr<VirtualDevice> InputMapper::virtualMouse() const
{
  return impl->m_vmouse;
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<VirtualDevice> InputMapper::virtualKeyboard() const
{
  return impl->m_vkeyboard;
}

// -------------------------------------------------------------------------------------------------
bool InputMapper::hasVirtualDevice() const
{
  return impl->hasVirtualDevices();
}

// -------------------------------------------------------------------------------------------------
bool InputMapper::recordingMode() const
{
  return impl->m_recordingMode;
}

// -------------------------------------------------------------------------------------------------
void InputMapper::setRecordingMode(bool recording)
{
  if (impl->m_recordingMode == recording) { return; }

  const auto wasRecording = (impl->m_recordingMode && impl->m_seqTimer.isActive());
  impl->m_recordingMode = recording;

  if (wasRecording) { recordingFinished.emit(true); }
  impl->m_seqTimer.stop();
  resetState();
  recordingModeChanged.emit(impl->m_recordingMode);
}

// -------------------------------------------------------------------------------------------------
int InputMapper::keyEventInterval() const
{
  return static_cast<int>(impl->m_seqTimer.interval().count());
}

// -------------------------------------------------------------------------------------------------
void InputMapper::setKeyEventInterval(int interval)
{
  constexpr auto range = Settings::Ranges::inputSequenceInterval;
  impl->m_seqTimer.setInterval(std::chrono::milliseconds(std::clamp(interval, range.min, range.max)));
}

// -------------------------------------------------------------------------------------------------
void InputMapper::addEvents(const input_event* input_events, size_t num)
{
  if (num == 0 || !hasVirtualDevice()) { return; }

  // If no key mapping is configured ...
  if (!impl->m_recordingMode && !impl->m_keymap.hasConfig()) {
    // ... forward events to virtual device
    impl->forwardEvents(input_events, num);
    return;
  }

  if (input_events[num - 1].type != EV_SYN) {
    log::warning(Category::Input, "Input mapper expects events separated by SYN event.");
    return;
  }

  if (num == 1) {
    log::warning(Category::Input, "Ignoring single SYN event received.");
    return;
  }

  // For mouse button press ignore MSC_SCAN events
  if (num == 3
      && input_events[1].type == EV_KEY
      && (input_events[1].code == BTN_LEFT
          || input_events[1].code == BTN_RIGHT
          || input_events[1].code == BTN_MIDDLE)
      && input_events[0].type == EV_MSC && input_events[0].code == MSC_SCAN)
  {
    ++input_events;
    --num;
  }

  if (impl->m_recordingMode)
  {
    log::debug(Category::Input, "Recorded device event: {}",
               toString(KeyEvent(input_events, input_events + num - 1)));
    impl->record(input_events, num - 1); // exclude closing syn event for recording
    return;
  }

  const auto res = impl->m_keymap.feed(input_events, num - 1); // exclude syn event for keymap feed

  // Add current events to the buffered events
  impl->m_events.insert(impl->m_events.end(), input_events, input_events + num);

  if (res == DeviceKeyMap::Result::Miss)
  { // key sequence miss, send all buffered events so far
    impl->m_seqTimer.stop();
    impl->forwardEvents(impl->m_events);
    impl->resetState();
  }
  else if (res == DeviceKeyMap::Result::Hit)
  { // Found a valid key sequence
    impl->m_seqTimer.stop();
    if (const auto* pos = impl->m_keymap.state()) {
      impl->execAction(pos->action, res);
    }
    else {
      impl->forwardEvents(impl->m_events);
    }

    impl->resetState();
  }
  else if (res == DeviceKeyMap::Result::Valid || res == DeviceKeyMap::Result::PartialHit)
  { // KeyEvent is either a part of valid key sequence or Partial Hit.
    // In both case, save the current state and start timer
    impl->m_lastState = std::make_pair(res, impl->m_keymap.state());
    impl->m_seqTimer.start();
  }
}

// -------------------------------------------------------------------------------------------------
void InputMapper::addEvents(const KeyEvent& key_event)
{
  if (key_event.empty()) {
    addEvents(nullptr, 0);
    return;
  }

  // Check if key_event does have SYN event at end
  const bool hasLastSYN = (key_event.back().type == EV_SYN);

  std::vector<struct input_event> events;
  events.reserve(key_event.size() + (hasLastSYN ? 0 : 1));
  for (const auto& e : key_event) {
    events.emplace_back(input_event{{}, e.type, e.code, e.value});
  }

  if (!hasLastSYN) { events.emplace_back(input_event{{}, EV_SYN, SYN_REPORT, 0}); }

  addEvents(events.data(), events.size());
}

// -------------------------------------------------------------------------------------------------
void InputMapper::resetState()
{
  impl->resetState();
}

// -------------------------------------------------------------------------------------------------
void InputMapper::setConfiguration(const InputMapConfig& config)
{
  if (config == impl->m_config) { return; }

  impl->m_config = config;
  impl->resetState();
  impl->m_keymap.reconfigure(impl->m_config);
  configurationChanged.emit();
}

// -------------------------------------------------------------------------------------------------
void InputMapper::setConfiguration(InputMapConfig&& config)
{
  if (config == impl->m_config) { return; }

  impl->m_config.swap(config);
  impl->resetState();
  impl->m_keymap.reconfigure(impl->m_config);
  configurationChanged.emit();
}

// -------------------------------------------------------------------------------------------------
const InputMapConfig& InputMapper::configuration() const
{
  return impl->m_config;
}

// -------------------------------------------------------------------------------------------------
const InputMapper::SpecialMoveInputs& InputMapper::specialMoveInputs() const
{
  return impl->m_specialMoveInputs;
}

// -------------------------------------------------------------------------------------------------
void InputMapper::setSpecialMoveInputs(SpecialMoveInputs moveInputs)
{
  impl->m_specialMoveInputs = std::move(moveInputs);
}

// -------------------------------------------------------------------------------------------------
namespace SpecialKeys
{
// -------------------------------------------------------------------------------------------------
// Functions that provide all special event sequences for a device.
// Currently, special event seqences are only defined for the Logitech Spotlight device.
// Move type Key Sequences for the device are stored in
// InputMapper::Impl::m_specialMoveInputs by SubHidppConnection::updateDeviceFlags.
const std::map<Key, SpecialKeyEventSeqInfo>& keyEventSequenceMap()
{
  static const std::map<Key, SpecialKeyEventSeqInfo> keyMap{
    {Key::NextHold, {i18n("Next Hold"),
      KeyEventSequence{{{EV_KEY, to_integral(Key::NextHold), 1}}}}},
    {Key::BackHold, {i18n("Back Hold"),
      KeyEventSequence{{{EV_KEY, to_integral(Key::BackHold), 1}}}}},
    {Key::NextHoldMove, {i18n("Next Hold Move"),
      makeSpecialKeyEventSequence(to_integral(Key::NextHoldMove))}},
    {Key::BackHoldMove, {i18n("Back Hold Move"),
      makeSpecialKeyEventSequence(to_integral(Key::BackHoldMove))}},
  };
  return keyMap;
}

// -------------------------------------------------------------------------------------------------
const SpecialKeyEventSeqInfo& eventSequenceInfo(SpecialKeys::Key key)
{
  if (const auto it = keyEventSequenceMap().find(key); it != keyEventSequenceMap().cend()) {
    return it->second;
  }

  static const SpecialKeyEventSeqInfo notFound;
  return notFound;
}

// -------------------------------------------------------------------------------------------------
const SpecialKeyEventSeqInfo& logitechSpotlightHoldMove(const KeyEventSequence& inputSequence)
{
  const auto& specialKeysMap = SpecialKeys::keyEventSequenceMap();
  for (const auto key : {SpecialKeys::Key::BackHoldMove, SpecialKeys::Key::NextHoldMove})
  {
    const auto it = specialKeysMap.find(key);
    if (it != specialKeysMap.cend() && it->second.keyEventSeq == inputSequence) {
      return it->second;
    }
  }

  static const SpecialKeyEventSeqInfo notFound;
  return notFound;
}

} // end namespace SpecialKeys
} // namespace projecteur
