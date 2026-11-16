#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Extracts a rectangular region from the input image.
class PH_API PhImageCropNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageCropNode();
  ~PhImageCropNode() override;

  int x() const;
  void setX(int x);
  int y() const;
  void setY(int y);
  int width() const;
  void setWidth(int width);
  int height() const;
  void setHeight(int height);

  void process() override;
};
