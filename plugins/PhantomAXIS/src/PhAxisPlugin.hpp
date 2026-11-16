#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// AXIS network cameras, as devices (PhAxisCameraResource.hpp).
class PhAxisPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhAxisPlugin)
