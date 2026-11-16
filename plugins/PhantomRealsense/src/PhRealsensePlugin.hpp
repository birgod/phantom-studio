#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Intel RealSense cameras as sensor devices (PhRealsenseDeviceResource).
class PhRealsensePlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRealsensePlugin)
