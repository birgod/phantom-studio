#pragma once

#include <plugin/PhPlugin.hpp>

// PhantomAssimp: mesh formats through the Open Asset Import Library. Mapping
// the module registers PhAssimpCodec, which PhSceneContainer3dResource picks up
// by extension, so the plugin object itself has nothing to do.
class PhAssimpPlugin : public PhPlugin {
public:
  bool initialize() override { return true; }
  void finalize() override {}
};
