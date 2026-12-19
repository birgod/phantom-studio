#pragma once

#include <plugin/PhPlugin.hpp>

// Hokuyo 2D LiDARs as sensor devices (PhUrgResource).
class PhUrgPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhUrgPlugin)
