// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "ui/settingsbinding.h"

#include <algorithm>
#include <cmath>
#include <format>

#include <gtk/gtk.h>

namespace projecteur::ui {
namespace {
  // -----------------------------------------------------------------------------------------------
  gboolean intToDouble(GValue* value, GVariant* variant, gpointer /* data */)
  {
    g_value_set_double(value, g_variant_get_int32(variant));
    return TRUE;
  }

  GVariant* doubleToInt(const GValue* value, const GVariantType* /* type */, gpointer /* data */)
  {
    return g_variant_new_int32(static_cast<gint32>(std::lround(g_value_get_double(value))));
  }

  // -----------------------------------------------------------------------------------------------
  gboolean stringToRgba(GValue* value, GVariant* variant, gpointer /* data */)
  {
    GdkRGBA rgba{};
    if (!gdk_rgba_parse(&rgba, g_variant_get_string(variant, nullptr))) { return FALSE; }
    g_value_set_boxed(value, &rgba);
    return TRUE;
  }

  GVariant* rgbaToString(const GValue* value, const GVariantType* /* type */, gpointer /* data */)
  {
    const auto* rgba = static_cast<const GdkRGBA*>(g_value_get_boxed(value));
    if (rgba == nullptr) { return nullptr; }
    const auto channel = [](double c) { return std::clamp(static_cast<int>(std::lround(c * 255.0)), 0, 255); };
    const auto hex = std::format("#{:02x}{:02x}{:02x}", channel(rgba->red), channel(rgba->green),
                                 channel(rgba->blue));
    return g_variant_new_string(hex.c_str());
  }

  // -----------------------------------------------------------------------------------------------
  gboolean nickToIndex(GValue* value, GVariant* variant, gpointer data)
  {
    const auto& nicks = *static_cast<const std::vector<std::string>*>(data);
    const std::string_view current = g_variant_get_string(variant, nullptr);
    const auto it = std::ranges::find(nicks, current);
    g_value_set_uint(value, it == nicks.end() ? 0u : static_cast<guint>(std::distance(nicks.begin(), it)));
    return TRUE;
  }

  GVariant* indexToNick(const GValue* value, const GVariantType* /* type */, gpointer data)
  {
    const auto& nicks = *static_cast<const std::vector<std::string>*>(data);
    const auto index = g_value_get_uint(value);
    if (index >= nicks.size()) { return nullptr; }
    return g_variant_new_string(nicks[index].c_str());
  }

  void deleteNicks(gpointer data)
  {
    delete static_cast<std::vector<std::string>*>(data);
  }

  // -----------------------------------------------------------------------------------------------
  gboolean fractionToPercent(GValue* value, GVariant* variant, gpointer /* data */)
  {
    g_value_set_double(value, std::round(g_variant_get_double(variant) * 100.0));
    return TRUE;
  }

  GVariant* percentToFraction(const GValue* value, const GVariantType* /* type */, gpointer /* data */)
  {
    return g_variant_new_double(std::clamp(g_value_get_double(value) / 100.0, 0.0, 1.0));
  }
} // namespace

// -------------------------------------------------------------------------------------------------
void bindIntToDouble(GSettings* settings, const char* key, gpointer object, const char* property)
{
  g_settings_bind_with_mapping(settings, key, object, property, G_SETTINGS_BIND_DEFAULT,
                               intToDouble, doubleToInt, nullptr, nullptr);
}

// -------------------------------------------------------------------------------------------------
void bindColor(GSettings* settings, const char* key, gpointer object, const char* property)
{
  g_settings_bind_with_mapping(settings, key, object, property, G_SETTINGS_BIND_DEFAULT,
                               stringToRgba, rgbaToString, nullptr, nullptr);
}

// -------------------------------------------------------------------------------------------------
void bindChoice(GSettings* settings, const char* key, gpointer object, const char* property,
                std::vector<std::string> nicks)
{
  g_settings_bind_with_mapping(settings, key, object, property, G_SETTINGS_BIND_DEFAULT,
                               nickToIndex, indexToNick,
                               new std::vector<std::string>(std::move(nicks)), deleteNicks);
}

// -------------------------------------------------------------------------------------------------
void bindFractionToPercent(GSettings* settings, const char* key, gpointer object,
                           const char* property)
{
  g_settings_bind_with_mapping(settings, key, object, property, G_SETTINGS_BIND_DEFAULT,
                               fractionToPercent, percentToFraction, nullptr, nullptr);
}

} // namespace projecteur::ui
