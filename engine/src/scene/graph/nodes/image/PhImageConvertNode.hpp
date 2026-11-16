#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Converts the input image to a target pixel format (e.g. RGB->grayscale).
class PH_API PhImageConvertNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageConvertNode();
  ~PhImageConvertNode() override;

  PhPixelFormat targetFormat() const;
  void setTargetFormat(PhPixelFormat format);

  void process() override;
};
