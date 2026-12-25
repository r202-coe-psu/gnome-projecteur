// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <format>
#include <string>

#include <glib/gi18n.h>

namespace projecteur {

/// Translate `msgid` (gettext) and format it with std::format syntax, e.g.
/// `i18n("Device '{}' connected.", name)`. Extract with `xgettext --keyword=i18n --keyword=_`.
///
/// A broken translation (bad placeholders) falls back to the untranslated message instead of
/// throwing.
template <typename... Args>
[[nodiscard]] std::string i18n(const char* msgid, const Args&... args)
{
  if constexpr (sizeof...(Args) == 0) {
    return _(msgid);
  } else {
    try {
      return std::vformat(_(msgid), std::make_format_args(args...));
    } catch (const std::format_error&) {
      return std::vformat(msgid, std::make_format_args(args...));
    }
  }
}

/// Plural form of i18n(): `n` selects the gettext plural form, `args` are formatted.
/// Extract with `xgettext --keyword=i18np:1,2`.
template <typename... Args>
[[nodiscard]] std::string i18np(const char* singular, const char* plural, unsigned long n,
                                const Args&... args)
{
  const char* msg = ngettext(singular, plural, n);
  try {
    return std::vformat(msg, std::make_format_args(args...));
  } catch (const std::format_error&) {
    return std::vformat(n == 1 ? singular : plural, std::make_format_args(args...));
  }
}

} // namespace projecteur
