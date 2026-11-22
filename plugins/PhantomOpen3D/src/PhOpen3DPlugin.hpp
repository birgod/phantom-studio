#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// Open3D as the engine's surface ("surface") and from-scratch point cloud
// alignment ("registration") providers.
class PhOpen3DPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhOpen3DPlugin)
