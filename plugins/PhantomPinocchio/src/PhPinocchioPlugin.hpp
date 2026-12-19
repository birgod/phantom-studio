#pragma once

#include <plugin/PhPlugin.hpp>

// Registers Pinocchio's kinematics with PhProviderServer as "pinocchio".
class PhPinocchioPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhPinocchioPlugin)
