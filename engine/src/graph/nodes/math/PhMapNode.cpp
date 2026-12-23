#include "graph/nodes/math/PhMapNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"

#include <array>

struct PhMapNode::Impl {
  double inMin = 0.0;
  double inMax = 1.0;
  double outMin = 0.0;
  double outMax = 1.0;
};

PhMapNode::PhMapNode() : _impl(std::make_unique<Impl>()) {
  setName("Map");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("x", "channels");
  addOutput("out", "channels");
}

PhMapNode::~PhMapNode() = default;

double PhMapNode::inMin() const { return _impl->inMin; }
void PhMapNode::setInMin(double v) {
  _impl->inMin = v;
  notifyPropertyChanged("inMin");
}
double PhMapNode::inMax() const { return _impl->inMax; }
void PhMapNode::setInMax(double v) {
  _impl->inMax = v;
  notifyPropertyChanged("inMax");
}
double PhMapNode::outMin() const { return _impl->outMin; }
void PhMapNode::setOutMin(double v) {
  _impl->outMin = v;
  notifyPropertyChanged("outMin");
}
double PhMapNode::outMax() const { return _impl->outMax; }
void PhMapNode::setOutMax(double v) {
  _impl->outMax = v;
  notifyPropertyChanged("outMax");
}

void PhMapNode::process() {
  const double span = _impl->inMax - _impl->inMin;
  findOutput("out")->setValue(phForEachNumber<1>(
      {&findInput("x")->value()}, PhChannelMatch::Position,
      [&](const std::array<double, 1> &x) {
        const double t = span != 0.0 ? (x[0] - _impl->inMin) / span : 0.0;
        return _impl->outMin + t * (_impl->outMax - _impl->outMin);
      }));
}

PH_REGISTRATION {
  PhType<PhMapNode>("MapNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "Takes a number, or every channel of a set, a vector or a "
                "colour, from one range to another.")
      .property("inMin", &PhMapNode::inMin, &PhMapNode::setInMin)
      .property("inMax", &PhMapNode::inMax, &PhMapNode::setInMax)
      .property("outMin", &PhMapNode::outMin, &PhMapNode::setOutMin)
      .property("outMax", &PhMapNode::outMax, &PhMapNode::setOutMax);
}
