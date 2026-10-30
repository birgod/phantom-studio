#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// Feetech serial bus servos as a device (PhFeetechBusResource.hpp).
class PhFeetechPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhFeetechPlugin)
