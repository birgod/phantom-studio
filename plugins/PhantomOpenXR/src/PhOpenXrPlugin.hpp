#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Headsets through OpenXR (PhOpenXrDeviceResource.hpp).
class PhOpenXrPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhOpenXrPlugin)
