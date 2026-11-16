#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Source node: emits a constant number on its single output port.
class PH_API PhValueNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhValueNode();
  ~PhValueNode() override;

  double value() const;
  void setValue(double value);

  void process() override;
};
