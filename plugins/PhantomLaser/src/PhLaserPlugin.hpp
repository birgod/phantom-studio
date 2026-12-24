#pragma once

#include <plugin/PhPlugin.hpp>

// Laser projectors as a device (PhLaserOutputResource.hpp).
class PhLaserPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhLaserPlugin)
