#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Reshapes a tensor to a comma-separated target shape (e.g. "1,3,224,224").
// The element count must match the input.
class PH_API PhTensorReshapeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTensorReshapeNode();
  ~PhTensorReshapeNode() override;

  const std::string &shapeText() const;
  void setShapeText(const std::string &text);

  void process() override;
};
