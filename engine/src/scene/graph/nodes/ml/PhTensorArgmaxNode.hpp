#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Classification sink: outputs the argmax index and its score over a Float32
// tensor. Optionally softmax-normalizes first so the score reads as a
// probability.
class PH_API PhTensorArgmaxNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTensorArgmaxNode();
  ~PhTensorArgmaxNode() override;

  bool softmax() const;
  void setSoftmax(bool enabled);

  void process() override;
};
