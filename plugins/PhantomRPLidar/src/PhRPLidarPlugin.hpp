#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Slamtec RPLIDARs as sensor devices (PhRPLidarResource).
class PhRPLidarPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRPLidarPlugin)
