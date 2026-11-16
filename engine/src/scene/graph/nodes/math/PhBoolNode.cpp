#include "scene/graph/nodes/math/PhBoolNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

namespace {
bool truthy(const PhVariant &value) {
  if (value.isBool())
    return value.toBool();
  if (value.isNumeric())
    return value.toReal() != 0.0;
  return false;
}
} // namespace

struct PhBoolNode::Impl {
  Operation operation = Operation::And;
};

PhBoolNode::PhBoolNode() : _impl(std::make_unique<Impl>()) {
  setName("Bool");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("a", "bool");
  addInput("b", "bool");
  addOutput("out", "bool");
}

PhBoolNode::~PhBoolNode() = default;

PhBoolNode::Operation PhBoolNode::operation() const { return _impl->operation; }

void PhBoolNode::setOperation(Operation operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

void PhBoolNode::process() {
  auto inputs = getInputs();
  auto outputs = getOutputs();
  if (inputs.size() < 2 || outputs.empty())
    return;

  const bool a = truthy(inputs[0]->value());
  const bool b = truthy(inputs[1]->value());
  bool result = false;
  switch (_impl->operation) {
  case Operation::And:
    result = a && b;
    break;
  case Operation::Or:
    result = a || b;
    break;
  case Operation::Xor:
    result = a != b;
    break;
  case Operation::Not:
    result = !a;
    break;
  }
  outputs.front()->setValue(result);
}

PH_REGISTRATION {
  PhType<PhBoolNode>("BoolNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .begin_enum<PhBoolNode::Operation>("BoolOperation")
      .value("And", PhBoolNode::Operation::And)
      .value("Or", PhBoolNode::Operation::Or)
      .value("Xor", PhBoolNode::Operation::Xor)
      .value("Not", PhBoolNode::Operation::Not)
      .end_enum()
      .property(
          "operation",
          [](const PhBoolNode &n) { return static_cast<int>(n.operation()); },
          [](PhBoolNode &n, int v) {
            n.setOperation(static_cast<PhBoolNode::Operation>(v));
          })
      .meta(PhMeta::Enum, "BoolOperation");
}
