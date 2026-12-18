#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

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
  int cropWidth() const;
  void setCropWidth(int cropWidth);
  int cropHeight() const;
  void setCropHeight(int cropHeight);

  void process() override;
};
