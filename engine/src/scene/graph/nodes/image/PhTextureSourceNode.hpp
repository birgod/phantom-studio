#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PhTextureResource;

// Source node: emits the CPU image of a referenced texture resource onto the
// graph, so an image added to the project's resources can be processed by image
// nodes. Currently supports PhImageTextureResource (CPU-direct via getImage);
// GPU-only textures (render targets) would need async readback and are not
// handled yet.
class PH_API PhTextureSourceNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTextureSourceNode();
  ~PhTextureSourceNode() override;

  PhRef<PhTextureResource> texture() const;
  void setTexture(PhRef<PhTextureResource> texture);

  void process() override;

protected:
};
