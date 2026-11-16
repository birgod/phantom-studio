#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Registers Pinocchio's kinematics with PhKinematicsServer as "pinocchio".
class PhPinocchioPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhPinocchioPlugin)
