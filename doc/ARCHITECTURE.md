# Projecteur for GNOME — architecture

Projecteur was a Qt 6 / KDE Frameworks / Plasma application. This line of development is a
GNOME port written in modern C++ (C++23) on top of GLib/giomm, gtkmm 4 and libadwaita, plus a
small GNOME Shell extension. The original Qt code is available on the `develop` branch
(`git show develop:src/spotlight.cc`).

## Why two components?

GNOME Shell (Mutter) does not implement `wlr-layer-shell`, a Wayland client cannot read the
global pointer position, and GNOME has no system tray. A regular GTK window can therefore not
draw a click-through overlay above a fullscreen slideshow. Inside GNOME Shell all of this is
possible, so the work is split:

```
┌──────────────────────── projecteur (C++23) ─────────────────────────┐
│ projecteur-core (GLib/giomm/sigc++, no GTK)                         │
│   devicescan · device · hidpp · device-hidpp · deviceinput          │
│   virtualdevice (uinput) · spotlight (device manager) · settings    │
│   presentationtimer                                                 │
│ application (Gtk::Application + libadwaita)                         │
│   dbuscontrol  → org.projecteur.Projecteur on the session bus       │
│   ui/          → preferences window (AdwPreferencesDialog/Window)   │
│   notifications (GNotification)                                     │
└──────────────┬──────────────────────────────────┬───────────────────┘
               │ D-Bus: runtime state             │ GSettings: configuration
               │ (SpotlightActive, devices,       │ (org.projecteur.Projecteur)
               │  presets, timer)                 │
┌──────────────┴──────────────────────────────────┴───────────────────┐
│ GNOME Shell extension projecteur@gbin.github.com (GJS, ESM)          │
│   overlay   → shade, spotlight shape, border, center dot, live zoom │
│   indicator → panel menu replacing the Plasma applet                │
│   keybinding → toggle-spotlight-shortcut                            │
└─────────────────────────────────────────────────────────────────────┘
```

* **Configuration** lives in GSettings (`data/org.projecteur.Projecteur.gschema.xml`). The
  preferences window writes it, the extension reads spotlight appearance keys live.
* **Runtime state** (is the spotlight active, connected devices, battery, presets, timer) is
  owned by the C++ application and published on D-Bus
  (`data/org.projecteur.Projecteur.xml`, object `/org/projecteur/Projecteur/Control`).
  The extension subscribes to `org.freedesktop.DBus.Properties.PropertiesChanged`.
* The presenter is grabbed with `EVIOCGRAB`; its pointer movement is re-emitted through a
  uinput virtual mouse, so the real cursor moves and the extension follows it with
  `Meta.CursorTracker`.

## C++ conventions

* C++23, `namespace projecteur` (sub namespaces such as `projecteur::hidpp`).
* Strings are UTF-8 `std::string` / `std::string_view`; binary data is
  `std::vector<uint8_t>` / `std::span<const uint8_t>`. Formatting uses `std::format`.
* Ownership is explicit: `std::unique_ptr` / `std::shared_ptr`, `projecteur::UniqueFd` for file
  descriptors, no owning raw pointers and no `new`/`delete`.
* Signals are public `sigc::signal<void(Args...)>` members named like the Qt signals they
  replace (`spotActiveChanged`). Objects that connect slots derive from `sigc::trackable` or
  keep `sigc::scoped_connection`s.
* Event loop: everything runs on the default GLib main context. File descriptors are watched
  with `Glib::signal_io()`, timers use `projecteur::Timer` (`src/timer.h`), deferred and
  lifetime-safe callbacks use `projecteur::async::Async` (`src/asynchronous.h`).
* Logging: `projecteur::log::debug(log::Category::Device, "…{}…", x)` (`src/log.h`). Enable
  with `G_MESSAGES_DEBUG=projecteur.device` or `G_MESSAGES_DEBUG=all`.
* User visible strings use gettext: `#include <glib/gi18n.h>` and `_("…")`.
* `[[nodiscard]]`, `enum class`, `std::optional`/`std::expected`, `std::span`, ranges and
  designated initializers are preferred over their pre-C++17 equivalents.

## Building and running from the build directory

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
GSETTINGS_SCHEMA_DIR=build/data ./build/projecteur
```

Install (needed for the extension and for the GSettings schema shared with it):

```sh
sudo cmake --install build
gnome-extensions enable projecteur@gbin.github.com   # after logging out and in again
```
