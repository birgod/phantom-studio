#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhImage.hpp"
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
