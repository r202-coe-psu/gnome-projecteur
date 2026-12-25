// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <compare>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <glibmm/variant.h>
#include <sigc++/sigc++.h>

struct input_event;

namespace projecteur {

class VirtualDevice;

// -------------------------------------------------------------------------------------------------
/// This is basically the input_event struct from linux/input.h without the time member
struct DeviceInputEvent
{
  DeviceInputEvent() = default;
  constexpr DeviceInputEvent(uint16_t type, uint16_t code, int32_t value)
    : type(type), code(code), value(value) {}
  DeviceInputEvent(const struct input_event& ie); // NOLINT(google-explicit-constructor)

  uint16_t type = 0;
  uint16_t code = 0;
  int32_t value = 0;

  friend auto operator<=>(const DeviceInputEvent&, const DeviceInputEvent&) = default;
  friend bool operator==(const DeviceInputEvent&, const DeviceInputEvent&) = default;
  bool operator==(const struct input_event& o) const;
};

// -------------------------------------------------------------------------------------------------
/// KeyEvent is a sequence of DeviceInputEvent.
using KeyEvent = std::vector<DeviceInputEvent>;

/// KeyEventSequence is a sequence of KeyEvents.
using KeyEventSequence = std::vector<KeyEvent>;

/// e.g. "[{1, 28, 1},{0, 0, 0},]" - for debug output.
[[nodiscard]] std::string toString(const KeyEvent& ke);

// -------------------------------------------------------------------------------------------------
// Some inputs from Logitech Spotlight device (like Next Hold and Back Hold events) are not a valid
// input event (input_event in linux/input.h) in a conventional sense. They are communicated
// via HID++ messages from the device. Using the input mapper we need to
// reserve some KeyEventSequence for these events. These KeyEventSequence should be designed in
// such a way that they cannot interfere with other valid input events from the device.
namespace SpecialKeys
{
  enum class Key : uint16_t {
    NextHold     = 0x0e10,
    BackHold     = 0x0e11,
    NextHoldMove = 0x0ff0,
    BackHoldMove = 0x0ff1,
  };

  struct SpecialKeyEventSeqInfo {
    std::string name; ///< translated display name
    KeyEventSequence keyEventSeq;
  };

  const SpecialKeyEventSeqInfo& logitechSpotlightHoldMove(const KeyEventSequence& inputSequence);
  const SpecialKeyEventSeqInfo& eventSequenceInfo(SpecialKeys::Key key);
  const std::map<Key, SpecialKeyEventSeqInfo>& keyEventSequenceMap();
} // namespace SpecialKeys

// -------------------------------------------------------------------------------------------------
/// A keyboard shortcut sequence (up to 4 key combinations) that can be emitted on the virtual
/// keyboard. It stores a display label per key combination (e.g. "Ctrl+Alt+T", produced by the
/// UI from GTK accelerators) and the native evdev events to emit.
class NativeKeySequence
{
public:
  enum Modifier : uint16_t {
    NoModifier  = 0,
    LeftCtrl    = 1 << 0,
    RightCtrl   = 1 << 1,
    LeftAlt     = 1 << 2,
    RightAlt    = 1 << 3,
    LeftShift   = 1 << 4,
    RightShift  = 1 << 5,
    LeftMeta    = 1 << 6,
    RightMeta   = 1 << 7,
  };

  static constexpr size_t MaxKeyCount = 4;

  NativeKeySequence() = default;
  /// @param keyLabels      display label per key combination, an empty label is derived from
  ///                       the native modifiers (for modifier-only combinations like "Super")
  /// @param nativeModifiers Modifier bit set per key combination
  /// @param kes            native key events (press + release event per key combination)
  NativeKeySequence(std::vector<std::string> keyLabels, std::vector<uint16_t> nativeModifiers,
                    KeyEventSequence kes);

  friend bool operator==(const NativeKeySequence&, const NativeKeySequence&) = default;

  void swap(NativeKeySequence& other) noexcept;
  [[nodiscard]] size_t count() const;
  [[nodiscard]] bool empty() const { return count() == 0; }
  [[nodiscard]] const std::vector<std::string>& keyLabels() const { return m_keyLabels; }
  [[nodiscard]] const KeyEventSequence& nativeSequence() const { return m_nativeSequence; }
  [[nodiscard]] const std::vector<uint16_t>& nativeModifiers() const { return m_nativeModifiers; }
  /// Human readable representation, e.g. "Ctrl+C, Ctrl+V"
  [[nodiscard]] std::string toString() const;

  void clear();

  /// Label for a single key combination, e.g. ("T", LeftCtrl|LeftAlt) -> "Ctrl+Alt+T".
  [[nodiscard]] static std::string toString(const std::string& keyLabel, uint16_t nativeModifiers);
  /// Label for a modifier set only, e.g. LeftCtrl|LeftShift -> "Ctrl+Shift".
  [[nodiscard]] static std::string modifiersToString(uint16_t nativeModifiers);

  struct predefined {
    static const NativeKeySequence& altTab();
    static const NativeKeySequence& altF4();
    static const NativeKeySequence& meta();
  };

private:
  std::vector<std::string> m_keyLabels;
  KeyEventSequence m_nativeSequence;
  std::vector<uint16_t> m_nativeModifiers;
};

// -------------------------------------------------------------------------------------------------
struct Action
{
  enum class Type : uint32_t {
    KeySequence = 1,
    CyclePresets = 2,
    ToggleSpotlight = 3,
    ScrollHorizontal = 11,
    ScrollVertical = 12,
    VolumeControl = 13,
  };

  virtual ~Action() = default;

  [[nodiscard]] virtual Type type() const = 0;
  [[nodiscard]] virtual bool empty() const = 0;
  /// Serialized action data (the `v` of an input map entry).
  [[nodiscard]] virtual Glib::VariantBase toVariant() const;
  /// Load action data, returns false for malformed data.
  virtual bool loadVariant(const Glib::VariantBase& data);

  /// Create an action of the given type with default data (nullptr for unknown types).
  [[nodiscard]] static std::shared_ptr<Action> create(Type type);
};

// -------------------------------------------------------------------------------------------------
[[nodiscard]] const char* toString(Action::Type at, bool withClass = true);

// -------------------------------------------------------------------------------------------------
struct KeySequenceAction : public Action
{
  KeySequenceAction() = default;
  explicit KeySequenceAction(NativeKeySequence ks) : keySequence(std::move(ks)) {}
  Type type() const override { return Type::KeySequence; }
  bool empty() const override { return keySequence.empty(); }
  Glib::VariantBase toVariant() const override;
  bool loadVariant(const Glib::VariantBase& data) override;
  bool operator==(const KeySequenceAction& o) const { return keySequence == o.keySequence; }

  NativeKeySequence keySequence;
};

// -------------------------------------------------------------------------------------------------
struct CyclePresetsAction : public Action
{
  Type type() const override { return Type::CyclePresets; }
  bool empty() const override { return false; }
  bool operator==(const CyclePresetsAction&) const { return true; }
};

// -------------------------------------------------------------------------------------------------
struct ToggleSpotlightAction : public Action
{
  Type type() const override { return Type::ToggleSpotlight; }
  bool empty() const override { return false; }
  bool operator==(const ToggleSpotlightAction&) const { return true; }
};

// -------------------------------------------------------------------------------------------------
struct ScrollHorizontalAction : public Action
{
  Type type() const override { return Type::ScrollHorizontal; }
  bool empty() const override { return false; }
  bool operator==(const ScrollHorizontalAction&) const { return true; }

  int param = 0; ///< runtime value, not serialized
};

// -------------------------------------------------------------------------------------------------
struct ScrollVerticalAction : public Action
{
  Type type() const override { return Type::ScrollVertical; }
  bool empty() const override { return false; }
  bool operator==(const ScrollVerticalAction&) const { return true; }

  int param = 0; ///< runtime value, not serialized
};

// -------------------------------------------------------------------------------------------------
struct VolumeControlAction : public Action
{
  Type type() const override { return Type::VolumeControl; }
  bool empty() const override { return false; }
  bool operator==(const VolumeControlAction&) const { return true; }

  int param = 0; ///< runtime value, not serialized
};

// -------------------------------------------------------------------------------------------------
namespace GlobalActions {
  std::shared_ptr<ScrollHorizontalAction> scrollHorizontal();
  std::shared_ptr<ScrollVerticalAction> scrollVertical();
  std::shared_ptr<VolumeControlAction> volumeControl();
} // namespace GlobalActions

// -------------------------------------------------------------------------------------------------
struct MappedAction
{
  bool operator==(const MappedAction& o) const;
  std::shared_ptr<Action> action;
};

// -------------------------------------------------------------------------------------------------
class InputMapConfig : public std::map<KeyEventSequence, MappedAction> {};

/// Serialize an input map configuration, GVariant type "a(aa(qqi)uv)": an array of
/// (device key event sequence, action type, action data).
[[nodiscard]] Glib::VariantBase toVariant(const InputMapConfig& config);
/// Deserialize an input map configuration. Tolerant: malformed entries are skipped.
[[nodiscard]] InputMapConfig inputMapConfigFromVariant(const Glib::VariantBase& v);

/// GVariant type string of a serialized InputMapConfig.
inline constexpr const char* InputMapConfigVariantType = "a(aa(qqi)uv)";

// -------------------------------------------------------------------------------------------------
class InputMapper : public sigc::trackable
{
public:
  InputMapper(std::shared_ptr<VirtualDevice> virtualMouse,
              std::shared_ptr<VirtualDevice> virtualKeyboard);
  ~InputMapper();

  InputMapper(const InputMapper&) = delete;
  InputMapper& operator=(const InputMapper&) = delete;

  void resetState(); // Reset any stored sequence state.

  // input_events = complete sequence including SYN event
  void addEvents(const struct input_event input_events[], size_t num);
  void addEvents(const KeyEvent& key_events);

  [[nodiscard]] bool recordingMode() const;
  void setRecordingMode(bool recording);

  [[nodiscard]] int keyEventInterval() const;
  void setKeyEventInterval(int interval);

  using SpecialMoveInputs = std::vector<SpecialKeys::SpecialKeyEventSeqInfo>;
  [[nodiscard]] const SpecialMoveInputs& specialMoveInputs() const;
  void setSpecialMoveInputs(SpecialMoveInputs moveInputs);

  [[nodiscard]] std::shared_ptr<VirtualDevice> virtualMouse() const;
  [[nodiscard]] std::shared_ptr<VirtualDevice> virtualKeyboard() const;
  [[nodiscard]] bool hasVirtualDevice() const;

  void setConfiguration(const InputMapConfig& config);
  void setConfiguration(InputMapConfig&& config);
  [[nodiscard]] const InputMapConfig& configuration() const;

  // --- signals
  sigc::signal<void()> configurationChanged;
  sigc::signal<void(bool)> recordingModeChanged;
  sigc::signal<void(const KeyEvent&)> keyEventRecorded;
  /// Right before first key event recorded
  sigc::signal<void()> recordingStarted;
  /// After key sequence interval timer timeout or max sequence length reached.
  /// `canceled` is true if recordingMode was set to false instead of interval time out.
  sigc::signal<void(bool canceled)> recordingFinished;
  sigc::signal<void(const std::shared_ptr<Action>&)> actionMapped;

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

} // namespace projecteur

// -------------------------------------------------------------------------------------------------
template <>
struct std::formatter<projecteur::DeviceInputEvent> : std::formatter<std::string_view>
{
  auto format(const projecteur::DeviceInputEvent& ie, std::format_context& ctx) const
  {
    return std::format_to(ctx.out(), "{{{}, {}, {}}}", ie.type, ie.code, ie.value);
  }
};
