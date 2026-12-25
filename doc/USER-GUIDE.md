# Projecteur user guide

This guide covers the controls you are likely to set once and rely on during
every presentation. For installation and the product overview, start with the
[README](../README.md).

## Everyday workflow

Launch Projecteur from the application grid to open its preferences. Projecteur
keeps running in the background after the window is closed. During normal use,
its menu in the GNOME top bar shows connected presenters and battery levels and
provides quick access to:

- the spotlight overlay switch and **Show Spotlight** for testing;
- the current spotlight preset;
- presentation timer controls;
- preferences and **Quit Projecteur**.

When Projecteur is not running, the same menu offers **Start Projecteur**.

The spotlight overlay, live zoom and top bar menu are provided by the Projecteur
GNOME Shell extension, which is installed together with the application. If the
preferences window shows a banner about the extension, follow it: after a fresh
installation, log out and back in, then enable the extension.

Connection, battery, access-error, and timer notifications use GNOME's
notification system. Customize them under **Settings → Notifications →
Projecteur**.

Projecteur stores its settings with GSettings under
`/org/projecteur/Projecteur/`. Inspect them with
`gsettings list-recursively org.projecteur.Projecteur`, or use `--cfg FILE` to
keep a separate settings file.

## Spotlight and presets

Under **Preferences → Spotlight**, you can configure:

- spotlight size, shape (circle, rounded square, star, n-gon), and rotation;
- shade color and opacity, and whether all monitors are shaded;
- laser dot appearance (solid or diffuse) and fading trail, plus the border;
- the mouse cursor while the spotlight is shown (hidden, default, crosshair, or
  a pointer arrow);
- zoom level and content type.

Save combinations as presets when different situations need different treatment:
for example, a small dot for slides, a large text magnifier for a code demo, and
a borderless highlight for video. The save button next to the preset selector
stores the current settings under a new name.

Presets are ordered alphabetically. Prefix names with numbers if you want a fixed
cycle order, such as `1 Slides`, `2 Demo`, and `3 Questions`.

## Live zoom modes

Zoom magnifies a live clone of the GNOME Shell scene, the same technique the GNOME
accessibility magnifier uses. Videos, animations, and other changing content keep
updating inside the magnifier, and no screen sharing permission is needed.

| Mode | Best for | Behavior |
| --- | --- | --- |
| **Smooth (images)** | Photographs, video, gradients, and mixed content | Bilinear filtering produces continuous tones and few scaling artifacts. |
| **Text and UI** | Documents, terminals, diagrams, and application controls | Smooth scaling plus bounded edge enhancement makes interface details easier to read. |
| **Pixel perfect** | Pixel art, source-pixel inspection, and debugging | Nearest-neighbor scaling preserves the source pixels; text may look blocky. |

The selected mode is stored in each preset. **Text and UI** improves the
magnified raster; it cannot rerender text as vectors.

## Keyboard shortcuts and device-free use

Set a global shortcut for **Toggle Spotlight** under **Preferences → General**.
No key combination is assigned by default.

Every other action can be bound to a custom shortcut in **Settings → Keyboard →
Keyboard Shortcuts → Custom Shortcuts** with a command such as:

```sh
gapplication action org.projecteur.Projecteur next-preset
```

Available actions: `toggle-spotlight`, `next-preset`, `previous-preset`,
`start-timer`, `restart-timer`, `reset-timer`, `preferences`, `about`, and `quit`.

This also makes Projecteur useful without presenter hardware: assign **Toggle
Spotlight**, then use it while sharing your screen in a meeting or recording a
demo.

## Presentation timer

The top bar menu and **Preferences → General** can start the timer immediately
or arm it for the next presenter button press (**Start on Next Slide**). While it
runs, the top bar icon shows the remaining minutes; the badge turns yellow in the
last five minutes and red in the last minute.

When time expires, Projecteur sends a notification and compatible presenters—
including Logitech Spotlight models—vibrate with the strength configured on the
Devices page.

## Button mapping

On **Preferences → Devices**, Projecteur can map presenter input to:

- a keyboard sequence (up to four key combinations);
- cycling through spotlight presets;
- toggling the spotlight overlay;
- vertical or horizontal scrolling and volume control (Logitech hold gestures).

Click **+** to add a mapping, then press the presenter buttons to record the
input sequence. Click the input again to re-record it. Choose the action in the
drop-down and, for key sequences, click **Set keys…** and press the keys. Key
combinations that GNOME Shell handles itself—such as Alt+Tab or Super—can be
picked from the buttons in that dialog.

Keyboard sequences are especially useful for presentation software shortcuts.
Projecteur grabs presenter events and forwards unmapped input through a virtual
uinput device. Starting with `--disable-uinput` disables both event grabbing and
button mapping.

### Logitech hold gestures

Logitech Spotlight devices distinguish three interactions for the Next and Back
buttons:

1. tap;
2. long press;
3. hold while moving the presenter.

Record taps and long presses directly. To map hold-and-move, wake the presenter
with any button, then choose **Next Hold Move** or **Back Hold Move** from the
menu button next to the input sequence.

Avoid mapping both long press and hold-and-move on the same button unless you
want both actions to run when the button is held during movement.

## Command-line control

Projecteur can control an already running instance from scripts. Common examples:

```sh
projecteur --command spot=toggle
projecteur --command settings=show
projecteur --command preset="2 Demo"
projecteur --command zoom=on --command zoom.factor=3
```

Run `projecteur --list-properties` for every property, and `projecteur --help`
or `man projecteur` for the complete command reference. The same functionality
is available on D-Bus (`org.projecteur.Projecteur`, object
`/org/projecteur/Projecteur/Control`).
