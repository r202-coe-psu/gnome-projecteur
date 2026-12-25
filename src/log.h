// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <format>
#include <string>
#include <string_view>

#include <glib.h>

/// Thin, type-safe std::format front end for GLib logging.
///
/// Every category is a GLib log domain, so debug output is enabled the GNOME way:
///   G_MESSAGES_DEBUG="projecteur.device projecteur.hid" projecteur
///   G_MESSAGES_DEBUG=all projecteur
namespace projecteur::log {

enum class Category {
  Main,
  Command,
  Desktop,
  Device,
  Hid,
  Input,
  Settings,
  VirtualDevice,
};

[[nodiscard]] constexpr const char* domain(Category c) noexcept
{
  switch (c) {
  case Category::Main: return "projecteur.mainapp";
  case Category::Command: return "projecteur.cmdserver";
  case Category::Desktop: return "projecteur.desktop";
  case Category::Device: return "projecteur.device";
  case Category::Hid: return "projecteur.hid";
  case Category::Input: return "projecteur.input";
  case Category::Settings: return "projecteur.settings";
  case Category::VirtualDevice: return "projecteur.virtualdevice";
  }
  return "projecteur";
}

namespace detail {
  inline void write(Category c, GLogLevelFlags level, std::string_view message)
  {
    g_log(domain(c), level, "%.*s", static_cast<int>(message.size()), message.data());
  }
} // namespace detail

template <typename... Args>
void debug(Category c, std::format_string<Args...> fmt, Args&&... args)
{
  detail::write(c, G_LOG_LEVEL_DEBUG, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args>
void info(Category c, std::format_string<Args...> fmt, Args&&... args)
{
  detail::write(c, G_LOG_LEVEL_INFO, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args>
void warning(Category c, std::format_string<Args...> fmt, Args&&... args)
{
  detail::write(c, G_LOG_LEVEL_WARNING, std::format(fmt, std::forward<Args>(args)...));
}

/// Non-fatal error (G_LOG_LEVEL_CRITICAL would abort with G_DEBUG=fatal-criticals).
template <typename... Args>
void error(Category c, std::format_string<Args...> fmt, Args&&... args)
{
  detail::write(c, G_LOG_LEVEL_CRITICAL, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace projecteur::log
