#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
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

  PhSharedRef<PhTextureResource> texture() const;
  void setTexture(PhSharedRef<PhTextureResource> texture);

  void process() override;
};
