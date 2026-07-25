#include "PhCompareNode.hpp"
#include "PhGraphPort.hpp"
#include "PhMath.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cmath>

struct PhCompareNode::Impl {
  Operation operation = Operation::Greater;
  double epsilon = 0.000001;
};

PhCompareNode::PhCompareNode() : _impl(std::make_unique<Impl>()) {
  setName("Compare");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("a", "number");
  addInput("b", "number");
  addOutput("out", "bool");
}

PhCompareNode::~PhCompareNode() = default;

PhCompareNode::Operation PhCompareNode::operation() const {
  return _impl->operation;
}
void PhCompareNode::setOperation(Operation operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

double PhCompareNode::epsilon() const { return _impl->epsilon; }
void PhCompareNode::setEpsilon(double epsilon) {
  epsilon = std::max(0.0, epsilon);
  if (fuzzyEqual(_impl->epsilon, epsilon))
    return;
  _impl->epsilon = epsilon;
  notifyPropertyChanged("epsilon");
}

void PhCompareNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const double a = ins.size() > 0 ? ins[0]->value().toReal() : 0.0;
  const double b = ins.size() > 1 ? ins[1]->value().toReal() : 0.0;
  bool r = false;
  switch (_impl->operation) {
  case Operation::Greater:
    r = a > b;
    break;
  case Operation::Less:
    r = a < b;
    break;
  case Operation::GreaterEqual:
    r = a >= b;
    break;
  case Operation::LessEqual:
    r = a <= b;
    break;
  case Operation::Equal:
    r = a == b;
    break;
  case Operation::NotEqual:
    r = a != b;
    break;
  case Operation::ApproximatelyEqual:
    r = std::abs(a - b) <= _impl->epsilon;
    break;
  case Operation::ApproximatelyNotEqual:
    r = std::abs(a - b) > _impl->epsilon;
    break;
  }
  if (!outs.empty())
    outs.front()->setValue(r);
}

PH_REGISTRATION {
  PhType<PhCompareNode>("PhCompareNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .begin_enum<PhCompareNode::Operation>("CompareOperation")
      .value("Greater", PhCompareNode::Operation::Greater)
      .value("Less", PhCompareNode::Operation::Less)
      .value("GreaterEqual", PhCompareNode::Operation::GreaterEqual)
      .value("LessEqual", PhCompareNode::Operation::LessEqual)
      .value("Equal", PhCompareNode::Operation::Equal)
      .value("NotEqual", PhCompareNode::Operation::NotEqual)
      .value("ApproximatelyEqual", PhCompareNode::Operation::ApproximatelyEqual)
      .value("ApproximatelyNotEqual",
             PhCompareNode::Operation::ApproximatelyNotEqual)
      .end_enum()
      .property(
          "operation",
          [](const PhCompareNode &n) {
            return static_cast<int>(n.operation());
          },
          [](PhCompareNode &n, int v) {
            n.setOperation(static_cast<PhCompareNode::Operation>(v));
          })
      .property_meta(PhMeta::Enum, "CompareOperation")
      .property(
          "epsilon", [](const PhCompareNode &n) { return n.epsilon(); },
          [](PhCompareNode &n, double v) { n.setEpsilon(v); });
}
