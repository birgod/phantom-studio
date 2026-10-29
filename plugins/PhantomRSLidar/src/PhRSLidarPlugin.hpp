#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// RoboSense LiDARs as sensor devices (PhRSLidarResource).
class PhRSLidarPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRSLidarPlugin)
