// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "timer.h"

#include <chrono>

#include <sigc++/sigc++.h>

namespace projecteur {

class DeviceCommandHelper;
class Settings;
class Spotlight;

/// Presentation countdown timer. Can start on the next slide navigation button press and
/// vibrates compatible presenters when the time is up.
class PresentationTimer : public sigc::trackable
{
public:
  enum class State { Idle, Running, Completed };

  static constexpr int MinimumDurationSeconds = 60;
  static constexpr int MaximumDurationSeconds = 180 * 60;

  PresentationTimer(Settings& settings, Spotlight& spotlight,
                    DeviceCommandHelper& deviceCommandHelper);

  [[nodiscard]] State state() const { return m_state; }
  /// "idle", "running" or "completed" (D-Bus TimerState property)
  [[nodiscard]] const char* stateName() const;
  [[nodiscard]] bool enabled() const { return m_enabled; }
  [[nodiscard]] int durationSeconds() const { return m_durationSeconds; }
  [[nodiscard]] int remainingSeconds() const { return m_remainingSeconds; }

  void setEnabled(bool enabled);
  /// Start the countdown if enabled and idle.
  void start();
  /// (Re)start the countdown if enabled.
  void restart();
  void reset();
  void setDurationSeconds(int seconds);

  // --- signals
  sigc::signal<void(bool)> enabledChanged;
  sigc::signal<void(State)> stateChanged;
  sigc::signal<void(int)> durationSecondsChanged;
  sigc::signal<void(int)> remainingSecondsChanged;

private:
  using Clock = std::chrono::steady_clock;
  void updateRemaining();
  void beginCountdown();
  void setState(State state);
  void setRemainingSeconds(int seconds);

  Settings& m_settings;
  Spotlight& m_spotlight;
  DeviceCommandHelper& m_deviceCommandHelper;
  Timer m_updateTimer;
  Clock::time_point m_deadline;
  bool m_enabled = false;
  State m_state = State::Idle;
  int m_durationSeconds = 15 * 60;
  int m_remainingSeconds = m_durationSeconds;
};

} // namespace projecteur
