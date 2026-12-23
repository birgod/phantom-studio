#pragma once

#include <plugin/PhPlugin.hpp>

// Microcontrollers that run Firmata, as pin headers
// (PhFirmataBoardResource.hpp).
class PhFirmataPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhFirmataPlugin)
