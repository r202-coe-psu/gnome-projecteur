// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "device-key-lookup.h"

#include "enum-helper.h"
#include "i18n.h"

#include <linux/input.h>

#include <unordered_map>

namespace projecteur {
namespace {
  // -----------------------------------------------------------------------------------------------
  constexpr uint32_t eHash(uint16_t type, uint16_t code)
  {
    return (static_cast<uint32_t>(type) << 16) | static_cast<uint32_t>(code);
  }

  // -----------------------------------------------------------------------------------------------
  constexpr uint32_t eHash(const DeviceInputEvent& die) {
    return eHash(die.type, die.code);
  }

  // -----------------------------------------------------------------------------------------------
  constexpr uint32_t dHash(uint16_t vendorId, uint16_t productId)
  {
    return (static_cast<uint32_t>(vendorId) << 16) | productId;
  }
} // end anonymous namespace

namespace KeyName {
// -------------------------------------------------------------------------------------------------
const std::string& lookup(const DeviceId& dId, const DeviceInputEvent& die)
{
  using KeyNameMap = std::unordered_map<uint32_t, const std::string>;

  static const KeyNameMap logitechSpotlightMapping = {
    {eHash(EV_KEY, BTN_LEFT), i18n("Click")},
    {eHash(EV_KEY, KEY_RIGHT), i18n("Next")},
    {eHash(EV_KEY, KEY_LEFT), i18n("Back")},
    {eHash(EV_KEY, to_integral(SpecialKeys::Key::NextHold)),
     SpecialKeys::eventSequenceInfo(SpecialKeys::Key::NextHold).name},
    {eHash(EV_KEY, to_integral(SpecialKeys::Key::BackHold)),
     SpecialKeys::eventSequenceInfo(SpecialKeys::Key::BackHold).name},
  };

  static const KeyNameMap avattoH100Mapping = {
    {eHash(EV_KEY, BTN_LEFT), i18n("Click")},
    {eHash(EV_KEY, KEY_PAGEDOWN), i18n("Down")},
    {eHash(EV_KEY, KEY_PAGEUP), i18n("Up")},
  };

  static const std::unordered_map<uint32_t, const KeyNameMap&> map = {
    {dHash(0x046d, 0xc53e), logitechSpotlightMapping}, // Spotlight USB
    {dHash(0x046d, 0xb503), logitechSpotlightMapping}, // Spotlight Bluetooth
    {dHash(0x046d, 0xc548), logitechSpotlightMapping}, // Spotlight 2 USB-C receiver
    {dHash(0x046d, 0xb506), logitechSpotlightMapping}, // Spotlight 2 Bluetooth
    {dHash(0x0c45, 0x8101), avattoH100Mapping},        // Avatto H100, August WP200
  };

  // check for device id
  if (const auto dit = map.find(dHash(dId.vendorId, dId.productId)); dit != map.cend())
  {
    // check for key event sequence
    const auto& kesMap = dit->second;
    if (const auto kit = kesMap.find(eHash(die)); kit != kesMap.cend()) {
      return kit->second;
    }
  }

  static const std::string notFound;
  return notFound;
}
} // end namespace KeyName
} // namespace projecteur
