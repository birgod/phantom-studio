#pragma once

#include "core/PhImageOps.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Composites the "over" image onto the "base" image.
class PH_API PhImageBlendNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageBlendNode();
  ~PhImageBlendNode() override;

  PhImageOps::BlendMode mode() const;
  void setMode(PhImageOps::BlendMode mode);
  float opacity() const;
  void setOpacity(float opacity);

  void process() override;
};
