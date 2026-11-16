#include "scene/graph/nodes/math/PhSineNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cmath>

struct PhSineNode::Impl {
  double amplitude = 1.0;
  double frequency = 1.0;
};

PhSineNode::PhSineNode() : _impl(std::make_unique<Impl>()) {
  setName("Sine");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("x", "number");
  addOutput("out", "number");
}

PhSineNode::~PhSineNode() = default;

double PhSineNode::amplitude() const { return _impl->amplitude; }
void PhSineNode::setAmplitude(double amplitude) {
  _impl->amplitude = amplitude;
  notifyPropertyChanged("amplitude");
}
double PhSineNode::frequency() const { return _impl->frequency; }
void PhSineNode::setFrequency(double frequency) {
  _impl->frequency = frequency;
  notifyPropertyChanged("frequency");
}

void PhSineNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const double x = ins.empty() ? 0.0 : ins.front()->value().toReal();
  if (!outs.empty())
    outs.front()->setValue(_impl->amplitude * std::sin(_impl->frequency * x));
}

PH_REGISTRATION {
  PhType<PhSineNode>("SineNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .property(
          "amplitude", [](const PhSineNode &n) { return n.amplitude(); },
          [](PhSineNode &n, double v) { n.setAmplitude(v); })
      .property(
          "frequency", [](const PhSineNode &n) { return n.frequency(); },
          [](PhSineNode &n, double v) { n.setFrequency(v); });
}
