// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#define G_SETTINGS_ENABLE_BACKEND

#include "settings.h"

#include "deviceinput.h"
#include "log.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <map>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <unordered_map>

#include <gio/gsettingsbackend.h>
#include <glibmm/main.h>
#include <giomm/settingsschemasource.h>
#include <glib/gi18n.h>

namespace projecteur {
namespace {
  using log::Category;

  // -----------------------------------------------------------------------------------------------
  namespace DeviceKey {
    constexpr const char* InputSeqInterval = "input-seq-interval";
    constexpr const char* TimerHapticStrength = "timer-haptic-strength";
    constexpr const char* InputMap = "input-map";
  } // namespace DeviceKey

  // -----------------------------------------------------------------------------------------------
  using Key = Settings::Key;
  constexpr std::array squareParameters{
    Settings::ShapeParameter{Key::ShapeSquareRadius, N_("Border-radius (%)"), 0, 100},
  };
  constexpr std::array starParameters{
    Settings::ShapeParameter{Key::ShapeStarPoints, N_("Star points"), 3, 100},
    Settings::ShapeParameter{Key::ShapeStarInnerRadius, N_("Inner radius (%)"), 5, 100},
  };
  constexpr std::array ngonParameters{
    Settings::ShapeParameter{Key::ShapeNgonSides, N_("Sides"), 3, 100},
  };
  constexpr std::array spotShapeTable{
    Settings::SpotShape{"circle", N_("Circle"), false, {}},
    Settings::SpotShape{"square", N_("(Rounded) Square"), true, squareParameters},
    Settings::SpotShape{"star", N_("Star"), true, starParameters},
    Settings::SpotShape{"ngon", N_("N-gon"), true, ngonParameters},
  };

  // -----------------------------------------------------------------------------------------------
  std::string toLower(std::string_view s)
  {
    std::string result(s);
    std::ranges::transform(result, result.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
  }

  // -----------------------------------------------------------------------------------------------
  template <typename T>
  std::optional<T> parseNumber(std::string_view s)
  {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) { s.remove_prefix(1); }
    if (!s.empty() && s.front() == '+') { s.remove_prefix(1); }
    T value{};
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (ec != std::errc() || ptr == s.data()) { return std::nullopt; }
    return value;
  }

  // -----------------------------------------------------------------------------------------------
  bool toBool(std::string_view value)
  {
    const auto lower = toLower(value);
    return lower == "true" || lower == "on" || parseNumber<int>(value).value_or(0) > 0;
  }

  // -----------------------------------------------------------------------------------------------
  /// Normalize a color value to "#rrggbb". Accepts #rgb, #rrggbb and a few common names.
  std::optional<std::string> normalizeColor(std::string_view value)
  {
    static const std::unordered_map<std::string, std::string> namedColors{
      {"black", "#000000"},  {"white", "#ffffff"},   {"red", "#ff0000"},
      {"green", "#008000"},  {"lime", "#00ff00"},    {"blue", "#0000ff"},
      {"yellow", "#ffff00"}, {"cyan", "#00ffff"},    {"magenta", "#ff00ff"},
      {"orange", "#ffa500"}, {"purple", "#800080"},  {"gray", "#808080"},
      {"grey", "#808080"},   {"pink", "#ffc0cb"},    {"brown", "#a52a2a"},
    };

    const auto lower = toLower(value);
    if (const auto it = namedColors.find(lower); it != namedColors.end()) { return it->second; }
    if (lower.empty() || lower.front() != '#') { return std::nullopt; }
    const std::string_view hex = std::string_view(lower).substr(1);
    if (!std::ranges::all_of(hex, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); })) {
      return std::nullopt;
    }
    if (hex.size() == 6) { return lower; }
    if (hex.size() == 3) { return std::format("#{0}{0}{1}{1}{2}{2}", hex[0], hex[1], hex[2]); }
    return std::nullopt;
  }

  // -----------------------------------------------------------------------------------------------
  // GVariant dictionary helpers (GLib C API, ownership kept in Glib::VariantBase)
  // -----------------------------------------------------------------------------------------------
  /// a{sa{sv}} -> name -> a{sv}
  using NestedDict = std::map<std::string, Glib::VariantBase>;
  /// a{sv} -> key -> value
  using VarDict = std::map<std::string, Glib::VariantBase>;

  NestedDict readNestedDict(GSettings* settings, const char* key)
  {
    NestedDict result;
    GVariant* v = g_settings_get_value(settings, key);
    GVariantIter iter;
    g_variant_iter_init(&iter, v);
    const gchar* name = nullptr;
    GVariant* inner = nullptr;
    while (g_variant_iter_next(&iter, "{&s@a{sv}}", &name, &inner)) {
      result.emplace(name, Glib::VariantBase(inner)); // takes ownership of the reference
    }
    g_variant_unref(v);
    return result;
  }

  void writeNestedDict(GSettings* settings, const char* key, const NestedDict& dict)
  {
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("a{sa{sv}}"));
    for (const auto& [name, value] : dict) {
      g_variant_builder_add(&builder, "{s@a{sv}}", name.c_str(), const_cast<GVariant*>(value.gobj()));
    }
    g_settings_set_value(settings, key, g_variant_builder_end(&builder));
  }

  VarDict readVarDict(const Glib::VariantBase& v)
  {
    VarDict result;
    if (!v.gobj()) { return result; }
    GVariantIter iter;
    g_variant_iter_init(&iter, const_cast<GVariant*>(v.gobj()));
    const gchar* name = nullptr;
    GVariant* value = nullptr;
    while (g_variant_iter_next(&iter, "{&sv}", &name, &value)) {
      result.emplace(name, Glib::VariantBase(value));
    }
    return result;
  }

  Glib::VariantBase makeVarDict(const VarDict& dict)
  {
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE_VARDICT);
    for (const auto& [name, value] : dict) {
      g_variant_builder_add(&builder, "{sv}", name.c_str(), const_cast<GVariant*>(value.gobj()));
    }
    return Glib::VariantBase(g_variant_builder_end(&builder));
  }

  // -----------------------------------------------------------------------------------------------
  std::optional<int> intValue(const Glib::VariantBase& v)
  {
    if (!v.gobj() || !v.is_of_type(Glib::VARIANT_TYPE_INT32)) { return std::nullopt; }
    return g_variant_get_int32(const_cast<GVariant*>(v.gobj()));
  }

  // -----------------------------------------------------------------------------------------------
  Glib::RefPtr<Gio::Settings> createSettings(const std::string& keyFile)
  {
    // g_settings_new() aborts the process for unknown schemas, check first.
    const auto source = Gio::SettingsSchemaSource::get_default();
    if (!source || !source->lookup(Settings::SchemaId, true)) {
      throw std::runtime_error(std::format(
        "GSettings schema '{}' is not installed. Install Projecteur, or run it from the build "
        "directory with GSETTINGS_SCHEMA_DIR=<build>/data.",
        Settings::SchemaId));
    }

    if (keyFile.empty()) {
      return Gio::Settings::create(Settings::SchemaId);
    }

    GSettingsBackend* backend = g_keyfile_settings_backend_new(keyFile.c_str(), "/", nullptr);
    GSettings* settings = g_settings_new_with_backend(Settings::SchemaId, backend);
    g_object_unref(backend);
    log::info(Category::Settings, "Using settings file '{}'.", keyFile);
    return Glib::wrap(settings);
  }
} // end anonymous namespace

// -------------------------------------------------------------------------------------------------
std::span<const Settings::SpotShape> Settings::spotShapes()
{
  return spotShapeTable;
}

// -------------------------------------------------------------------------------------------------
Settings::Settings()
  : m_settings(createSettings({}))
{
  init();
}

// -------------------------------------------------------------------------------------------------
Settings::Settings(const std::string& keyFile)
  : m_settings(createSettings(keyFile))
{
  init();
}

// -------------------------------------------------------------------------------------------------
Settings::~Settings()
{
  m_spotlightSettingsChangedIdle.disconnect();
}

// -------------------------------------------------------------------------------------------------
void Settings::init()
{
  m_settings->signal_changed().connect([this](const Glib::ustring& key) {
    log::debug(Category::Settings, "{} changed", key.raw());
    if (key == Key::Presets) {
      presetsChanged.emit();
    } else if (key == Key::OverlayDisabled) {
      overlayDisabledChanged.emit(overlayDisabled());
    } else if (key == Key::TimerEnabled) {
      presentationTimerEnabledChanged.emit(presentationTimerEnabled());
    } else if (key == Key::TimerDurationSeconds) {
      presentationTimerDurationSecondsChanged.emit(presentationTimerDurationSeconds());
    } else if (std::ranges::contains(SpotlightKeys, key.raw())
               && !m_spotlightSettingsChangedIdle.connected()) {
      // Coalesce the many changes of a preset load or reset into one notification.
      m_spotlightSettingsChangedIdle = Glib::signal_idle().connect([this]() {
        spotlightSettingsChanged.emit();
        return false;
      });
    }
  });

  initializeStringProperties();
}

// -------------------------------------------------------------------------------------------------
void Settings::setDefaults()
{
  m_settings->delay();
  for (const auto* key : SpotlightKeys) { m_settings->reset(key); }
  m_settings->apply();
}

// -------------------------------------------------------------------------------------------------
bool Settings::overlayDisabled() const { return m_settings->get_boolean(Key::OverlayDisabled); }
void Settings::setOverlayDisabled(bool disabled) { m_settings->set_boolean(Key::OverlayDisabled, disabled); }

bool Settings::presentationTimerEnabled() const { return m_settings->get_boolean(Key::TimerEnabled); }
void Settings::setPresentationTimerEnabled(bool enabled) { m_settings->set_boolean(Key::TimerEnabled, enabled); }

int Settings::presentationTimerDurationSeconds() const {
  return m_settings->get_int(Key::TimerDurationSeconds);
}

void Settings::setPresentationTimerDurationSeconds(int seconds) {
  m_settings->set_int(Key::TimerDurationSeconds, std::clamp(seconds, 1, 86400));
}

int Settings::spotSize() const { return m_settings->get_int(Key::SpotSize); }
void Settings::setSpotSize(int size) {
  m_settings->set_int(Key::SpotSize, std::clamp(size, Ranges::spotSize.min, Ranges::spotSize.max));
}

// -------------------------------------------------------------------------------------------------
std::vector<std::string> Settings::presets() const
{
  std::vector<std::string> result;
  for (auto& name : readNestedDict(m_settings->gobj(), Key::Presets) | std::views::keys) {
    result.push_back(name);
  }
  return result; // std::map: already sorted
}

// -------------------------------------------------------------------------------------------------
bool Settings::hasPreset(std::string_view preset) const
{
  return std::ranges::contains(presets(), preset);
}

// -------------------------------------------------------------------------------------------------
void Settings::savePreset(const std::string& preset)
{
  if (preset.empty()) { return; }

  VarDict values;
  for (const auto* key : SpotlightKeys) {
    values.emplace(key, Glib::VariantBase(g_settings_get_value(m_settings->gobj(), key)));
  }

  auto presetMap = readNestedDict(m_settings->gobj(), Key::Presets);
  presetMap.insert_or_assign(preset, makeVarDict(values));
  writeNestedDict(m_settings->gobj(), Key::Presets, presetMap);
  log::debug(Category::Settings, "Saved preset '{}'", preset);
}

// -------------------------------------------------------------------------------------------------
bool Settings::loadPreset(const std::string& preset)
{
  const auto presetMap = readNestedDict(m_settings->gobj(), Key::Presets);
  const auto it = presetMap.find(preset);
  if (it == presetMap.end()) { return false; }

  const auto values = readVarDict(it->second);
  m_settings->delay();
  for (const auto* key : SpotlightKeys) {
    const auto vit = values.find(key);
    if (vit == values.end()) {
      m_settings->reset(key); // preset from an older version without this key
      continue;
    }

    // Only apply values of the expected type and within the schema's range.
    GVariant* value = const_cast<GVariant*>(vit->second.gobj());
    GSettingsSchemaKey* schemaKey = nullptr;
    GSettingsSchema* schema = nullptr;
    g_object_get(m_settings->gobj(), "settings-schema", &schema, nullptr);
    if (schema) {
      schemaKey = g_settings_schema_get_key(schema, key);
      g_settings_schema_unref(schema);
    }
    if (schemaKey && g_settings_schema_key_range_check(schemaKey, value)) {
      g_settings_set_value(m_settings->gobj(), key, value);
    } else {
      log::warning(Category::Settings, "Ignoring invalid value for '{}' in preset '{}'.", key, preset);
    }
    if (schemaKey) { g_settings_schema_key_unref(schemaKey); }
  }
  m_settings->apply();

  log::debug(Category::Settings, "Loaded preset '{}'", preset);
  presetLoaded.emit(preset);
  return true;
}

// -------------------------------------------------------------------------------------------------
bool Settings::presetMatchesCurrentValues(const std::string& preset) const
{
  const auto presetMap = readNestedDict(m_settings->gobj(), Key::Presets);
  const auto it = presetMap.find(preset);
  if (it == presetMap.end()) { return false; }

  const auto values = readVarDict(it->second);
  return std::ranges::all_of(SpotlightKeys, [this, &values](const char* key) {
    const auto vit = values.find(key);
    if (vit == values.end()) { return false; }
    GVariant* current = g_settings_get_value(m_settings->gobj(), key);
    const bool equal = g_variant_equal(current, vit->second.gobj());
    g_variant_unref(current);
    return equal;
  });
}

// -------------------------------------------------------------------------------------------------
void Settings::removePreset(const std::string& preset)
{
  auto presetMap = readNestedDict(m_settings->gobj(), Key::Presets);
  if (presetMap.erase(preset) > 0) {
    writeNestedDict(m_settings->gobj(), Key::Presets, presetMap);
  }
}

// -------------------------------------------------------------------------------------------------
Glib::VariantBase Settings::deviceValue(const DeviceId& dId, const char* key) const
{
  const auto devices = readNestedDict(m_settings->gobj(), Key::DeviceSettings);
  const auto it = devices.find(dId.settingsKey());
  if (it == devices.end()) { return {}; }

  auto values = readVarDict(it->second);
  const auto vit = values.find(key);
  return (vit == values.end()) ? Glib::VariantBase() : vit->second;
}

// -------------------------------------------------------------------------------------------------
void Settings::setDeviceValue(const DeviceId& dId, const char* key, const Glib::VariantBase& value)
{
  auto devices = readNestedDict(m_settings->gobj(), Key::DeviceSettings);
  auto& entry = devices[dId.settingsKey()];
  auto values = readVarDict(entry);
  values.insert_or_assign(key, value);
  entry = makeVarDict(values);
  writeNestedDict(m_settings->gobj(), Key::DeviceSettings, devices);
}

// -------------------------------------------------------------------------------------------------
int Settings::deviceInputSeqInterval(const DeviceId& dId) const
{
  int value = DefaultInputSequenceInterval;
  if (const auto v = intValue(deviceValue(dId, DeviceKey::InputSeqInterval))) {
    value = *v;
  }
  return std::clamp(value, Ranges::inputSequenceInterval.min, Ranges::inputSequenceInterval.max);
}

// -------------------------------------------------------------------------------------------------
void Settings::setDeviceInputSeqInterval(const DeviceId& dId, int intervalMs)
{
  const int value =
    std::clamp(intervalMs, Ranges::inputSequenceInterval.min, Ranges::inputSequenceInterval.max);
  setDeviceValue(dId, DeviceKey::InputSeqInterval, Glib::Variant<int>::create(value));
}

// -------------------------------------------------------------------------------------------------
InputMapConfig Settings::deviceInputMapConfig(const DeviceId& dId) const
{
  return inputMapConfigFromVariant(deviceValue(dId, DeviceKey::InputMap));
}

// -------------------------------------------------------------------------------------------------
void Settings::setDeviceInputMapConfig(const DeviceId& dId, const InputMapConfig& imc)
{
  setDeviceValue(dId, DeviceKey::InputMap, toVariant(imc));
}

// -------------------------------------------------------------------------------------------------
int Settings::devicePresentationTimerHapticStrength(const DeviceId& dId) const
{
  if (const auto v = intValue(deviceValue(dId, DeviceKey::TimerHapticStrength))) {
    return std::clamp(*v, Ranges::hapticStrength.min, Ranges::hapticStrength.max);
  }
  return DefaultHapticStrength;
}

// -------------------------------------------------------------------------------------------------
void Settings::setDevicePresentationTimerHapticStrength(const DeviceId& dId, int strength)
{
  setDeviceValue(dId, DeviceKey::TimerHapticStrength,
                 Glib::Variant<int>::create(
                   std::clamp(strength, Ranges::hapticStrength.min, Ranges::hapticStrength.max)));
}

// -------------------------------------------------------------------------------------------------
const char* Settings::toString(StringProperty::Type type)
{
  switch (type) {
  case StringProperty::Type::Integer: return "Integer";
  case StringProperty::Type::Double: return "Double";
  case StringProperty::Type::Bool: return "Bool";
  case StringProperty::Type::StringEnum: return "StringEnum";
  case StringProperty::Type::Color: return "Color";
  }
  return "Unknown";
}

// -------------------------------------------------------------------------------------------------
const std::vector<std::pair<std::string, Settings::StringProperty>>& Settings::stringProperties() const
{
  return m_stringProperties;
}

// -------------------------------------------------------------------------------------------------
bool Settings::setStringProperty(std::string_view name, std::string_view value)
{
  const auto lowerName = toLower(name);
  const auto it = std::ranges::find(m_stringProperties, lowerName,
                                    &std::pair<std::string, StringProperty>::first);
  if (it == m_stringProperties.end()) { return false; }
  it->second.set(value);
  return true;
}

// -------------------------------------------------------------------------------------------------
void Settings::initializeStringProperties()
{
  using Type = StringProperty::Type;
  auto& map = m_stringProperties;
  const auto settings = m_settings;

  const auto boolProperty = [&map, settings](std::string name, const char* key, bool invert = false) {
    map.emplace_back(std::move(name), StringProperty{Type::Bool, {"false", "true"},
      [settings, key, invert](std::string_view value) {
        settings->set_boolean(key, toBool(value) != invert);
      }});
  };

  const auto intProperty = [&map, settings](std::string name, const char* key, Range<int> range) {
    map.emplace_back(std::move(name), StringProperty{Type::Integer,
      {std::to_string(range.min), std::to_string(range.max)},
      [settings, key, range](std::string_view value) {
        if (const auto v = parseNumber<int>(value)) {
          settings->set_int(key, std::clamp(*v, range.min, range.max));
        }
      }});
  };

  const auto doubleProperty = [&map, settings](std::string name, const char* key,
                                               Range<double> range) {
    map.emplace_back(std::move(name), StringProperty{Type::Double,
      {std::format("{}", range.min), std::format("{}", range.max)},
      [settings, key, range](std::string_view value) {
        if (const auto v = parseNumber<double>(value)) {
          settings->set_double(key, std::clamp(*v, range.min, range.max));
        }
      }});
  };

  const auto colorProperty = [&map, settings](std::string name, const char* key) {
    map.emplace_back(std::move(name), StringProperty{Type::Color, {},
      [settings, key](std::string_view value) {
        if (const auto color = normalizeColor(value)) {
          settings->set_string(key, *color);
        } else {
          log::warning(Category::Settings, "Invalid color '{}'.", value);
        }
      }});
  };

  const auto enumProperty = [&map, settings](std::string name, const char* key,
                                             std::vector<std::string> choices) {
    map.emplace_back(std::move(name), StringProperty{Type::StringEnum, choices,
      [settings, key, choices](std::string_view value) {
        const auto lower = toLower(value);
        if (std::ranges::contains(choices, lower)) { settings->set_string(key, lower); }
      }});
  };

  // -- spot settings
  boolProperty("spot.overlay", Key::OverlayDisabled, true);
  boolProperty("spot.multi-screen", Key::MultiScreenOverlay);
  intProperty("spot.size", Key::SpotSize, Ranges::spotSize);
  doubleProperty("spot.rotation", Key::SpotRotation, Ranges::spotRotation);

  std::vector<std::string> shapeNames;
  for (const auto& shape : spotShapes()) { shapeNames.emplace_back(shape.name); }
  enumProperty("spot.shape", Key::SpotShape, shapeNames);

  for (const auto& shape : spotShapes()) {
    for (const auto& parameter : shape.parameters) {
      // e.g. "spot.shape.star.innerradius" from key "shape-star-inner-radius"
      std::string parameterName = parameter.key;
      parameterName.erase(0, std::string("shape-").size() + std::string_view(shape.name).size() + 1);
      std::erase(parameterName, '-');
      intProperty(std::format("spot.shape.{}.{}", shape.name, parameterName), parameter.key,
                  {parameter.min, parameter.max});
    }
  }

  // --- shade
  boolProperty("shade", Key::ShowSpotShade);
  doubleProperty("shade.opacity", Key::ShadeOpacity, Ranges::shadeOpacity);
  colorProperty("shade.color", Key::ShadeColor);

  // --- center dot
  boolProperty("dot", Key::ShowCenterDot);
  intProperty("dot.size", Key::DotSize, Ranges::dotSize);
  colorProperty("dot.color", Key::DotColor);
  doubleProperty("dot.opacity", Key::DotOpacity, Ranges::dotOpacity);
  enumProperty("dot.mode", Key::DotMode, {"solid", "diffuse"});
  boolProperty("dot.trail", Key::DotTrailEnabled);

  // --- border
  boolProperty("border", Key::ShowBorder);
  intProperty("border.size", Key::BorderSize, Ranges::borderSize);
  colorProperty("border.color", Key::BorderColor);
  doubleProperty("border.opacity", Key::BorderOpacity, Ranges::borderOpacity);

  // --- zoom
  boolProperty("zoom", Key::ZoomEnabled);
  doubleProperty("zoom.factor", Key::ZoomFactor, Ranges::zoomFactor);
  enumProperty("zoom.mode", Key::ZoomMode, {"smooth", "text", "pixel"});

  // --- cursor (GNOME Shell extension)
  enumProperty("cursor", Key::Cursor, {"hidden", "default", "crosshair", "pointer"});
}

} // namespace projecteur
