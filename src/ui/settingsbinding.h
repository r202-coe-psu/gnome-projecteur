// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <string>
#include <vector>

#include <gio/gio.h>

namespace projecteur::ui {

/// Bind an integer GSettings key to a double property, e.g. AdwSpinRow:value.
void bindIntToDouble(GSettings* settings, const char* key, gpointer object, const char* property);

/// Bind a "#rrggbb" GSettings string key to a GdkRGBA property, e.g. GtkColorDialogButton:rgba.
void bindColor(GSettings* settings, const char* key, gpointer object, const char* property);

/// Bind a string/enum GSettings key to an index property (e.g. AdwComboRow:selected), where
/// `nicks[i]` is the key value for index i.
void bindChoice(GSettings* settings, const char* key, gpointer object, const char* property,
                std::vector<std::string> nicks);

/// Bind a double GSettings key (0..1) to a percentage double property (0..100).
void bindFractionToPercent(GSettings* settings, const char* key, gpointer object,
                           const char* property);

} // namespace projecteur::ui
