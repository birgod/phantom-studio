#pragma once

#include <settings/PhSettings.hpp>

#include <string>
#include <vector>

// Where the chips that cannot be found are.
//
// The other two backends answer for themselves -- a Port-100 carries a USB id,
// an MFRC522 answers a version register when probed. An RDM6300 does neither:
// it is write-only to the host and says nothing until a tag arrives, so a
// serial port with one on it is indistinguishable from a serial port with a
// GPS, a printer or nothing at all. The only way to know is to be told.
//
// Project scope, because which port the module is wired to is part of the
// piece, not of the machine -- the same reasoning that puts a projector's
// screen name in the project and only the device id in the user's bindings.
class PhRfidChipSettings : public PhSettings {
public:
  // Serial devices with an RDM6300 on them, e.g. "/dev/ttyUSB0".
  std::vector<std::string> rdm6300Ports;

  // Serial devices with a PN532 attached. Named for the same reason, but with
  // one difference that matters: a PN532 answers, so a port declared here is
  // verified before it is offered -- a wrong entry disappears from the list
  // instead of failing later.
  std::vector<std::string> pn532Ports;

  // Input devices that are card readers, e.g. "/dev/input/event19".
  //
  // ⚠️ Only for readers whose name does not say so already. Naming a real
  // keyboard here takes it away from the desktop for as long as a scene holds
  // it, which is why nothing is guessed.
  std::vector<std::string> wedgeDevices;
};
