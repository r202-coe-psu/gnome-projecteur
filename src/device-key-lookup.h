// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "device-defs.h"
#include "deviceinput.h"

#include <string>

namespace projecteur::KeyName {

/// Human readable (translated) name of a presenter button, e.g. "Next", or an empty string.
[[nodiscard]] const std::string& lookup(const DeviceId& dId, const DeviceInputEvent& die);

} // namespace projecteur::KeyName
