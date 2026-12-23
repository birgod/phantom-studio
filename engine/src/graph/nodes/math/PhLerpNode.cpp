#include "graph/nodes/math/PhLerpNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <array>

struct PhLerpNode::Impl {
  PhChannelMatch match = PhChannelMatch::Position;
};

PhLerpNode::PhLerpNode() : _impl(std::make_unique<Impl>()) {
  setName("Lerp");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("a", "channels");
  addInput("b", "channels");
  addInput("t", "channels");
  addOutput("out", "channels");
}

PhLerpNode::~PhLerpNode() = default;

PhChannelMatch PhLerpNode::match() const { return _impl->match; }
void PhLerpNode::setMatch(PhChannelMatch match) {
  if (_impl->match == match)
    return;
  _impl->match = match;
  notifyPropertyChanged("match");
}

void PhLerpNode::process() {
  findOutput("out")->setValue(phForEachNumber<3>(
      {&findInput("a")->value(), &findInput("b")->value(),
       &findInput("t")->value()},
      _impl->match, [](const std::array<double, 3> &numbers) {
        const auto [a, b, t] = numbers;
        return a + (b - a) * t;
      }));
}

PH_REGISTRATION {
  PhType<PhLerpNode>("LerpNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "Goes from a to b as t goes from 0 to 1. Works on numbers and "
                "on every channel of a set, a vector or a colour.")
      .property("match", &PhLerpNode::match, &PhLerpNode::setMatch)
      .meta(PhMeta::Description,
            "Which channel goes with which when more than one input has "
            "several: the first with the first, or those of the same name. A "
            "single number goes with all of them.");
}
