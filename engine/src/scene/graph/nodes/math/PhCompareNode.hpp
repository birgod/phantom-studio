#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Logic node: out (bool) = a <op> b.
//
// Numbers compare as numbers. When either side is text, both compare as text --
// a number as its shortest form, so "1" equals 1: equal means the same
// characters, and the ordering is by character code. The approximate
// operations have no tolerance to apply to text and are exact.
class PH_API PhCompareNode : public PhGraphNode {
public:
  enum class Operation {
    Greater,
    Less,
    GreaterEqual,
    LessEqual,
    Equal,
    NotEqual,
    ApproximatelyEqual,
    ApproximatelyNotEqual
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCompareNode();
  ~PhCompareNode() override;

  Operation operation() const;
  void setOperation(Operation operation);

  double epsilon() const;
  void setEpsilon(double epsilon);

  void process() override;
};
