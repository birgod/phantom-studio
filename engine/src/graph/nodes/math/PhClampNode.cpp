#include "graph/nodes/math/PhClampNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>

struct PhClampNode::Impl {
  double minValue = 0.0;
  double maxValue = 1.0;
};

PhClampNode::PhClampNode() : _impl(std::make_unique<Impl>()) {
  setName("Clamp");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("x", "channels");
  addOutput("out", "channels");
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
  const double lo = std::min(_impl->minValue, _impl->maxValue);
  const double hi = std::max(_impl->minValue, _impl->maxValue);
  findOutput("out")->setValue(
      phForEachNumber<1>({&findInput("x")->value()}, PhChannelMatch::Position,
                         [&](const std::array<double, 1> &x) {
                           return std::clamp(x[0], lo, hi);
                         }));
}

PH_REGISTRATION {
  PhType<PhClampNode>("ClampNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "Keeps a number, or every channel of a set, a vector or a "
                "colour, between two others.")
      .property("min", &PhClampNode::minValue, &PhClampNode::setMinValue)
      .property("max", &PhClampNode::maxValue, &PhClampNode::setMaxValue);
}
