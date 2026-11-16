#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PhantomSpout: share textures with other applications on this computer.
//
// Two asset types, one per direction: SpoutOutputResource sends a canvas as a
// Spout sender, and SpoutTextureResource shows a sender as a texture. Both go
// through a Direct3D 11 device of this plugin's own, because Spout's textures
// are Direct3D 11 ones that the engine's Direct3D 12 device cannot open (see
// PhSpoutBridge).
class PhSpoutPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};
