#pragma once

#include "core/PhImageOps.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Scales the input image to a fixed width/height.
class PH_API PhImageResizeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageResizeNode();
  ~PhImageResizeNode() override;

  int width() const;
  void setWidth(int width);
  int height() const;
  void setHeight(int height);
  PhImageOps::ResizeFilter filter() const;
  void setFilter(PhImageOps::ResizeFilter filter);

  void process() override;
};
