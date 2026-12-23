#pragma once

#include <plugin/PhPlugin.hpp>

// PosiStageNet in and out (PhPsnReceiverResource.hpp, PhPsnSenderResource.hpp).
class PhPsnPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhPsnPlugin)
