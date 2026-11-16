#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

// PhantomSyphon: share textures with other applications on this computer.
//
// Two asset types, one per direction: SyphonOutputResource serves a canvas as a
// Syphon server, and SyphonTextureResource shows a server as a texture. Both
// hand the engine's Metal device the IOSurface Syphon shares, so neither
// copies a frame (see PhSyphonSurface).
class PhSyphonPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};
