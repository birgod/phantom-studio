#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>

// Logic node: out (bool) = a <op> b.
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
