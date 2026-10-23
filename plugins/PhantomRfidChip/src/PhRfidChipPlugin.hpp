#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// The reader chips this plugin drives, as RFID reader devices
// (PhRfidChipDevices.hpp).
class PhRfidChipPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRfidChipPlugin)
