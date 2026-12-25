// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include <utility>

#include <unistd.h>

namespace projecteur {

/// Move-only RAII owner of a POSIX file descriptor.
class UniqueFd
{
public:
  UniqueFd() noexcept = default;
  explicit UniqueFd(int fd) noexcept : m_fd(fd) {}
  ~UniqueFd() { reset(); }

  UniqueFd(const UniqueFd&) = delete;
  UniqueFd& operator=(const UniqueFd&) = delete;
  UniqueFd(UniqueFd&& other) noexcept : m_fd(other.release()) {}
  UniqueFd& operator=(UniqueFd&& other) noexcept
  {
    if (this != &other) { reset(other.release()); }
    return *this;
  }

  [[nodiscard]] int get() const noexcept { return m_fd; }
  [[nodiscard]] bool valid() const noexcept { return m_fd >= 0; }
  explicit operator bool() const noexcept { return valid(); }

  /// Give up ownership without closing.
  [[nodiscard]] int release() noexcept { return std::exchange(m_fd, -1); }

  void reset(int fd = -1) noexcept
  {
    if (m_fd >= 0) { ::close(m_fd); }
    m_fd = fd;
  }

private:
  int m_fd = -1;
};

} // namespace projecteur
