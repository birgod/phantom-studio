#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// OpenMVG as the engine's structure from motion ("sfm"): the Photo
// Reconstruction asset's ways.
class PhOpenMVGPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhOpenMVGPlugin)
