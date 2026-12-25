# Contributing to Projecteur

Thanks for helping make Linux presentations better. Bug fixes, device support,
documentation, translations, and focused feature improvements are all welcome.

For a substantial change, please open an issue before investing heavily so the
approach and project scope can be agreed on. Small, self-contained fixes can go
straight to a pull request.

## Project scope

The current Projecteur development line targets:

- GNOME 48 or newer on Wayland (GNOME Shell extension for the overlay)
- GTK 4.14+, gtkmm 4, libadwaita 1.6+, GLib/giomm 2.78+ and libsigc++ 3.6+
- Linux presenter devices exposed through evdev and hidraw

The KDE Plasma 6 edition is available in the history of `develop` before the
GNOME port. Qt 5, X11, and cross-desktop support are maintained only for
critical fixes on the [`legacy/qt5`](https://github.com/gbin/Projecteur/tree/legacy/qt5)
branch.

See [doc/ARCHITECTURE.md](./doc/ARCHITECTURE.md) for how the C++ application
and the GNOME Shell extension work together, and for the C++ coding conventions.

## Requirements

- A C++23 compiler (GCC 14+ or Clang 18+ with libstdc++ 14+)
- CMake 3.25 or newer and pkg-config
- gtkmm 4.14+, libadwaita 1.6+, giomm 2.78+, libsigc++ 3.6+
- GLib development tools (`glib-compile-resources`, `glib-compile-schemas`)
- gettext for translations
- GNOME Shell 48+ to use the overlay

On Debian and Ubuntu:

```sh
sudo apt install build-essential cmake pkg-config gettext libudev-dev \
  libgtkmm-4.0-dev libadwaita-1-dev libglib2.0-dev-bin
```

On Fedora:

```sh
sudo dnf install gcc-c++ cmake gettext systemd-devel gtkmm4.0-devel libadwaita-devel
```

On Arch Linux:

```sh
sudo pacman -S --needed base-devel cmake gettext gtkmm-4.0 libadwaita
```

[`ci/install-dependencies.sh`](./ci/install-dependencies.sh) is the canonical
dependency list for all CI distributions.

## Build from source

```sh
git clone https://github.com/gbin/Projecteur.git
cd Projecteur
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/usr \
  -DPACKAGE_TARGETS=OFF
cmake --build build --parallel
```

The build compiles the GSettings schema into `build/data`, so the application
can run without being installed:

```sh
GSETTINGS_SCHEMA_DIR=build/data ./build/projecteur --show-dialog
```

The overlay itself is drawn by the GNOME Shell extension, which needs the schema
and the extension to be installed:

```sh
sudo cmake --install build
sudo udevadm control --reload-rules
sudo udevadm trigger
```

Then log out and back in (GNOME Shell on Wayland loads new extensions at login)
and enable the extension:

```sh
gnome-extensions enable projecteur@gbin.github.com
```

The install provides the application, the GNOME Shell extension, the GSettings
schema, desktop entry, AppStream metadata, udev rules, D-Bus service, shell
completion, and manual page.

### Developing the GNOME Shell extension

The extension sources are in [`gnome-shell-extension/`](./gnome-shell-extension).
For quick iterations, link them into your user extension directory and test in a
nested GNOME Shell, so a crash does not take down your session:

```sh
mkdir -p ~/.local/share/gnome-shell/extensions
ln -s "$PWD/gnome-shell-extension" ~/.local/share/gnome-shell/extensions/projecteur@gbin.github.com
cp build/gnome-shell-extension/metadata.json gnome-shell-extension/   # do not commit
dbus-run-session gnome-shell --devkit --wayland
```

Extension logs are in the journal: `journalctl -f -o cat /usr/bin/gnome-shell`.

## Arch Linux workflow

On Arch Linux and Arch-based distributions, install `just` and use:

```sh
just build
just package
just install
```

- `just build` installs missing dependencies and compiles Projecteur.
- `just package` packages the current working tree—including uncommitted
  files—into `build/packages/`.
- `just install` builds and installs that package with `pacman`, enables the
  GNOME Shell extension and starts Projecteur.

`sudo` is used only when dependencies or the finished package need to be
installed.

## Verify a change

At minimum, rebuild and run the same smoke checks as CI:

```sh
cmake --build build --parallel
./build/projecteur --version
./build/projecteur --help
git diff --check
```

The build treats compiler warnings as errors (`-DWARNINGS_AS_ERRORS=OFF` turns
that off locally). For UI or device changes, also test the relevant workflow
manually on GNOME Wayland. In the pull request, mention the GNOME version,
connection type, and presenter model you tested.

Useful while testing:

```sh
G_MESSAGES_DEBUG=all GSETTINGS_SCHEMA_DIR=build/data ./build/projecteur
G_MESSAGES_DEBUG="projecteur.device projecteur.hid" ./build/projecteur
gdbus introspect --session --dest org.projecteur.Projecteur \
  --object-path /org/projecteur/Projecteur/Control
```

## Project map

| Path | Purpose |
| --- | --- |
| `src/` | Device handling, HID++, input mapping, settings, D-Bus service (C++23) |
| `src/ui/` | GTK 4 / libadwaita preferences window |
| `gnome-shell-extension/` | Spotlight overlay, live zoom shaders, panel menu |
| `data/` | GSettings schema, D-Bus interface, GResource manifest |
| `cmake/` | Build, packaging, desktop, AppStream, and manual templates |
| `po/` | gettext translation catalogs |
| `doc/` | User documentation, architecture notes, screenshots, and changelog |
| `packaging/arch/` | Local Arch package recipe |

## Adding a presenter

Add compile-time device support to [`devices.conf`](./devices.conf) using:

```text
vendorId, productId, [usb|bt], name
```

For example:

```text
0x0abc, 0x1234, usb, Example Presenter
```

CMake uses this list to generate both device definitions and udev rules. If the
device needs special event decoding or HID++ behavior, changes in `src/` may also
be required.

For quick experiments, Projecteur accepts
`--additional-device VENDOR:PRODUCT` at runtime.

## Translations

Projecteur uses gettext with the `projecteur` domain for the application and the
GNOME Shell extension. Update the template with:

```sh
po/update-pot.sh
```

Catalogs placed at `po/<locale>.po` (for example `po/de.po`) are compiled and
installed automatically.

Keep user-visible strings translatable and avoid assembling sentences from
fragments. In C++, use `_("…")` for plain strings and `i18n("… {} …", value)` for
formatted ones.

## Pull requests

Keep each pull request focused. Include:

- what changed and why;
- how it was verified;
- screenshots for visible UI changes;
- device IDs and connection type for hardware-specific changes.

By contributing, you agree that your work is provided under the project's
[MIT License](./LICENSE.md).
