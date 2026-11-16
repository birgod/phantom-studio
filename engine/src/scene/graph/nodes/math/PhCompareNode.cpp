#include "scene/graph/nodes/math/PhCompareNode.hpp"

#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

struct PhCompareNode::Impl {
  Operation operation = Operation::Greater;
  double epsilon = 0.000001;
};

PhCompareNode::PhCompareNode() : _impl(std::make_unique<Impl>()) {
  setName("Compare");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("a", "any");
  addInput("b", "any");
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

namespace {

template <typename T>
bool ordered(PhCompareNode::Operation op, const T &a, const T &b) {
  using Op = PhCompareNode::Operation;
  switch (op) {
  case Op::Greater:
    return a > b;
  case Op::Less:
    return a < b;
  case Op::GreaterEqual:
    return a >= b;
  case Op::LessEqual:
    return a <= b;
  case Op::Equal:
  case Op::ApproximatelyEqual:
    return a == b;
  case Op::NotEqual:
  case Op::ApproximatelyNotEqual:
    return a != b;
  }
  return false;
}

// A side as text. A number is written the shortest way that reads back the
// same -- 1, not 1.000000 -- so text that holds a number equals that number.
// An unconnected side is the empty text, as it is the number zero.
std::string textOf(const PhVariant &v) {
  if (!v.isValid())
    return {};
  if (v.isString())
    return v.toString();
  if (v.isBool())
    return v.toBool() ? "true" : "false";
  if (v.isInteger())
    return std::format("{}", v.toInteger());
  if (v.isNumeric())
    return std::format("{}", v.toReal());
  return v.toString();
}

} // namespace

void PhCompareNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const PhVariant a = ins.size() > 0 ? ins[0]->value() : PhVariant();
  const PhVariant b = ins.size() > 1 ? ins[1]->value() : PhVariant();

  bool r = false;
  if (a.isString() || b.isString()) {
    r = ordered(_impl->operation, textOf(a), textOf(b));
  } else {
    const double x = a.isValid() ? a.toReal() : 0.0;
    const double y = b.isValid() ? b.toReal() : 0.0;
    switch (_impl->operation) {
    case Operation::ApproximatelyEqual:
      r = std::abs(x - y) <= _impl->epsilon;
      break;
    case Operation::ApproximatelyNotEqual:
      r = std::abs(x - y) > _impl->epsilon;
      break;
    default:
      r = ordered(_impl->operation, x, y);
      break;
    }
  }
  if (!outs.empty())
    outs.front()->setValue(r);
}

PH_REGISTRATION {
  PhType<PhCompareNode>("CompareNode")
      .module("SceneGraph")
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
      .meta(PhMeta::Enum, "CompareOperation")
      .property(
          "epsilon", [](const PhCompareNode &n) { return n.epsilon(); },
          [](PhCompareNode &n, double v) { n.setEpsilon(v); });
}
