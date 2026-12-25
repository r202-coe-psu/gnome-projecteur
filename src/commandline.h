// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "devicescan.h"

#include <optional>
#include <string>
#include <vector>

#include <giomm/application.h>
#include <glibmm/variantdict.h>

namespace projecteur::cli {

inline constexpr int ExitNoInstanceFound = 43;
inline constexpr int ExitEmptyCommand = 44;

/// Options that only matter for the primary (first started) instance.
struct StartupOptions {
  std::string configFile;
  bool enableUInput = true;           ///< enable virtual uinput device
  bool showPreferencesOnStart = false;
  bool dialogMinimizeOnly = false;
  bool disableOverlay = false;
  bool hideSysTrayIcon = false;
  std::vector<SupportedDevice> additionalDevices;
};

/// Register Projecteur's command line options with the application.
void addOptions(Gio::Application& app);

/// Handle options that are processed without contacting a running instance (--version,
/// --device-scan, ...). Fills `startup` with the startup options.
/// @return an exit code if the process should exit, std::nullopt to continue.
[[nodiscard]] std::optional<int> handleLocalOptions(const Glib::RefPtr<Glib::VariantDict>& options,
                                                    StartupOptions& startup);

/// Trimmed, non-empty `-c` commands from parsed options.
[[nodiscard]] std::vector<std::string> commands(const Glib::RefPtr<Glib::VariantDict>& options);

} // namespace projecteur::cli
