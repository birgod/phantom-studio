#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PTZ cameras that speak VISCA, as devices (PhViscaCameraResource.hpp).
class PhViscaPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhViscaPlugin)
