#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PhTextureResource;

// Bridges a graph image onto a GPU texture resource: pushes the incoming image
// into the referenced texture, which re-uploads it on its owner's render
// thread. Point a sprite at the same texture to display the graph output live.
class PH_API PhImageToTextureNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageToTextureNode();
  ~PhImageToTextureNode() override;

  PhRef<PhTextureResource> texture() const;
  void setTexture(PhRef<PhTextureResource> texture);

  void process() override;
};
