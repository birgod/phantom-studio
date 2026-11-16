#include "scene/graph/nodes/math/PhClampNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

struct PhClampNode::Impl {
  double minValue = 0.0;
  double maxValue = 1.0;
};

PhClampNode::PhClampNode() : _impl(std::make_unique<Impl>()) {
  setName("Clamp");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("x", "number");
  addOutput("out", "number");
}

PhClampNode::~PhClampNode() = default;

double PhClampNode::minValue() const { return _impl->minValue; }
void PhClampNode::setMinValue(double v) {
  _impl->minValue = v;
  notifyPropertyChanged("min");
}
double PhClampNode::maxValue() const { return _impl->maxValue; }
void PhClampNode::setMaxValue(double v) {
  _impl->maxValue = v;
  notifyPropertyChanged("max");
}

void PhClampNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const double x = ins.empty() ? 0.0 : ins.front()->value().toReal();
  const double lo = std::min(_impl->minValue, _impl->maxValue);
  const double hi = std::max(_impl->minValue, _impl->maxValue);
  if (!outs.empty())
    outs.front()->setValue(std::clamp(x, lo, hi));
}

PH_REGISTRATION {
  PhType<PhClampNode>("ClampNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .property(
          "min", [](const PhClampNode &n) { return n.minValue(); },
          [](PhClampNode &n, double v) { n.setMinValue(v); })
      .property(
          "max", [](const PhClampNode &n) { return n.maxValue(); },
          [](PhClampNode &n, double v) { n.setMaxValue(v); });
}
