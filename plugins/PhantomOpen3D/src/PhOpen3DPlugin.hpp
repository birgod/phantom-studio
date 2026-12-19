#pragma once

#include <plugin/PhPlugin.hpp>

// Open3D as the engine's surface ("surface") and from-scratch point cloud
// alignment ("registration") providers.
class PhOpen3DPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhOpen3DPlugin)
