#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// The VMC protocol's receiving side as a device (PhVmcReceiverResource.hpp).
class PhVmcPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhVmcPlugin)
