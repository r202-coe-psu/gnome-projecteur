// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "deviceinput.h"

#include <functional>
#include <string>

#include <gtkmm/widget.h>

namespace projecteur::ui {

/// Ask for a key sequence (up to four key combinations) that a presenter button should emit on
/// the virtual keyboard. `onDone` is only called if the user confirmed a sequence.
void captureKeySequence(Gtk::Widget& parent, std::function<void(const NativeKeySequence&)> onDone);

/// Ask for a single keyboard shortcut in GTK accelerator syntax (e.g. "<Control><Alt>s").
/// `onDone` receives an empty string when the shortcut was cleared.
void captureAccelerator(Gtk::Widget& parent, std::function<void(const std::string&)> onDone);

} // namespace projecteur::ui
