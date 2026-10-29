#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// Ouster LiDARs as sensor devices (PhOusterLidarResource).
class PhOusterPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhOusterPlugin)
