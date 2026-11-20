#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// RTAB-Map as the engine's SLAM provider ("slam"): the SLAM asset's ways.
class PhRTABMapPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhRTABMapPlugin)
