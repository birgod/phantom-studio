#pragma once

#include <plugin/PhPlugin.hpp>

// RFID reader devices: the chips this plugin drives directly
// (PhRfidChipDevices.hpp) and the readers reached through liblogicalaccess
// (PhLogicalAccessReaderResource).
class PhRfidPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRfidPlugin)
