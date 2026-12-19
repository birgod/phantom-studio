#pragma once

#include <plugin/PhPlugin.hpp>

// Panasonic PTZ cameras, as devices (PhPanasonicPtzResource.hpp).
class PhPanasonicPtzPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhPanasonicPtzPlugin)
