#include "graph/nodes/flow/PhChangedNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhListValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <utility>

struct PhChangedNode::Impl {
  double threshold = 0.0;
  bool first = true; // nothing was read since the start
  PhVariant last;
};

PhChangedNode::PhChangedNode() : _impl(std::make_unique<Impl>()) {
  setName("Changed");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("value", "any");
  addOutput("value", "any");
  addOutput("previous", "any");
  addExecOutput("changed");
}

PhChangedNode::~PhChangedNode() = default;

double PhChangedNode::threshold() const { return _impl->threshold; }
void PhChangedNode::setThreshold(double threshold) {
  threshold = std::max(0.0, threshold);
  if (_impl->threshold == threshold)
    return;
  _impl->threshold = threshold;
  notifyPropertyChanged("threshold");
}

void PhChangedNode::process() {
  const PhVariant &value = findInput("value")->value();
  const bool first = std::exchange(_impl->first, false);
  if (!first && phSameValue(value, _impl->last, _impl->threshold))
    return;
  const PhVariant previous = std::exchange(_impl->last, value);
  findOutput("value")->setValue(value);
  findOutput("previous")->setValue(previous);
  if (!first)
    trigger("changed");
}

void PhChangedNode::onStart() {
  _impl->first = true;
  _impl->last = PhVariant();
}

PH_REGISTRATION {
  PhType<PhChangedNode>("ChangedNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Flow")
      .typeMeta(PhMeta::Description,
                "Fires each time its value is another one, with the new one "
                "and the one before.")
      .property("threshold", &PhChangedNode::threshold,
                &PhChangedNode::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far a number, or one of a vector's or a colour's, has to move "
            "from the last one that counted. 0: any change counts.");
}
