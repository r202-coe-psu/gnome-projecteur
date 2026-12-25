# Troubleshooting Projecteur

Start with the checks below. If you still need help, open an issue in the
[Projecteur issue tracker](https://github.com/gbin/Projecteur/issues) and
include:

```sh
projecteur --fullversion
projecteur --device-scan
gnome-extensions info projecteur@gbin.github.com
```

Also mention your Linux distribution, GNOME version (`gnome-shell --version`),
presenter model, and whether it is connected over USB or Bluetooth.

## Confirm the supported desktop

The current development line requires GNOME Shell 48 or newer on Wayland.
Check the session:

```sh
printf '%s\n' "$XDG_CURRENT_DESKTOP"
printf '%s\n' "$XDG_SESSION_TYPE"
gnome-shell --version
```

The session type must report `wayland`.

## The spotlight does not appear

The overlay is drawn by the Projecteur GNOME Shell extension. Check that it is
installed and enabled:

```sh
gnome-extensions info projecteur@gbin.github.com
gnome-extensions enable projecteur@gbin.github.com
```

- **The extension is not listed:** GNOME Shell on Wayland only discovers newly
  installed extensions at login. Log out and back in after installing
  Projecteur.
- **State `ERROR`:** see the GNOME Shell log for the reason:
  `journalctl -b -o cat /usr/bin/gnome-shell | grep -i projecteur`. A missing
  `org.projecteur.Projecteur` schema means the application is not installed
  system-wide (`sudo cmake --install build`).
- **State `OUT OF DATE`:** the extension does not list your GNOME Shell version.
- **User extensions are disabled:** enable them in the Extensions app, or with
  `gsettings set org.gnome.shell disable-user-extensions false`.

The preferences window shows the extension state under **General** and a banner
when the overlay cannot be shown.

Also check that the overlay is enabled (**Preferences → Spotlight → Spotlight
Overlay**) and that the application is running: the top bar menu shows
**Start Projecteur** otherwise. Use **Show Spotlight** in the top bar menu to test
the overlay without a presenter.

## Presenter is not connected

Ask Projecteur to list supported devices and their access state:

```sh
projecteur --device-scan
```

If the presenter is detected but is not readable or writable, reload the
installed udev rules and reconnect it:

```sh
sudo udevadm control --reload-rules
sudo udevadm trigger
```

You can also confirm that Linux sees a Logitech input device:

```sh
grep -A 5 "Vendor=046d" /proc/bus/input/devices
```

For the relevant `/dev/input/eventN` path, check access:

```sh
test -r /dev/input/eventN && echo readable || echo not-readable
test -w /dev/input/eventN && echo writable || echo not-writable
```

Conflicting hand-written and package-installed Projecteur rules can produce
surprising permissions. Check for duplicate `55-projecteur.rules` files under
`/etc/udev/rules.d`, `/run/udev/rules.d`, `/usr/lib/udev/rules.d`, and
`/lib/udev/rules.d`.

Detailed device logs:

```sh
projecteur --command quit
G_MESSAGES_DEBUG="projecteur.device projecteur.hid" projecteur
```

## Button mapping does nothing

Button mapping needs write access to `/dev/uinput` (granted to the active user
by the installed udev rules) so Projecteur can create its virtual mouse and
keyboard. Check the log for `Created uinput device` messages:

```sh
G_MESSAGES_DEBUG=projecteur.virtualdevice projecteur
```

Projecteur must not be started with `--disable-uinput`.

## Zoom does not work

Live zoom is part of the GNOME Shell extension and needs no extra permission.
Enable **Zoom** under **Preferences → Spotlight → Effects** and check that the
extension is enabled (see above). Very old graphics drivers without GLSL
support cannot run the zoom shader; the GNOME Shell log then reports a shader
compilation error.

## Top bar menu is missing

Confirm that the extension is enabled, and that Projecteur was not started with
`--hide-systray-icon`. When Projecteur is not running, the menu stays available
with a **Start Projecteur** entry.

## Reset the configuration

Projecteur stores its settings with GSettings. Reset everything with:

```sh
gsettings reset-recursively org.projecteur.Projecteur
```

To test with clean settings without touching your existing configuration,
start Projecteur with a separate file:

```sh
projecteur --cfg /tmp/projecteur-clean-test.ini --show-dialog
```

Note that the GNOME Shell extension always uses the regular settings, so the
overlay keeps its normal appearance in that case.
