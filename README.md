# Projecteur

**A virtual laser pointer and live magnifier built for GNOME presentations.**

[![Build status](https://github.com/r202-coe-psu/gnome-projecteur/actions/workflows/ci-build.yml/badge.svg?branch=develop)](https://github.com/r202-coe-psu/gnome-projecteur/actions/workflows/ci-build.yml?query=branch%3Adevelop)
![GNOME 48+](https://img.shields.io/badge/GNOME-48%2B-4a86cf?logo=gnome&logoColor=white)
![Wayland only](https://img.shields.io/badge/display-Wayland_only-5c6bc0)
[![MIT license](https://img.shields.io/badge/license-MIT-2ea44f)](./LICENSE.md)

Projecteur turns a Logitech Spotlight 1/2 and another supported presenter into an
on-screen spotlight your audience can see in the room, in a screen share, and in
the recording. Point, magnify, change slides, run a timer, and keep everything
close at hand in the GNOME top bar.

This project is a fork of
[gbin/Projecteur](https://github.com/gbin/Projecteur), ported from KDE/Qt to
GTK 4 and GNOME Shell.

[<img src="doc/screenshot-gnome-spotlight.png" alt="Projecteur shading the screen around a green-bordered spotlight" width="900">](./doc/screenshot-gnome-spotlight.png)

> [!NOTE]
> The current development line requires **GNOME 48 or newer** on **Wayland**,
> written in modern C++ (C++23) with **GTK 4 / gtkmm** and **libadwaita**, plus a
> small GNOME Shell extension that draws the overlay. The KDE Plasma 6 edition is
> available in the history of `develop` before the GNOME port; the previous Qt 5,
> X11, and cross-desktop codebase is maintained for critical fixes on the
> [`legacy/qt5`](https://github.com/gbin/Projecteur/tree/legacy/qt5) branch.

## Why Projecteur?

- **Visible everywhere.** Unlike a physical laser, the spotlight appears in
  projectors, screen shares, and recordings.
- **Live magnification.** The zoom shows a live view of your desktop, so video,
  animation, and changing content keep moving inside the magnifier.
- **Made for GNOME.** A native libadwaita preferences window, a top bar menu,
  GNOME notifications, a global shortcut, and multi-monitor support.
- **Designed for presenting.** Save spotlight presets, remap presenter buttons,
  control volume or scrolling, and use haptic timer alerts on compatible devices.
- **Useful without hardware.** Trigger the spotlight from a global shortcut for
  online demos and video calls.

## See it in action

### Magnify the content

Choose smooth scaling for images, edge-enhanced **Text and UI** mode for
documents and application demos, or pixel-perfect scaling for source pixels.
The zoom mode is saved with each spotlight preset.

[<img src="doc/screenshot-gnome-text-zoom.png" alt="Projecteur magnifying interface text with a red laser dot" width="620">](./doc/screenshot-gnome-text-zoom.png)

### Stay in control from the top bar

See connected presenters, test the spotlight, switch presets, start a
presentation timer, and open preferences without breaking your flow. While the
timer runs, the top bar shows the remaining minutes.

[<img src="doc/screenshot-gnome-panel-menu.png" alt="Projecteur top bar menu with spotlight switches and a running presentation timer" width="620">](./doc/screenshot-gnome-panel-menu.png)

### Make the spotlight yours

Tune the shape, shade, laser dot, border, zoom, cursor, multi-screen behavior,
and presets in a native GNOME preferences window.

[<img src="doc/screenshot-gnome-preferences.png" alt="Projecteur preferences with overlay, preset, shape, and effect settings" width="620">](./doc/screenshot-gnome-preferences.png)

[<img src="doc/screenshot-gnome-star.png" alt="A rotated star-shaped spotlight with a red border and a diffuse laser dot" width="620">](./doc/screenshot-gnome-star.png)

## How it works

GNOME Shell does not let regular applications draw above other windows, so
Projecteur has two parts:

- the **Projecteur application** (C++ / GTK 4) handles the presenter devices,
  button mapping, presets, the presentation timer, and the preferences window,
  and publishes its state on D-Bus;
- the **Projecteur GNOME Shell extension** draws the spotlight, the live zoom, and
  the top bar menu.

Both are installed together. See [doc/ARCHITECTURE.md](./doc/ARCHITECTURE.md)
for details.

## Install

The install step is important: the GNOME Shell extension and the settings schema
must be installed system-wide, and the presenter needs the installed udev rules.

### Arch Linux and Arch-based distributions

Install [`just`](https://github.com/casey/just), then use the included packaging
workflow. It installs missing build dependencies, creates a native package, and
installs it with `pacman`.

```sh
sudo pacman -S --needed just
git clone https://github.com/r202-coe-psu/gnome-projecteur.git
cd gnome-projecteur
just install
```

### Debian, Ubuntu, and other distributions

On Debian testing/sid and Ubuntu 26.10, install the build dependencies with:

```sh
sudo apt install build-essential cmake git pkg-config gettext libudev-dev \
  libgtkmm-4.0-dev libadwaita-1-dev libglib2.0-dev-bin
```

For Fedora and the full list of required versions, see the
[build requirements](./CONTRIBUTING.md#requirements).

Then build and install Projecteur:

```sh
git clone https://github.com/r202-coe-psu/gnome-projecteur.git
cd gnome-projecteur
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/usr \
  -DPACKAGE_TARGETS=OFF
cmake --build build --parallel "$(nproc)"
sudo cmake --install build
sudo udevadm control --reload-rules
sudo udevadm trigger
```

If CMake stops with `The following required packages were not found`, a
development package is missing: install it and run the `cmake -S . -B build`
command again. The message `Package 'udev' not found` is harmless; the udev rules
are then installed to `/lib/udev/rules.d`.

Reconnect the presenter, **log out and back in** so GNOME Shell finds the new
extension, then enable it and launch **Projecteur** from the application grid:

```sh
gnome-extensions enable projecteur@gbin.github.com
```

## Your first minute

1. Open the Projecteur menu in the GNOME top bar (start Projecteur from there if
   it is not running).
2. Confirm that your presenter appears under **Connected Presenter**.
3. Switch on **Show Spotlight** to try the current look.
4. Open **Preferences** to adjust the spotlight or map presenter buttons.
5. Optionally set a **Toggle Spotlight** shortcut under **Preferences → General**
   for keyboard-only use.

The menu can also start a presentation timer immediately or on the next button
press. While it runs, the top bar shows the remaining minutes; compatible
presenters vibrate when time expires.

## Supported presenters

| Presenter | Connection | Device ID |
| --- | --- | --- |
| Logitech Spotlight | USB receiver / Bluetooth | `046d:c53e` / `046d:b503` |
| Logitech Spotlight 2 | Logi Bolt USB-C receiver / Bluetooth | `046d:c548` / `046d:b506` |
| Lenovo ThinkPad X1 Presenter Mouse | USB / Bluetooth | `17ef:60d9` / `17ef:60db` |
| AVATTO H100 / August WP200 | USB | `0c45:8101` |
| August LP315 | USB | `2312:863d` |
| AVATTO i10 Pro | USB | `2571:4109` |
| August LP310 | USB | `69a7:9803` |
| Norwii Wireless Presenter | USB | `3243:0122` |
| Norwii N95s BLE Presenter | USB receiver / Bluetooth | `3243:0382` / `3243:03a2` |
| Kensington PowerPointer | USB | `1ea7:0002` |

Projecteur can also accept an additional device at runtime with
`--additional-device VENDOR:PRODUCT`. See `projecteur --help` for details.

## Need help?

- **Presenter not detected?** Run `projecteur --device-scan`. A detected device
  that is not readable or writable usually means the udev rules are missing or
  stale.
- **No spotlight?** Check `gnome-extensions info projecteur@gbin.github.com`.
  After a fresh install, log out and back in, then enable the extension. The
  preferences window shows a banner when the overlay cannot be displayed.
- **Top bar menu missing?** The menu belongs to the extension; check that it is
  enabled.

The [troubleshooting guide](./doc/TROUBLESHOOTING.md) has detailed checks. If the
problem remains, [open an issue](https://github.com/r202-coe-psu/gnome-projecteur/issues)
with the output of `projecteur --fullversion` and `projecteur --device-scan`.

## Documentation

- [User guide](./doc/USER-GUIDE.md) — presets, zoom modes, button mapping,
  shortcuts, timers, and device-free use
- [Troubleshooting](./doc/TROUBLESHOOTING.md) — extension, device access, and
  zoom diagnostics
- [Architecture](./doc/ARCHITECTURE.md) — application, D-Bus interface, and
  GNOME Shell extension
- [Changelog](./doc/CHANGELOG.md)
- [Contributing and development setup](./CONTRIBUTING.md)
- Command-line reference: `man projecteur`

## About Projecteur

Projecteur was created by Jahn Fuchs and transferred to Guillaume Binet in 2026.
The current development line is a native GNOME port: a C++23 / GTK 4 /
libadwaita application with a GNOME Shell extension for the overlay and live
zoom, and Logitech Spotlight 2 support. Please report problems in the
[Projecteur issue tracker](https://github.com/r202-coe-psu/gnome-projecteur/issues).

## License

Projecteur is available under the [MIT License](./LICENSE.md).

Copyright © 2018–2021 Jahn Fuchs. Current development copyright © 2026
Guillaume Binet and Projecteur contributors.
