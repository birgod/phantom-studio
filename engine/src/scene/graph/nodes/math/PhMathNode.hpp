#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Combines two numeric inputs (a, b) into one output via the selected op.
class PH_API PhMathNode : public PhGraphNode {
public:
  enum class Operation {
    Add,
    Subtract,
    Multiply,
    Divide,
    Modulo,
    Power,
    Min,
    Max
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMathNode();
  ~PhMathNode() override;

  Operation operation() const;
  void setOperation(Operation operation);

  void process() override;
};
