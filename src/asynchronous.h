// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <functional>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>

#include <glibmm/main.h>

namespace projecteur::async {

/// Mixin that gives an object lifetime-safe callbacks on the GLib main loop.
///
/// Projecteur is single threaded: every callback runs on the default GLib main context.
/// The guarantee this class provides is about *lifetime*: a callback created with
/// makeSafeCallback() or a task posted with postSelf() is silently dropped when the owning
/// object has been destroyed in the meantime (the GLib equivalent of the former QPointer guard).
///
/// Example:
/// @code
/// class MyClass : public async::Async<MyClass> {
///   void f() { conn.sendRequest(msg, makeSafeCallback([this](MsgResult r, Message&& m) {...})); }
/// };
/// @endcode
template <typename T>
class Async
{
protected:
  /// Posted tasks run with default (not idle) priority, like Qt's queued invocations. GLib only
  /// dispatches the highest priority ready sources, so idle priority could starve them while a
  /// presenter streams input events.
  static constexpr int PostPriority = Glib::PRIORITY_DEFAULT;

  Async() = default;
  ~Async() = default;
  Async(const Async&) = delete;
  Async& operator=(const Async&) = delete;

  /// Returns a function object that only invokes `f` while this object is alive.
  /// With `autoConnection == true` (default) `f` runs directly inside the call, otherwise it is
  /// deferred to the next main loop iteration.
  template <typename F>
  auto makeSafeCallback(F&& f, bool autoConnection = true)
  {
    return [alive = std::weak_ptr<void>(m_alive), autoConnection,
            f = std::forward<F>(f)]<typename... Args>(Args&&... args) mutable {
      if (alive.expired()) { return; }
      if (autoConnection) {
        std::invoke(f, std::forward<Args>(args)...);
        return;
      }
      Glib::signal_idle().connect_once(
        [alive, f, captured = std::make_tuple(std::decay_t<Args>(std::forward<Args>(args))...)]() mutable {
          if (alive.expired()) { return; }
          std::apply(f, std::move(captured));
        },
        PostPriority);
    };
  }

  /// Post a function to the next main loop iteration.
  template <typename F>
  void postSelf(F&& function)
  {
    Glib::signal_idle().connect_once(
      [alive = std::weak_ptr<void>(m_alive), function = std::forward<F>(function)]() mutable {
        if (!alive.expired()) { function(); }
      },
      PostPriority);
  }

public:
  /// Post a task to the main loop, dropped if the object dies before it runs.
  template <typename Task>
  void postTask(Task&& task)
  {
    postSelf(std::forward<Task>(task));
  }

  /// Post a task and call `callback` afterwards (with the task's result, if any).
  template <typename Task, typename Callback>
  void postCallback(Task&& task, Callback&& callback)
  {
    postSelf([task = std::forward<Task>(task), callback = std::forward<Callback>(callback)]() mutable {
      if constexpr (std::is_void_v<std::invoke_result_t<Task&>>) {
        task();
        callback();
      } else {
        callback(task());
      }
    });
  }

private:
  std::shared_ptr<void> m_alive = std::make_shared<int>(0);
};

} // namespace projecteur::async
