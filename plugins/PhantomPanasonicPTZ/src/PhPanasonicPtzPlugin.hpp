#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Panasonic PTZ cameras, as devices (PhPanasonicPtzResource.hpp).
class PhPanasonicPtzPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhPanasonicPtzPlugin)
