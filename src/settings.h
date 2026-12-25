// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "device-defs.h"

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <giomm/settings.h>
#include <sigc++/sigc++.h>

namespace projecteur {

class InputMapConfig;

/// GSettings backed application settings.
///
/// Spotlight appearance keys are read live by the GNOME Shell extension straight from GSettings;
/// the preferences window binds widgets to them with Gio::Settings::bind(). This class adds the
/// structured parts on top: presets, per-device settings and `projecteur -c key=value` commands.
class Settings : public sigc::trackable
{
public:
  static constexpr const char* SchemaId = "org.projecteur.Projecteur";

  /// GSettings key names (shared with the extension and the preferences UI).
  struct Key {
    static constexpr const char* ShowSpotShade = "show-spot-shade";
    static constexpr const char* SpotSize = "spot-size";
    static constexpr const char* SpotShape = "spot-shape";
    static constexpr const char* SpotRotation = "spot-rotation";
    static constexpr const char* ShapeSquareRadius = "shape-square-radius";
    static constexpr const char* ShapeStarPoints = "shape-star-points";
    static constexpr const char* ShapeStarInnerRadius = "shape-star-inner-radius";
    static constexpr const char* ShapeNgonSides = "shape-ngon-sides";
    static constexpr const char* ShowCenterDot = "show-center-dot";
    static constexpr const char* DotSize = "dot-size";
    static constexpr const char* DotColor = "dot-color";
    static constexpr const char* DotOpacity = "dot-opacity";
    static constexpr const char* DotMode = "dot-mode";
    static constexpr const char* DotTrailEnabled = "dot-trail-enabled";
    static constexpr const char* ShadeColor = "shade-color";
    static constexpr const char* ShadeOpacity = "shade-opacity";
    static constexpr const char* Cursor = "cursor";
    static constexpr const char* ShowBorder = "show-border";
    static constexpr const char* BorderColor = "border-color";
    static constexpr const char* BorderSize = "border-size";
    static constexpr const char* BorderOpacity = "border-opacity";
    static constexpr const char* ZoomEnabled = "zoom-enabled";
    static constexpr const char* ZoomFactor = "zoom-factor";
    static constexpr const char* ZoomMode = "zoom-mode";
    static constexpr const char* MultiScreenOverlay = "multi-screen-overlay";

    static constexpr const char* OverlayDisabled = "overlay-disabled";
    static constexpr const char* Presets = "presets";
    static constexpr const char* DeviceSettings = "device-settings";
    static constexpr const char* TimerEnabled = "presentation-timer-enabled";
    static constexpr const char* TimerDurationSeconds = "presentation-timer-duration-seconds";
    static constexpr const char* ToggleSpotlightShortcut = "toggle-spotlight-shortcut";
  };

  /// Keys that make up a spotlight preset.
  static constexpr std::array SpotlightKeys{
    Key::ShowSpotShade, Key::SpotSize,        Key::SpotShape,         Key::SpotRotation,
    Key::ShapeSquareRadius, Key::ShapeStarPoints, Key::ShapeStarInnerRadius, Key::ShapeNgonSides,
    Key::ShowCenterDot, Key::DotSize,         Key::DotColor,          Key::DotOpacity,
    Key::DotMode,       Key::DotTrailEnabled, Key::ShadeColor,        Key::ShadeOpacity,
    Key::Cursor,        Key::ShowBorder,      Key::BorderColor,       Key::BorderSize,
    Key::BorderOpacity, Key::ZoomEnabled,     Key::ZoomFactor,        Key::ZoomMode,
    Key::MultiScreenOverlay,
  };

  template <typename T>
  struct Range {
    T min;
    T max;
  };

  struct Ranges {
    static constexpr Range<int> spotSize{5, 100};
    static constexpr Range<int> dotSize{3, 100};
    static constexpr Range<double> dotOpacity{0.0, 1.0};
    static constexpr Range<double> shadeOpacity{0.0, 1.0};
    static constexpr Range<double> spotRotation{0.0, 360.0};
    static constexpr Range<int> borderSize{0, 100};
    static constexpr Range<double> borderOpacity{0.0, 1.0};
    static constexpr Range<double> zoomFactor{1.5, 20.0};
    static constexpr Range<int> inputSequenceInterval{100, 950};
    static constexpr Range<int> hapticStrength{0, 100};
  };

  static constexpr int DefaultInputSequenceInterval = 250;
  static constexpr int DefaultHapticStrength = 50;

  /// An extra numeric parameter of a spot shape (e.g. the number of star points).
  struct ShapeParameter {
    const char* key;          ///< GSettings key
    const char* displayName;  ///< untranslated, wrap with _() for display
    int min;
    int max;
  };

  struct SpotShape {
    const char* name;         ///< GSettings enum nick: circle, square, star, ngon
    const char* displayName;  ///< untranslated, wrap with _() for display
    bool allowRotation;
    std::span<const ShapeParameter> parameters;
  };

  [[nodiscard]] static std::span<const SpotShape> spotShapes();

  /// Uses the installed schema, or `GSETTINGS_SCHEMA_DIR` when run from the build directory.
  Settings();
  /// For a custom settings file (`--cfg FILE`): a GKeyfileSettingsBackend at `keyFile`.
  explicit Settings(const std::string& keyFile);
  ~Settings();

  Settings(const Settings&) = delete;
  Settings& operator=(const Settings&) = delete;

  [[nodiscard]] const Glib::RefPtr<Gio::Settings>& gsettings() const { return m_settings; }

  /// Reset all spotlight keys to their defaults.
  void setDefaults();

  [[nodiscard]] bool overlayDisabled() const;
  void setOverlayDisabled(bool disabled);
  [[nodiscard]] bool presentationTimerEnabled() const;
  void setPresentationTimerEnabled(bool enabled);
  [[nodiscard]] int presentationTimerDurationSeconds() const;
  void setPresentationTimerDurationSeconds(int seconds);
  [[nodiscard]] int spotSize() const;
  void setSpotSize(int size);

  // --- presets
  [[nodiscard]] std::vector<std::string> presets() const; ///< sorted
  [[nodiscard]] bool hasPreset(std::string_view preset) const;
  void savePreset(const std::string& preset);
  bool loadPreset(const std::string& preset);
  void removePreset(const std::string& preset);
  /// True if all spotlight keys currently have the values stored in `preset`.
  [[nodiscard]] bool presetMatchesCurrentValues(const std::string& preset) const;
  /// Emitted (once per main loop iteration) when any spotlight key changed.
  sigc::signal<void()> spotlightSettingsChanged;

  // --- per device
  [[nodiscard]] int deviceInputSeqInterval(const DeviceId& dId) const;
  void setDeviceInputSeqInterval(const DeviceId& dId, int intervalMs);
  [[nodiscard]] InputMapConfig deviceInputMapConfig(const DeviceId& dId) const;
  void setDeviceInputMapConfig(const DeviceId& dId, const InputMapConfig& imc);
  [[nodiscard]] int devicePresentationTimerHapticStrength(const DeviceId& dId) const;
  void setDevicePresentationTimerHapticStrength(const DeviceId& dId, int strength);

  // --- string properties (`projecteur -c spot.size=40`)
  struct StringProperty {
    enum class Type { Integer, Double, Bool, StringEnum, Color };
    Type type;
    std::vector<std::string> range; ///< {min, max} for numbers, choices for StringEnum
    std::function<void(std::string_view)> set;
  };
  [[nodiscard]] static const char* toString(StringProperty::Type type);
  [[nodiscard]] const std::vector<std::pair<std::string, StringProperty>>& stringProperties() const;
  /// Returns false if the property does not exist.
  bool setStringProperty(std::string_view name, std::string_view value);

  // --- signals
  sigc::signal<void()> presetsChanged;
  sigc::signal<void(const std::string&)> presetLoaded;
  sigc::signal<void(bool)> overlayDisabledChanged;
  sigc::signal<void(bool)> presentationTimerEnabledChanged;
  sigc::signal<void(int)> presentationTimerDurationSecondsChanged;

private:
  void init();
  void initializeStringProperties();
  [[nodiscard]] Glib::VariantBase deviceValue(const DeviceId& dId, const char* key) const;
  void setDeviceValue(const DeviceId& dId, const char* key, const Glib::VariantBase& value);

  Glib::RefPtr<Gio::Settings> m_settings;
  std::vector<std::pair<std::string, StringProperty>> m_stringProperties;
  sigc::connection m_spotlightSettingsChangedIdle;
};

} // namespace projecteur
