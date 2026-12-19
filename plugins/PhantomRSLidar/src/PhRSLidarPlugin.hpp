#pragma once

#include <plugin/PhPlugin.hpp>

// RoboSense LiDARs as sensor devices (PhRSLidarResource).
class PhRSLidarPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRSLidarPlugin)
