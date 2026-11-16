#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PH_API PhBoolNode : public PhGraphNode {
public:
  enum class Operation { And, Or, Xor, Not };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhBoolNode();
  ~PhBoolNode() override;

  Operation operation() const;
  void setOperation(Operation operation);

  void process() override;
};
