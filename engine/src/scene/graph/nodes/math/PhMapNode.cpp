#include "scene/graph/nodes/math/PhMapNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhMapNode::Impl {
  double inMin = 0.0;
  double inMax = 1.0;
  double outMin = 0.0;
  double outMax = 1.0;
};

PhMapNode::PhMapNode() : _impl(std::make_unique<Impl>()) {
  setName("Map");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("x", "number");
  addOutput("out", "number");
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
  auto ins = getInputs();
  auto outs = getOutputs();
  if (ins.empty() || outs.empty())
    return;
  const double x = ins.front()->value().toReal();
  const double span = _impl->inMax - _impl->inMin;
  const double t = span != 0.0 ? (x - _impl->inMin) / span : 0.0;
  outs.front()->setValue(_impl->outMin + t * (_impl->outMax - _impl->outMin));
}

PH_REGISTRATION {
  PhType<PhMapNode>("MapNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .property(
          "inMin", [](const PhMapNode &n) { return n.inMin(); },
          [](PhMapNode &n, double v) { n.setInMin(v); })
      .property(
          "inMax", [](const PhMapNode &n) { return n.inMax(); },
          [](PhMapNode &n, double v) { n.setInMax(v); })
      .property(
          "outMin", [](const PhMapNode &n) { return n.outMin(); },
          [](PhMapNode &n, double v) { n.setOutMin(v); })
      .property(
          "outMax", [](const PhMapNode &n) { return n.outMax(); },
          [](PhMapNode &n, double v) { n.setOutMax(v); });
}
