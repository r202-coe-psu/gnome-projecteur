// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "commandline.h"

#include "device-defs.h"
#include "i18n.h"
#include "projecteur-GitVersion.h"
#include "settings.h"

#include <algorithm>
#include <charconv>
#include <print>
#include <ranges>

#include <giomm/dbusconnection.h>
#include <giomm/dbusproxy.h>
#include <gtk/gtk.h>

#define XSTRINGIFY(s) STRINGIFY(s)
#define STRINGIFY(x) #x

namespace projecteur::cli {
namespace {
  constexpr const char* ApplicationId = "org.projecteur.Projecteur";

  // -----------------------------------------------------------------------------------------------
  std::string trimmed(std::string_view s)
  {
    constexpr std::string_view ws = " \t\r\n";
    const auto first = s.find_first_not_of(ws);
    if (first == std::string_view::npos) { return {}; }
    return std::string(s.substr(first, s.find_last_not_of(ws) - first + 1));
  }

  // -----------------------------------------------------------------------------------------------
  bool isSet(const Glib::RefPtr<Glib::VariantDict>& options, const char* name)
  {
    return options->contains(name);
  }

  // -----------------------------------------------------------------------------------------------
  std::vector<std::string> stringArray(const Glib::RefPtr<Glib::VariantDict>& options,
                                       const char* name)
  {
    std::vector<Glib::ustring> values;
    options->lookup_value(name, values);
    return {values.begin(), values.end()};
  }

  // -----------------------------------------------------------------------------------------------
  std::string valuesDescription(const Settings::StringProperty& sp)
  {
    using Type = Settings::StringProperty::Type;
    switch (sp.type) {
    case Type::Integer:
    case Type::Double:
      return std::format("({} ... {})", sp.range.at(0), sp.range.at(1));
    case Type::Bool: return "(false, true)";
    case Type::Color: return "(HTML-color; #RRGGBB)";
    case Type::StringEnum: {
      std::string result = "(";
      for (const auto& [i, v] : sp.range | std::views::enumerate) {
        if (i > 0) { result += ", "; }
        result += v;
      }
      return result + ")";
    }
    }
    return {};
  }

  // -----------------------------------------------------------------------------------------------
  void printVersionInfo(const StartupOptions& options, bool fullVersion)
  {
    std::println("projecteur {}", version_string());

    const std::string_view branch = version_branch();
    if (fullVersion || (branch != "master" && branch != "not-within-git-repo")) {
      // Not a build from master branch, print out additional information:
      std::println("  - git-branch: {}", branch);
      std::println("  - git-hash: {}", version_fullhash());
    }

    // Show if we have a build from modified sources
    if (version_isdirty()) {
      std::println("  - dirty-flag: {}", version_isdirty());
    }

    // Additional useful information
    if (fullVersion)
    {
      std::println("  - compiler: {} {}", XSTRINGIFY(CXX_COMPILER_ID), XSTRINGIFY(CXX_COMPILER_VERSION));
      std::println("  - build-type: {}", version_buildtype());
      std::println("  - gtk-version: (build: {}.{}.{}, runtime: {}.{}.{})", GTK_MAJOR_VERSION,
                   GTK_MINOR_VERSION, GTK_MICRO_VERSION, gtk_get_major_version(),
                   gtk_get_minor_version(), gtk_get_micro_version());
      std::println("  - glib-version: (build: {}.{}.{}, runtime: {}.{}.{})", GLIB_MAJOR_VERSION,
                   GLIB_MINOR_VERSION, GLIB_MICRO_VERSION, glib_major_version,
                   glib_minor_version, glib_micro_version);

      const auto result = DeviceScan::getDevices(options.additionalDevices);
      std::println("  - device-scan: (errors: {}, devices: {} [readable: {}, writable: {}])",
                   result.errorMessages.size(), result.devices.size(),
                   result.numDevicesReadable, result.numDevicesWritable);
    }
  }

  // -----------------------------------------------------------------------------------------------
  void printDeviceInfo(const StartupOptions& options)
  {
    const auto result = DeviceScan::getDevices(options.additionalDevices);
    std::println("projecteur {}; {}\n", version_string(), _("device scan"));

    for (const auto& errmsg : result.errorMessages) {
      std::println("** {} {}", _("Error:"), errmsg);
    }
    if (!result.errorMessages.empty()) { std::println(); }

    std::println("{}", i18np(" * Found {} supported device. ({} readable, {} writable)",
                             " * Found {} supported devices. ({} readable, {} writable)",
                             result.devices.size(), result.devices.size(),
                             result.numDevicesReadable, result.numDevicesWritable));

    for (const auto& device : result.devices)
    {
      std::println("\n +++ name:     '{}'", device.name);
      if (!device.userName.empty()) {
        std::println("     userName: '{}'", device.userName);
      }

      std::string subDeviceList;
      for (const auto& sd : device.subDevices) {
        if (sd.deviceFile.empty()) { continue; }
        if (!subDeviceList.empty()) { subDeviceList += ", "; }
        subDeviceList += sd.deviceFile;
      }

      const bool allReadable = std::ranges::all_of(device.subDevices, &DeviceScan::SubDevice::deviceReadable);
      const bool allWritable = std::ranges::all_of(device.subDevices, &DeviceScan::SubDevice::deviceWritable);

      std::println("     vendorId:  {}", formatHexId(device.id.vendorId));
      std::println("     productId: {}", formatHexId(device.id.productId));
      std::println("     phys:      {}", device.id.phys);
      std::println("     busType:   {}", toString(device.id.busType));
      std::println("     devices:   {}", subDeviceList);
      std::println("     readable:  {}", allReadable);
      std::println("     writable:  {}", allWritable);
    }
  }

  // -----------------------------------------------------------------------------------------------
  /// List all `-c` properties. Needs the GSettings schema.
  int printProperties()
  {
    try {
      const Settings settings; // only reads the property definitions
      size_t maxLength = 0;
      std::vector<std::pair<std::string, std::string>> list;
      for (const auto& [name, property] : settings.stringProperties()) {
        list.emplace_back(std::format("{}=[{}]", name, Settings::toString(property.type)),
                          valuesDescription(property));
        maxLength = std::max(maxLength, list.back().first.size());
      }

      std::println("<{}>", _("Properties"));
      for (const auto& [property, values] : list) {
        std::println("  {:<{}}{}", property, maxLength + 3, values);
      }
      return 0;
    }
    catch (const std::exception& e) {
      std::println(stderr, "{}", e.what());
      return 1;
    }
  }

  // -----------------------------------------------------------------------------------------------
  std::vector<SupportedDevice> parseDevices(const std::vector<std::string>& devices)
  {
    std::vector<SupportedDevice> result;
    for (const auto& deviceValue : devices)
    {
      // Format: VENDOR:PRODUCT[:NAME] - ids as hexadecimal numbers
      std::vector<std::string> attributes;
      for (const auto part : deviceValue | std::views::split(':')) {
        attributes.emplace_back(part.begin(), part.end());
      }

      const auto parseId = [&attributes](size_t index) -> uint16_t {
        if (attributes.size() <= index) { return 0; }
        std::string_view s = attributes[index];
        if (s.starts_with("0x") || s.starts_with("0X")) { s.remove_prefix(2); }
        uint16_t value = 0;
        const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value, 16);
        return (ec == std::errc() && ptr == s.data() + s.size()) ? value : uint16_t{0};
      };

      const uint16_t vendorId = parseId(0);
      const uint16_t productId = parseId(1);
      if (vendorId == 0 || productId == 0) {
        std::println(stderr, "{}{}", _("Invalid vendor/productId pair: "), deviceValue);
        continue;
      }
      const std::string name = attributes.size() >= 3 ? attributes[2] : std::string{};
      result.push_back({vendorId, productId, false, name});
    }
    return result;
  }

  // -----------------------------------------------------------------------------------------------
  /// Is the primary instance running on the session bus?
  bool instanceRunning()
  {
    try {
      const auto bus = Gio::DBus::Connection::get_sync(Gio::DBus::BusType::SESSION);
      const auto reply = bus->call_sync(
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
        Glib::VariantContainerBase::create_tuple(Glib::Variant<Glib::ustring>::create(ApplicationId)),
        "org.freedesktop.DBus");
      Glib::Variant<bool> hasOwner;
      reply.get_child(hasOwner, 0);
      return hasOwner.get();
    }
    catch (const Glib::Error&) {
      return false;
    }
  }
} // namespace

// -------------------------------------------------------------------------------------------------
void addOptions(Gio::Application& app)
{
  using Flags = Glib::OptionEntry::Flags;
  const auto add = [&app](Gio::Application::OptionType type, const char* longName, char shortName,
                          const char* description, const char* argDescription = nullptr,
                          Flags flags = Flags::NONE) {
    app.add_main_option_entry(type, longName, shortName, description,
                              argDescription ? argDescription : "", flags);
  };

  using Type = Gio::Application::OptionType;
  add(Type::BOOL, "version", 'v', _("Print application version."));
  add(Type::BOOL, "fullversion", 'f', _("Print detailed version information."), nullptr, Flags::HIDDEN);
  add(Type::BOOL, "device-scan", 'd', _("Print device-scan results."));
  add(Type::BOOL, "list-properties", '\0', _("List all properties that can be set with -c."));
  add(Type::STRING_VECTOR, "command", 'c', _("Send command/property to a running instance."),
      _("COMMAND"));
  add(Type::FILENAME, "cfg", '\0', _("Set custom config file."), _("FILE"));
  add(Type::STRING_VECTOR, "additional-device", 'D',
      _("Additional accepted device; DEVICE = vendorId:productId (hexadecimal ids)."), _("DEVICE"));
  add(Type::BOOL, "disable-uinput", '\0', _("Disable uinput support."));
  add(Type::BOOL, "show-dialog", '\0', _("Show preferences dialog on start."));
  add(Type::BOOL, "hide-systray-icon", '\0', _("Hide the panel indicator."));
  add(Type::BOOL, "minimize-only", 'm', _("Only allow minimizing the dialog."));
  add(Type::BOOL, "disable-overlay", '\0', _("Disable spotlight overlay completely."));

  app.set_option_context_summary(_("Virtual laser pointer and live magnifier for presenter devices."));
  app.set_option_context_description(std::format(
    "<{}>\n"
    "  spot=[on|off|toggle]     {}\n"
    "  spot.size.adjust=[+|-]N  {}\n"
    "  preset=NAME              {}\n"
    "  vibrate[=I[,L]]          {}\n"
    "  settings=[show|hide]     {}\n"
    "  quit                     {}\n"
    "  PROPERTY=VALUE           {}\n",
    _("Commands"), _("Turn spotlight on/off or toggle."), _("Increase or decrease spot size by N."),
    _("Set a preset."), _("Send vibrate command to device with intensity,length."),
    _("Show/hide preferences dialog."), _("Quit the running instance."),
    _("Set a property, see --list-properties.")));
}

// -------------------------------------------------------------------------------------------------
std::vector<std::string> commands(const Glib::RefPtr<Glib::VariantDict>& options)
{
  std::vector<std::string> result;
  for (const auto& command : stringArray(options, "command")) {
    if (auto t = trimmed(command); !t.empty()) { result.push_back(std::move(t)); }
  }
  return result;
}

// -------------------------------------------------------------------------------------------------
std::optional<int> handleLocalOptions(const Glib::RefPtr<Glib::VariantDict>& options,
                                      StartupOptions& startup)
{
  startup.additionalDevices = parseDevices(stringArray(options, "additional-device"));

  // Print version information, if option is set
  if (isSet(options, "version") || isSet(options, "fullversion")) {
    printVersionInfo(startup, isSet(options, "fullversion"));
    return 0;
  }

  // Print device information if option is set
  if (isSet(options, "device-scan")) {
    printDeviceInfo(startup);
    return 0;
  }

  if (isSet(options, "list-properties")) {
    return printProperties();
  }

  // Check ipc commands if set
  if (isSet(options, "command"))
  {
    if (commands(options).empty()) {
      std::println(stderr, "{}", _("Command/Properties cannot be an empty string."));
      return ExitEmptyCommand;
    }
    if (!instanceRunning()) {
      std::string joined;
      for (const auto& command : commands(options)) {
        if (!joined.empty()) { joined += "; "; }
        joined += command;
      }
      std::println(stderr, "{}",
                   i18n("Cannot send commands '{}' - no running application instance found.", joined));
      return ExitNoInstanceFound;
    }
  }

  if (std::string configFile; options->lookup_value("cfg", configFile)) {
    startup.configFile = configFile;
  }

  startup.enableUInput = !isSet(options, "disable-uinput");
  startup.showPreferencesOnStart = isSet(options, "show-dialog");
  startup.dialogMinimizeOnly = isSet(options, "minimize-only");
  startup.disableOverlay = isSet(options, "disable-overlay");
  startup.hideSysTrayIcon = isSet(options, "hide-systray-icon");
  return std::nullopt;
}

} // namespace projecteur::cli
