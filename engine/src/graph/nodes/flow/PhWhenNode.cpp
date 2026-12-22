#include "graph/nodes/flow/PhWhenNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <utility>

struct PhWhenNode::Impl {
  double holdTime = 0.0;
  double releaseTime = 0.0;
  bool toggle = false;
  bool fireAtStart = false;

  bool first = true;  // nothing was read since the start
  bool holds = false; // the condition, steadied
  bool active = false;
  // The condition is no longer what `holds` says, since `waited` seconds.
  bool turning = false;
  double waited = 0.0;

  // How long it has to stay turned to count.
  double timeToTurn() const { return holds ? releaseTime : holdTime; }

  double progress() const {
    const double time = timeToTurn();
    const double turned =
        turning && time > 0.0 ? std::min(waited / time, 1.0) : 0.0;
    return holds ? 1.0 - turned : turned;
  }
};

PhWhenNode::PhWhenNode() : _impl(std::make_unique<Impl>()) {
  setName("When");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("condition", "bool");
  addOutput("active", "bool");
  addOutput("progress", "number");
  addExecOutput("started");
  addExecOutput("ended");
}

PhWhenNode::~PhWhenNode() = default;

double PhWhenNode::holdTime() const { return _impl->holdTime; }
void PhWhenNode::setHoldTime(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->holdTime == seconds)
    return;
  _impl->holdTime = seconds;
  notifyPropertyChanged("holdTime");
}

double PhWhenNode::releaseTime() const { return _impl->releaseTime; }
void PhWhenNode::setReleaseTime(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->releaseTime == seconds)
    return;
  _impl->releaseTime = seconds;
  notifyPropertyChanged("releaseTime");
}

bool PhWhenNode::toggle() const { return _impl->toggle; }
void PhWhenNode::setToggle(bool toggle) {
  if (_impl->toggle == toggle)
    return;
  _impl->toggle = toggle;
  notifyPropertyChanged("toggle");
}

bool PhWhenNode::fireAtStart() const { return _impl->fireAtStart; }
void PhWhenNode::setFireAtStart(bool fire) {
  if (_impl->fireAtStart == fire)
    return;
  _impl->fireAtStart = fire;
  notifyPropertyChanged("fireAtStart");
}

bool PhWhenNode::needsGraphTick() const { return _impl->turning; }

void PhWhenNode::process() {
  Impl &s = *_impl;
  const PhVariant &condition = findInput("condition")->value();
  const bool holds = condition.isBool()
                         ? condition.toBool()
                         : condition.isNumeric() && condition.toReal() != 0.0;
  const bool wasActive = s.active;

  if (std::exchange(s.first, false) && !s.fireAtStart) {
    s.holds = holds;
    s.active = holds && !s.toggle;
  } else {
    if (holds == s.holds) {
      s.turning = false;
    } else if (!s.turning) {
      s.turning = true;
      s.waited = 0.0;
    }
    if (s.turning && s.waited >= s.timeToTurn()) {
      s.turning = false;
      s.holds = holds;
      if (s.toggle && holds)
        s.active = !s.active;
    }
    // Here rather than above, so that it is right again once `toggle` is off.
    if (!s.toggle)
      s.active = s.holds;
    if (s.active != wasActive)
      trigger(s.active ? "started" : "ended");
  }

  findOutput("active")->setValue(s.active);
  findOutput("progress")->setValue(s.progress());
}

void PhWhenNode::onStart() {
  _impl->first = true;
  _impl->holds = false;
  _impl->active = false;
  _impl->turning = false;
  _impl->waited = 0.0;
}

void PhWhenNode::onUpdate(double deltaTime) {
  if (_impl->turning)
    _impl->waited += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhWhenNode>("WhenNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Flow")
      .typeMeta(PhMeta::Label, "When")
      .typeMeta(PhMeta::Description,
                "Fires as its condition starts to hold, and as it ends: the "
                "door opens, the fader is past the middle.")
      .property("holdTime", &PhWhenNode::holdTime, &PhWhenNode::setHoldTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long the condition has to hold without a break before it "
            "counts.")
      .property("releaseTime", &PhWhenNode::releaseTime,
                &PhWhenNode::setReleaseTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it has to be over without a break before it counts as "
            "ended.")
      .property("toggle", &PhWhenNode::toggle, &PhWhenNode::setToggle)
      .meta(PhMeta::Description,
            "Each time the condition starts to hold turns `active` over: on, "
            "and the next time off.")
      .property("fireAtStart", &PhWhenNode::fireAtStart,
                &PhWhenNode::setFireAtStart)
      .meta(PhMeta::Description,
            "Fire too for a condition that holds already as the graph "
            "starts.");
}
