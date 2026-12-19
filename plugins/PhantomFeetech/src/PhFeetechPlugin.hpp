#pragma once

#include <plugin/PhPlugin.hpp>

// Feetech serial bus servos as a device (PhFeetechBusResource.hpp).
class PhFeetechPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhFeetechPlugin)
