#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>

// Registers the RealSense provider with PhSensorServer.
class PhRealsensePlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;

private:
  bool _initialized = false;
};

PH_REGISTER_PLUGIN(PhRealsensePlugin)
