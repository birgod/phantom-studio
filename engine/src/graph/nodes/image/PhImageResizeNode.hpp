#pragma once

#include "core/PhImageOps.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Scales the input image to a fixed width/height.
class PH_API PhImageResizeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageResizeNode();
  ~PhImageResizeNode() override;

  int imageWidth() const;
  void setImageWidth(int imageWidth);
  int imageHeight() const;
  void setImageHeight(int imageHeight);
  PhImageOps::ResizeFilter filter() const;
  void setFilter(PhImageOps::ResizeFilter filter);

  void process() override;
};
