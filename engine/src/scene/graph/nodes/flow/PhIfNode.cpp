#include "scene/graph/nodes/flow/PhIfNode.hpp"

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

struct PhIfNode::Impl {
  uint64_t trueCount = 0;
  uint64_t falseCount = 0;
};

PhIfNode::PhIfNode() : _impl(std::make_unique<Impl>()) {
  setName("If");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addInput("condition", "bool");
  addExecOutput("true");
  addExecOutput("false");
}

PhIfNode::~PhIfNode() = default;

uint64_t PhIfNode::trueCount() const { return _impl->trueCount; }
uint64_t PhIfNode::falseCount() const { return _impl->falseCount; }

void PhIfNode::process() {
  auto inputs = getInputs();
  auto outputs = getOutputs();
  if (inputs.size() < 2 || outputs.size() < 2)
    return;

  if (truthy(inputs[1]->value())) {
    outputs[0]->setValue(++_impl->trueCount);
  } else {
    outputs[1]->setValue(++_impl->falseCount);
  }
}

void PhIfNode::onStart() {
  _impl->trueCount = 0;
  _impl->falseCount = 0;
}

PH_REGISTRATION {
  PhType<PhIfNode>("IfNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .readonly_property("trueCount", &PhIfNode::trueCount)
      .readonly_property("falseCount", &PhIfNode::falseCount);
}
