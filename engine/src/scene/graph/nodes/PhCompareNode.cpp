#include "PhCompareNode.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"

struct PhCompareNode::Impl {
  Operation operation = Operation::Greater;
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
  }
  if (!outs.empty())
    outs.front()->setValue(r);
}

PH_REGISTRATION {
  PhType<PhCompareNode>("PhCompareNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Math")
      .begin_enum<PhCompareNode::Operation>("CompareOperation")
      .value("Greater", PhCompareNode::Operation::Greater)
      .value("Less", PhCompareNode::Operation::Less)
      .value("GreaterEqual", PhCompareNode::Operation::GreaterEqual)
      .value("LessEqual", PhCompareNode::Operation::LessEqual)
      .value("Equal", PhCompareNode::Operation::Equal)
      .value("NotEqual", PhCompareNode::Operation::NotEqual)
      .end_enum()
      .property(
          "operation",
          [](const PhCompareNode &n) {
            return static_cast<int>(n.operation());
          },
          [](PhCompareNode &n, int v) {
            n.setOperation(static_cast<PhCompareNode::Operation>(v));
          })
      .property_meta("enum", "CompareOperation");
}
