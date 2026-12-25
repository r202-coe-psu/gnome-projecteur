// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "presentationtimer.h"

#include "device-command-helper.h"
#include "settings.h"
#include "spotlight.h"

#include <algorithm>
#include <cmath>

namespace projecteur {
namespace {
  constexpr std::chrono::milliseconds TimerUpdateInterval{250};
} // namespace

// -------------------------------------------------------------------------------------------------
PresentationTimer::PresentationTimer(Settings& settings, Spotlight& spotlight,
                                     DeviceCommandHelper& deviceCommandHelper)
  : m_settings(settings)
  , m_spotlight(spotlight)
  , m_deviceCommandHelper(deviceCommandHelper)
  , m_updateTimer(TimerUpdateInterval)
  , m_enabled(settings.presentationTimerEnabled())
  , m_durationSeconds(std::clamp(settings.presentationTimerDurationSeconds(),
                                 MinimumDurationSeconds, MaximumDurationSeconds))
  , m_remainingSeconds(m_durationSeconds)
{
  m_updateTimer.timeout.connect([this]() { updateRemaining(); });
  spotlight.slideNavigationPressed.connect(sigc::mem_fun(*this, &PresentationTimer::start));

  // Follow changes made elsewhere (preferences window, another instance)
  settings.presentationTimerEnabledChanged.connect(
    sigc::mem_fun(*this, &PresentationTimer::setEnabled));
  settings.presentationTimerDurationSecondsChanged.connect(
    sigc::mem_fun(*this, &PresentationTimer::setDurationSeconds));
}

// -------------------------------------------------------------------------------------------------
const char* PresentationTimer::stateName() const
{
  switch (m_state) {
  case State::Idle: return "idle";
  case State::Running: return "running";
  case State::Completed: return "completed";
  }
  return "idle";
}

// -------------------------------------------------------------------------------------------------
void PresentationTimer::setEnabled(bool enabled)
{
  if (m_enabled == enabled) { return; }
  m_enabled = enabled;
  m_settings.setPresentationTimerEnabled(enabled);
  enabledChanged.emit(enabled);
  if (!enabled) { reset(); }
}

// -------------------------------------------------------------------------------------------------
void PresentationTimer::start()
{
  if (!m_enabled) { return; }
  if (m_state == State::Idle) { beginCountdown(); }
}

// -------------------------------------------------------------------------------------------------
void PresentationTimer::restart()
{
  if (!m_enabled) { return; }
  beginCountdown();
}

// -------------------------------------------------------------------------------------------------
void PresentationTimer::reset()
{
  m_updateTimer.stop();
  setRemainingSeconds(m_durationSeconds);
  setState(State::Idle);
}

// -------------------------------------------------------------------------------------------------
void PresentationTimer::setDurationSeconds(int seconds)
{
  const int duration = std::clamp(seconds, MinimumDurationSeconds, MaximumDurationSeconds);
  if (m_durationSeconds == duration) { return; }

  m_durationSeconds = duration;
  m_settings.setPresentationTimerDurationSeconds(duration);
  durationSecondsChanged.emit(duration);
  if (m_state == State::Idle) { setRemainingSeconds(duration); }
}

// -------------------------------------------------------------------------------------------------
void PresentationTimer::updateRemaining()
{
  if (m_state != State::Running) { return; }

  const auto remainingMs =
    std::chrono::duration_cast<std::chrono::milliseconds>(m_deadline - Clock::now()).count();
  if (remainingMs > 0) {
    setRemainingSeconds(static_cast<int>((remainingMs + 999) / 1000));
    return;
  }

  m_updateTimer.stop();
  setRemainingSeconds(0);
  setState(State::Completed);

  for (const auto& device : m_spotlight.connectedDevices())
  {
    const int strength = std::clamp(m_settings.devicePresentationTimerHapticStrength(device.id),
                                    0, 100);
    if (strength == 0) { continue; }

    const auto intensity =
      static_cast<uint8_t>(std::lround(static_cast<double>(strength) * 255.0 / 100.0));
    m_deviceCommandHelper.sendVibrateCommand(device.id, intensity, 0);
  }
}

// -------------------------------------------------------------------------------------------------
void PresentationTimer::beginCountdown()
{
  m_deadline = Clock::now() + std::chrono::seconds(m_durationSeconds);
  setRemainingSeconds(m_durationSeconds);
  setState(State::Running);
  m_updateTimer.start();
}

// -------------------------------------------------------------------------------------------------
void PresentationTimer::setState(State state)
{
  if (m_state == state) { return; }
  m_state = state;
  stateChanged.emit(state);
}

// -------------------------------------------------------------------------------------------------
void PresentationTimer::setRemainingSeconds(int seconds)
{
  if (m_remainingSeconds == seconds) { return; }
  m_remainingSeconds = seconds;
  remainingSecondsChanged.emit(seconds);
}

} // namespace projecteur
