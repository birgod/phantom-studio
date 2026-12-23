#pragma once

#include "graph/PhGraphNode.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Combines two numeric inputs (a, b) into one output via the selected op. Of
// channels, vectors and the like, each number of the one with its of the other;
// what b has none for stays as it is.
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
    Max,
    // Of the bits of whole numbers (math/PhBits.hpp).
    BitAnd,
    BitOr,
    BitXor,
    BitShift // up by b places, and down when b is below zero
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMathNode();
  ~PhMathNode() override;

  Operation operation() const;
  void setOperation(Operation operation);

  PhChannelMatch match() const;
  void setMatch(PhChannelMatch match);

  void process() override;
};
