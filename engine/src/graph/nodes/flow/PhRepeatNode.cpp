#include "graph/nodes/flow/PhRepeatNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

struct PhRepeatNode::Impl {
  double interval = 0.1;

  // How many were given of those asked for.
  double given = 0.0;
  double count = 0.0;
  bool going = false;
  double waited = 0.0;
  uint64_t seenIn = 0;
  uint64_t seenStop = 0;
};

PhRepeatNode::PhRepeatNode() : _impl(std::make_unique<Impl>()) {
  setName("Repeat");
  // Every frame, so that a pulse is taken while it is still at the last one.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("in");
  addExecInput("stop");
  addInput("count", "number")->setValue(4.0);
  addOutput("index", "number");
  addExecOutput("each");
  addExecOutput("done");
}

PhRepeatNode::~PhRepeatNode() = default;

double PhRepeatNode::interval() const { return _impl->interval; }
void PhRepeatNode::setInterval(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->interval == seconds)
    return;
  _impl->interval = seconds;
  notifyPropertyChanged("interval");
}

bool PhRepeatNode::needsGraphTick() const { return _impl->going; }

void PhRepeatNode::process() {
  const uint64_t stop = findInput("stop")->revision();
  const uint64_t in = findInput("in")->revision();
  if (std::exchange(_impl->seenStop, stop) != stop)
    _impl->going = false;
  if (std::exchange(_impl->seenIn, in) != in) {
    const double count = findInput("count")->value().toReal();
    _impl->count = count > 0.0 ? std::floor(count) : 0.0;
    _impl->given = 0.0;
    _impl->going = true;
    _impl->waited = _impl->interval;
  }
  if (!_impl->going)
    return;
  if (_impl->given < _impl->count) {
    if (_impl->waited < _impl->interval)
      return;
    // What it is late by is taken off the next wait, but no more than one:
    // after a long frame they do not all come at once.
    _impl->waited =
        _impl->given > 0.0
            ? std::min(_impl->waited - _impl->interval, _impl->interval)
            : 0.0;
    findOutput("index")->setValue(_impl->given);
    _impl->given += 1.0;
    trigger("each");
  }
  if (_impl->given >= _impl->count) {
    _impl->going = false;
    trigger("done");
  }
}

void PhRepeatNode::onStart() {
  PhGraphNode::onStart();
  _impl->going = false;
  _impl->seenIn = findInput("in")->revision();
  _impl->seenStop = findInput("stop")->revision();
}

void PhRepeatNode::onStop() {
  _impl->going = false;
  PhGraphNode::onStop();
}

void PhRepeatNode::onUpdate(double deltaTime) {
  if (_impl->going)
    _impl->waited += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhRepeatNode>("RepeatNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Flow")
      .typeMeta(PhMeta::Description,
                "count pulses for one, the first at once, with the index of "
                "each. At most one a frame: to go through a list at once, use "
                "a For Each. A pulse meanwhile starts over.")
      .property("interval", &PhRepeatNode::interval, &PhRepeatNode::setInterval)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "From one pulse to the next. 0 is one every frame.");
}
