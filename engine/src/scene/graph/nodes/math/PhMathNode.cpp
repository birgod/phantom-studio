#include "scene/graph/nodes/math/PhMathNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>

struct PhMathNode::Impl {
  Operation operation = Operation::Add;
};

PhMathNode::PhMathNode() : _impl(std::make_unique<Impl>()) {
  setName("Math");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("a", "number");
  addInput("b", "number");
  addOutput("out", "number");
}

PhMathNode::~PhMathNode() = default;

PhMathNode::Operation PhMathNode::operation() const { return _impl->operation; }
void PhMathNode::setOperation(Operation operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

void PhMathNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const double a = ins.size() > 0 ? ins[0]->value().toReal() : 0.0;
  const double b = ins.size() > 1 ? ins[1]->value().toReal() : 0.0;
  double r = 0.0;
  switch (_impl->operation) {
  case Operation::Add:
    r = a + b;
    break;
  case Operation::Subtract:
    r = a - b;
    break;
  case Operation::Multiply:
    r = a * b;
    break;
  case Operation::Divide:
    r = b != 0.0 ? a / b : 0.0;
    break;
  case Operation::Modulo:
    r = b != 0.0 ? std::fmod(a, b) : 0.0;
    break;
  case Operation::Power:
    r = std::pow(a, b);
    break;
  case Operation::Min:
    r = std::min(a, b);
    break;
  case Operation::Max:
    r = std::max(a, b);
    break;
  }
  if (!outs.empty())
    outs.front()->setValue(r);
}

PH_REGISTRATION {
  PhType<PhMathNode>("MathNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .begin_enum<PhMathNode::Operation>("MathOperation")
      .value("Add", PhMathNode::Operation::Add)
      .value("Subtract", PhMathNode::Operation::Subtract)
      .value("Multiply", PhMathNode::Operation::Multiply)
      .value("Divide", PhMathNode::Operation::Divide)
      .value("Modulo", PhMathNode::Operation::Modulo)
      .value("Power", PhMathNode::Operation::Power)
      .value("Min", PhMathNode::Operation::Min)
      .value("Max", PhMathNode::Operation::Max)
      .end_enum()
      .property(
          "operation",
          [](const PhMathNode &n) { return static_cast<int>(n.operation()); },
          [](PhMathNode &n, int v) {
            n.setOperation(static_cast<PhMathNode::Operation>(v));
          })
      .meta(PhMeta::Enum, "MathOperation");
}
