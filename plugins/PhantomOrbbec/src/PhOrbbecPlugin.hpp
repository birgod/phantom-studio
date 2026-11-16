#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Orbbec depth cameras as sensor devices (PhOrbbecDeviceResource).
class PhOrbbecPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhOrbbecPlugin)
