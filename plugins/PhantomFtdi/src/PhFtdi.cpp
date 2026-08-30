#include "PhFtdi.hpp"

#include <algorithm>
#include <cstdio>

PhFtdiChipInfo phFtdiChipInfo(PhFtdiChip chip) {
  switch (chip) {
  case PhFtdiChip::FT232R:
    return {"FT232R", 1, 0, 8, false};
  case PhFtdiChip::FT230X:
    return {"FT230X", 1, 0, 8, false};
  case PhFtdiChip::FT2232D:
    return {"FT2232D", 2, 2, 16, false};
  case PhFtdiChip::FT2232H:
    return {"FT2232H", 2, 2, 16, true};
  case PhFtdiChip::FT4232H:
    // Four channels, but only A and B carry an MPSSE engine, and none of them
    // has a high byte.
    return {"FT4232H", 4, 2, 8, true};
  case PhFtdiChip::FT232H:
    return {"FT232H", 1, 1, 16, true};
  case PhFtdiChip::Unknown:
    break;
  }
  return {"Unknown", 1, 0, 8, false};
}

PhFtdiChip phFtdiChipFor(int productId, int bcdDevice) {
  switch (productId) {
  case 0x6001:
    return PhFtdiChip::FT232R;
  case 0x6010:
    // The one ambiguous id in the family.
    return bcdDevice >= 0x0700 ? PhFtdiChip::FT2232H : PhFtdiChip::FT2232D;
  case 0x6011:
    return PhFtdiChip::FT4232H;
  case 0x6014:
    return PhFtdiChip::FT232H;
  case 0x6015:
    return PhFtdiChip::FT230X;
  default:
    break;
  }
  return PhFtdiChip::Unknown;
}

std::string phFtdiPinLabel(int pin) {
  const int channel = phFtdiChannelOf(pin);
  const int bit = phFtdiBitOf(pin);
  if (pin < 0 || channel > 3)
    return {};
  const char letter = static_cast<char>('A' + channel);
  const char byte = bit < 8 ? 'D' : 'C';
  return std::string{letter, byte, static_cast<char>('0' + (bit % 8))};
}

std::vector<PhPinInfo> phFtdiPinMap(PhFtdiChip chip) {
  const PhFtdiChipInfo info = phFtdiChipInfo(chip);
  std::vector<PhPinInfo> pins;
  for (int channel = 0; channel < info.channels; ++channel) {
    // Asynchronous bit-bang only reaches the low byte; the high byte exists
    // only as MPSSE state, so listing it on a UART channel would offer pins
    // nothing can drive.
    const int bits = channel < info.mpsseChannels ? info.bitsPerChannel : 8;
    for (int bit = 0; bit < bits; ++bit) {
      PhPinInfo pin;
      pin.number = phFtdiPin(channel, bit);
      pin.physical = -1; // a breakout header, not a fixed one
      pin.label = phFtdiPinLabel(pin.number);
      pin.supportsPwm = false; // the part has no PWM generator
      pins.push_back(pin);
    }
  }
  return pins;
}

PhPeripheralDeviceInfo phFtdiDeviceInfo(const PhFtdiDeviceInfo &device) {
  PhPeripheralDeviceInfo info;
  info.id = device.id();
  // The name is what the user reads off the part, not what we call the
  // silicon: with three identical cables the serial is the only thing that
  // tells the rows apart.
  info.name = phFtdiChipInfo(device.chip).name;
  if (!device.description.empty())
    info.name = device.description;
  if (!device.serial.empty())
    info.name += " (" + device.serial + ")";
  info.pins = phFtdiPinMap(device.chip);
  return info;
}

std::string PhFtdiDeviceInfo::id() const {
  if (!serial.empty())
    return serial;
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "usb:%u:%u",
                static_cast<unsigned>(busNumber),
                static_cast<unsigned>(address));
  return buffer;
}

bool phFtdiParseUsbId(const std::string &text, int &vendorId, int &productId) {
  unsigned vendor = 0;
  unsigned product = 0;
  char trailing = 0;
  if (std::sscanf(text.c_str(), "%4x:%4x%c", &vendor, &product, &trailing) != 2)
    return false;
  vendorId = static_cast<int>(vendor);
  productId = static_cast<int>(product);
  return true;
}

bool phFtdiMatches(const PhFtdiDeviceInfo &device, const std::string &pattern) {
  if (pattern.empty())
    return true; // "no preference" matches the first device found
  if (pattern == device.serial || pattern == device.description ||
      pattern == device.id())
    return true;
  int vendorId = 0;
  int productId = 0;
  if (phFtdiParseUsbId(pattern, vendorId, productId))
    return vendorId == device.vendorId && productId == device.productId;
  return false;
}
