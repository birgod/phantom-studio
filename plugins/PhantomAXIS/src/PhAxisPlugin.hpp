#pragma once

#include <plugin/PhPlugin.hpp>

// AXIS network cameras, as devices (PhAxisCameraResource.hpp).
class PhAxisPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhAxisPlugin)
