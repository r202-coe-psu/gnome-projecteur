// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <chrono>
#include <utility>

#include <glibmm/main.h>
#include <sigc++/sigc++.h>

namespace projecteur {

/// Small QTimer-like wrapper around GLib timeout sources (main loop only).
///
/// The source is removed automatically when the Timer is destroyed, so a slot can never
/// run after its owner is gone.
class Timer
{
public:
  using Duration = std::chrono::milliseconds;

  Timer() = default;
  explicit Timer(Duration interval, bool singleShot = false)
    : m_interval(interval), m_singleShot(singleShot) {}
  ~Timer() { stop(); }

  Timer(const Timer&) = delete;
  Timer& operator=(const Timer&) = delete;

  /// Emitted on every timeout.
  sigc::signal<void()> timeout;

  void setInterval(Duration interval) { m_interval = interval; }
  [[nodiscard]] Duration interval() const noexcept { return m_interval; }
  void setSingleShot(bool singleShot) noexcept { m_singleShot = singleShot; }
  [[nodiscard]] bool isSingleShot() const noexcept { return m_singleShot; }
  [[nodiscard]] bool isActive() const noexcept { return m_connection.connected(); }

  /// (Re)start the timer with the current interval.
  void start()
  {
    stop();
    m_connection = Glib::signal_timeout().connect(
      [this] {
        const bool again = !m_singleShot;
        if (!again) { m_connection.disconnect(); }
        timeout.emit(); // may delete or restart this timer: do not touch members afterwards
        return again;
      },
      static_cast<unsigned>(m_interval.count()));
  }

  void start(Duration interval)
  {
    m_interval = interval;
    start();
  }

  void stop() { m_connection.disconnect(); }

  /// Fire-and-forget single shot; the callback is dropped if `tracked` is destroyed first.
  template <typename F>
  static void singleShot(Duration delay, sigc::trackable& tracked, F&& f)
  {
    Glib::signal_timeout().connect_once(sigc::track_object(std::forward<F>(f), tracked),
                                        static_cast<unsigned>(delay.count()));
  }

private:
  sigc::connection m_connection;
  Duration m_interval{0};
  bool m_singleShot = false;
};

} // namespace projecteur
