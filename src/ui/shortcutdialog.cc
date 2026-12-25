// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "ui/shortcutdialog.h"

#include <algorithm>
#include <format>
#include <memory>
#include <vector>

#include <adwaita.h>
#include <glib/gi18n.h>
#include <glibmm/main.h>
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/image.h>
#include <gtkmm/label.h>
#include <gtkmm/popovermenu.h>
#include <linux/input-event-codes.h>

namespace projecteur::ui {
namespace {
  constexpr unsigned KeySequenceIntervalMs = 950; // same as the former Qt key sequence editor
  constexpr guint EvdevKeycodeOffset = 8;         // X11/xkb keycodes = evdev codes + 8

  enum class Mode { KeySequence, Accelerator };

  // -----------------------------------------------------------------------------------------------
  bool isModifierKey(guint keyval)
  {
    switch (keyval) {
    case GDK_KEY_Control_L: case GDK_KEY_Control_R:
    case GDK_KEY_Shift_L: case GDK_KEY_Shift_R:
    case GDK_KEY_Alt_L: case GDK_KEY_Alt_R:
    case GDK_KEY_Super_L: case GDK_KEY_Super_R:
    case GDK_KEY_Meta_L: case GDK_KEY_Meta_R:
    case GDK_KEY_ISO_Level3_Shift:
      return true;
    default:
      return false;
    }
  }

  // -----------------------------------------------------------------------------------------------
  uint16_t nativeModifierBit(uint16_t evdevCode)
  {
    using M = NativeKeySequence::Modifier;
    switch (evdevCode) {
    case KEY_LEFTCTRL: return M::LeftCtrl;
    case KEY_RIGHTCTRL: return M::RightCtrl;
    case KEY_LEFTALT: return M::LeftAlt;
    case KEY_RIGHTALT: return M::RightAlt;
    case KEY_LEFTSHIFT: return M::LeftShift;
    case KEY_RIGHTSHIFT: return M::RightShift;
    case KEY_LEFTMETA: return M::LeftMeta;
    case KEY_RIGHTMETA: return M::RightMeta;
    default: return M::NoModifier;
    }
  }

  // -----------------------------------------------------------------------------------------------
  GdkModifierType gdkModifiers(uint16_t nativeModifiers)
  {
    using M = NativeKeySequence::Modifier;
    int mask = 0;
    if (nativeModifiers & (M::LeftCtrl | M::RightCtrl)) { mask |= GDK_CONTROL_MASK; }
    if (nativeModifiers & (M::LeftShift | M::RightShift)) { mask |= GDK_SHIFT_MASK; }
    if (nativeModifiers & M::LeftAlt) { mask |= GDK_ALT_MASK; }
    if (nativeModifiers & (M::LeftMeta | M::RightMeta)) { mask |= GDK_SUPER_MASK; }
    return static_cast<GdkModifierType>(mask);
  }

  // -----------------------------------------------------------------------------------------------
  /// The keyval of a hardware key without any modifiers applied (e.g. '1' instead of '!').
  guint unmodifiedKeyval(guint keycode, guint fallback)
  {
    guint keyval = 0;
    if (gdk_display_translate_key(gdk_display_get_default(), keycode, static_cast<GdkModifierType>(0),
                                  0, &keyval, nullptr, nullptr, nullptr)) {
      return gdk_keyval_to_lower(keyval);
    }
    return gdk_keyval_to_lower(fallback);
  }

  // -----------------------------------------------------------------------------------------------
  struct CaptureState
  {
    Mode mode = Mode::KeySequence;
    AdwDialog* dialog = nullptr;
    Gtk::Label* preview = nullptr;
    Gtk::Button* doneButton = nullptr;

    std::vector<uint16_t> pressedModifiers; ///< evdev codes, in press order
    std::vector<std::string> labels;
    std::vector<uint16_t> nativeModifiers;
    KeyEventSequence events;
    std::string accelerator;
    bool cleared = false;

    sigc::connection finishTimer;
    std::function<void(const NativeKeySequence&)> onSequence;
    std::function<void(const std::string&)> onAccelerator;

    [[nodiscard]] NativeKeySequence sequence() const { return {labels, nativeModifiers, events}; }

    void updatePreview()
    {
      std::string text;
      if (mode == Mode::Accelerator) {
        if (!accelerator.empty()) {
          guint key = 0;
          GdkModifierType mods{};
          gtk_accelerator_parse(accelerator.c_str(), &key, &mods);
          g_autofree char* label = gtk_accelerator_get_label(key, mods);
          text = label;
        }
      } else {
        text = sequence().toString();
      }
      if (text.empty()) {
        preview->set_markup(std::format("<i>{}</i>", _("Press keys…")));
      } else {
        g_autofree char* escaped = g_markup_escape_text(text.c_str(), -1);
        preview->set_markup(std::format("<big><b>{}</b></big>", escaped));
      }
      doneButton->set_sensitive(cleared || !text.empty());
    }

    void finish()
    {
      finishTimer.disconnect();
      if (mode == Mode::Accelerator) {
        if (onAccelerator) { onAccelerator(accelerator); }
      } else if (onSequence) {
        onSequence(sequence());
      }
      onSequence = nullptr;
      onAccelerator = nullptr;
      adw_dialog_close(dialog);
    }

    void clear()
    {
      finishTimer.disconnect();
      labels.clear();
      nativeModifiers.clear();
      events.clear();
      accelerator.clear();
      cleared = true;
      updatePreview();
    }

    void setPredefined(const NativeKeySequence& ks)
    {
      finishTimer.disconnect();
      labels = ks.keyLabels();
      nativeModifiers = ks.nativeModifiers();
      events = ks.nativeSequence();
      updatePreview();
    }

    bool onKeyPressed(guint keyval, guint keycode, Gdk::ModifierType state)
    {
      const auto evdevCode = static_cast<uint16_t>(keycode - EvdevKeycodeOffset);

      if (isModifierKey(keyval)) {
        if (!std::ranges::contains(pressedModifiers, evdevCode)) {
          pressedModifiers.push_back(evdevCode);
        }
        return true;
      }

      const bool noModifiers = pressedModifiers.empty()
        && (static_cast<GdkModifierType>(state) & gtk_accelerator_get_default_mod_mask()) == 0;
      if (keyval == GDK_KEY_Escape && noModifiers) {
        adw_dialog_close(dialog);
        return true;
      }
      if (keyval == GDK_KEY_BackSpace && noModifiers) {
        clear();
        return true;
      }

      uint16_t modifiers = 0;
      for (const auto code : pressedModifiers) { modifiers |= nativeModifierBit(code); }
      const guint baseKeyval = unmodifiedKeyval(keycode, keyval);
      const auto mods = gdkModifiers(modifiers);

      if (mode == Mode::Accelerator) {
        g_autofree char* name = gtk_accelerator_name(baseKeyval, mods);
        accelerator = name;
        updatePreview();
        finish();
        return true;
      }

      if (labels.size() >= NativeKeySequence::MaxKeyCount) { return true; }

      g_autofree char* accelLabel = gtk_accelerator_get_label(baseKeyval, mods);
      std::string label = accelLabel;
      if (modifiers & NativeKeySequence::RightAlt) { label = "AltGr+" + label; }

      KeyEvent pressed;
      KeyEvent released;
      for (const auto code : pressedModifiers) {
        pressed.emplace_back(EV_KEY, code, 1);
        released.emplace_back(EV_KEY, code, 0);
      }
      pressed.emplace_back(EV_KEY, evdevCode, 1);
      released.emplace_back(EV_KEY, evdevCode, 0);
      pressed.emplace_back(EV_SYN, SYN_REPORT, 0);
      released.emplace_back(EV_SYN, SYN_REPORT, 0);

      labels.push_back(std::move(label));
      nativeModifiers.push_back(modifiers);
      events.push_back(std::move(pressed));
      events.push_back(std::move(released));
      updatePreview();

      finishTimer.disconnect();
      if (labels.size() >= NativeKeySequence::MaxKeyCount) {
        finish();
      } else {
        finishTimer = Glib::signal_timeout().connect([this]() {
          finish();
          return false;
        }, KeySequenceIntervalMs);
      }
      return true;
    }

    void onKeyReleased(guint keyval, guint keycode)
    {
      if (isModifierKey(keyval)) {
        std::erase(pressedModifiers, static_cast<uint16_t>(keycode - EvdevKeycodeOffset));
      }
    }
  };

  // -----------------------------------------------------------------------------------------------
  void showDialog(Gtk::Widget& parent, Mode mode,
                  std::function<void(const NativeKeySequence&)> onSequence,
                  std::function<void(const std::string&)> onAccelerator)
  {
    auto state = std::make_shared<CaptureState>();
    state->mode = mode;
    state->onSequence = std::move(onSequence);
    state->onAccelerator = std::move(onAccelerator);

    AdwDialog* dialog = adw_dialog_new();
    state->dialog = dialog;
    adw_dialog_set_title(dialog, mode == Mode::Accelerator ? _("Set Shortcut") : _("Set Key Sequence"));
    adw_dialog_set_content_width(dialog, 440);

    auto* content = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 12);
    content->set_margin(24);

    auto* icon = Gtk::make_managed<Gtk::Image>();
    icon->set_from_icon_name("input-keyboard-symbolic");
    icon->set_pixel_size(64);
    icon->add_css_class("dim-label");
    content->append(*icon);

    auto* instructions = Gtk::make_managed<Gtk::Label>(
      mode == Mode::Accelerator
        ? _("Press the keyboard shortcut that toggles the spotlight.")
        : _("Press up to four key combinations that the presenter button should send."));
    instructions->set_wrap(true);
    instructions->set_justify(Gtk::Justification::CENTER);
    content->append(*instructions);

    state->preview = Gtk::make_managed<Gtk::Label>();
    state->preview->set_selectable(false);
    state->preview->set_margin_top(6);
    state->preview->set_margin_bottom(6);
    content->append(*state->preview);

    auto* hint = Gtk::make_managed<Gtk::Label>(_("Press Esc to cancel or Backspace to clear."));
    hint->add_css_class("dim-label");
    hint->add_css_class("caption");
    content->append(*hint);

    auto* buttons = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 12);
    buttons->set_halign(Gtk::Align::CENTER);
    buttons->set_margin_top(12);

    if (mode == Mode::KeySequence) {
      // Shortcuts that GNOME Shell consumes itself cannot be recorded; offer them directly.
      struct Predefined { const char* label; const NativeKeySequence& (*sequence)(); };
      static constexpr Predefined predefined[] = {
        {"Alt+Tab", &NativeKeySequence::predefined::altTab},
        {"Alt+F4", &NativeKeySequence::predefined::altF4},
        {"Super", &NativeKeySequence::predefined::meta},
      };
      for (const auto& p : predefined) {
        auto* button = Gtk::make_managed<Gtk::Button>(p.label);
        button->set_tooltip_text(_("Use this key combination"));
        button->signal_clicked().connect([state, sequence = p.sequence]() {
          state->setPredefined(sequence());
        });
        buttons->append(*button);
      }
    }

    auto* clearButton = Gtk::make_managed<Gtk::Button>(_("Clear"));
    clearButton->signal_clicked().connect([state]() { state->clear(); });
    buttons->append(*clearButton);

    state->doneButton = Gtk::make_managed<Gtk::Button>(_("Set"));
    state->doneButton->add_css_class("suggested-action");
    state->doneButton->signal_clicked().connect([state]() { state->finish(); });
    buttons->append(*state->doneButton);
    content->append(*buttons);

    GtkWidget* toolbarView = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbarView), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbarView), GTK_WIDGET(content->gobj()));
    adw_dialog_set_child(dialog, toolbarView);

    auto keyController = Gtk::EventControllerKey::create();
    keyController->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    keyController->signal_key_pressed().connect(
      [state](guint keyval, guint keycode, Gdk::ModifierType mods) {
        return state->onKeyPressed(keyval, keycode, mods);
      }, false);
    keyController->signal_key_released().connect(
      [state](guint keyval, guint keycode, Gdk::ModifierType) {
        state->onKeyReleased(keyval, keycode);
      });
    Glib::wrap(GTK_WIDGET(dialog))->add_controller(keyController);

    // The dialog owns the capture state; released when the dialog is closed.
    g_object_set_data_full(G_OBJECT(dialog), "projecteur-capture-state",
                           new std::shared_ptr<CaptureState>(state), [](gpointer data) {
                             auto* holder = static_cast<std::shared_ptr<CaptureState>*>(data);
                             (*holder)->finishTimer.disconnect();
                             delete holder;
                           });

    state->updatePreview();
    adw_dialog_present(dialog, GTK_WIDGET(parent.gobj()));
  }
} // namespace

// -------------------------------------------------------------------------------------------------
void captureKeySequence(Gtk::Widget& parent, std::function<void(const NativeKeySequence&)> onDone)
{
  showDialog(parent, Mode::KeySequence, std::move(onDone), nullptr);
}

// -------------------------------------------------------------------------------------------------
void captureAccelerator(Gtk::Widget& parent, std::function<void(const std::string&)> onDone)
{
  showDialog(parent, Mode::Accelerator, nullptr, std::move(onDone));
}

} // namespace projecteur::ui
