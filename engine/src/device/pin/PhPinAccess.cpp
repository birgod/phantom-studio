#include "device/pin/PhPinAccess.hpp"

#include "reflection/PhReflection.hpp"

std::string phPinListStr(const std::vector<PhPinInfo> &pins, bool pwmOnly) {
  std::string list;
  for (const PhPinInfo &pin : pins) {
    if (pwmOnly && !pin.supportsPwm)
      continue;
    if (!list.empty())
      list += '\n';
    list += std::to_string(pin.number) + "\t" + pin.label;
    if (pin.physical >= 0)
      list += " (pin " + std::to_string(pin.physical) + ")";
  }
  return list;
}

// Shared pin-header enums, reflected once for every pin node's editor.
PH_REGISTRATION {
  PhEnum<PhPinDirection>("PinDirection")
      .module("Peripheral")
      .value("Input", PhPinDirection::Input)
      .value("Output", PhPinDirection::Output);
  PhEnum<PhPinPull>("PinPull")
      .module("Peripheral")
      .value("None", PhPinPull::None)
      .value("Up", PhPinPull::Up)
      .value("Down", PhPinPull::Down);
  PhEnum<PhPinDrive>("PinDrive")
      .module("Peripheral")
      .value("PushPull", PhPinDrive::PushPull)
      .value("OpenDrain", PhPinDrive::OpenDrain)
      .value("OpenSource", PhPinDrive::OpenSource);
  PhEnum<PhPinEdge>("PinEdge")
      .module("Peripheral")
      .value("None", PhPinEdge::None)
      .value("Rising", PhPinEdge::Rising)
      .value("Falling", PhPinEdge::Falling)
      .value("Both", PhPinEdge::Both);
}
