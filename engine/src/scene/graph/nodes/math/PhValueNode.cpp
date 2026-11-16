#include "scene/graph/nodes/math/PhValueNode.hpp"

#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhValueNode::Impl {
  double value = 0.0;
};

PhValueNode::PhValueNode() : _impl(std::make_unique<Impl>()) {
  setName("Value");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addOutput("out", "number");
}

PhValueNode::~PhValueNode() = default;

double PhValueNode::value() const { return _impl->value; }
void PhValueNode::setValue(double value) {
  if (fuzzyEqual(_impl->value, value))
    return;
  _impl->value = value;
  notifyPropertyChanged("value");
}

void PhValueNode::process() {
  auto outs = getOutputs();
  if (!outs.empty())
    outs.front()->setValue(_impl->value);
}

PH_REGISTRATION {
  PhType<PhValueNode>("ValueNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .property(
          "value", [](const PhValueNode &n) { return n.value(); },
          [](PhValueNode &n, double v) { n.setValue(v); });
}
