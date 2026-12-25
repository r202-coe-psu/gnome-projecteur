// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "deviceinput.h"

#include <memory>
#include <optional>
#include <vector>

#include <gtkmm/box.h>
#include <gtkmm/listbox.h>

namespace projecteur {
class DeviceConnection;
class Settings;
} // namespace projecteur

namespace projecteur::ui {

/// Editor for the button mapping (input map configuration) of one presenter.
///
/// Every row maps a recorded presenter input sequence to an action. Changes are applied to the
/// device's InputMapper immediately; the device manager stores them in the settings.
class InputMappingEditor : public Gtk::Box
{
public:
  InputMappingEditor(Settings& settings, std::shared_ptr<DeviceConnection> connection);
  ~InputMappingEditor() override;

private:
  struct Item {
    KeyEventSequence sequence;
    std::shared_ptr<Action> action;
  };

  void rebuildRows();
  /// Rebuild the rows on the next main loop iteration (row widgets may be emitting signals).
  void scheduleRebuild();
  Gtk::Widget* createRow(size_t index);
  void commit();
  void addItem();
  void removeItem(size_t index);
  void setInputSequence(size_t index, const KeyEventSequence& sequence);
  void setActionType(size_t index, Action::Type type);
  void startRecording(size_t index);
  void stopRecording();
  [[nodiscard]] std::string sequenceText(const KeyEventSequence& sequence) const;
  [[nodiscard]] bool isDuplicate(const KeyEventSequence& sequence) const;

  Settings& m_settings;
  std::shared_ptr<DeviceConnection> m_connection;
  std::shared_ptr<InputMapper> m_inputMapper;
  std::vector<Item> m_items;
  Gtk::ListBox* m_list = nullptr; ///< owned by the containing group (managed)
  std::optional<size_t> m_recordingIndex;
  KeyEventSequence m_recorded;
  std::vector<sigc::scoped_connection> m_connections;
  sigc::scoped_connection m_rebuildIdle;
};

} // namespace projecteur::ui
