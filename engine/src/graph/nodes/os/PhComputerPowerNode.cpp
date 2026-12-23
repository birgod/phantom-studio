#include "graph/nodes/os/PhComputerPowerNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <chrono>
#include <future>
#include <optional>

struct PhComputerPowerNode::Impl {
  PhPowerAction action = PhPowerAction::ShutDown;
  double delay = 10.0;
  bool force = false;

  PhGraphTriggerState trigger;
  PhGraphTriggerState cancel;
  // Seconds left; empty while nothing is counted down.
  std::optional<double> remaining;
  // The system being asked, on a thread of its own: it takes its time, and
  // for sleep it answers after the computer woke.
  std::future<std::string> asked;
  std::string error;
};

PhComputerPowerNode::PhComputerPowerNode() : _impl(std::make_unique<Impl>()) {
  setName("Computer Power");
  // Every frame: `cancel` is taken while it counts down.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("trigger");
  addExecInput("cancel");
  addOutput("pending", "bool");
  addOutput("remaining", "number");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhComputerPowerNode::~PhComputerPowerNode() = default;

PhPowerAction PhComputerPowerNode::action() const { return _impl->action; }
void PhComputerPowerNode::setAction(PhPowerAction action) {
  if (_impl->action == action)
    return;
  _impl->action = action;
  notifyPropertyChanged("action");
}

double PhComputerPowerNode::delay() const { return _impl->delay; }
void PhComputerPowerNode::setDelay(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->delay == seconds)
    return;
  _impl->delay = seconds;
  notifyPropertyChanged("delay");
}

bool PhComputerPowerNode::force() const { return _impl->force; }
void PhComputerPowerNode::setForce(bool force) {
  if (_impl->force == force)
    return;
  _impl->force = force;
  notifyPropertyChanged("force");
}

void PhComputerPowerNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->cancel.reset();
  _impl->remaining.reset();
  _impl->error.clear();
}

void PhComputerPowerNode::onStop() {
  _impl->remaining.reset();
  PhGraphNode::onStop();
}

void PhComputerPowerNode::onUpdate(double deltaTime) {
  PhGraphNode::onUpdate(deltaTime);
  if (_impl->remaining)
    *_impl->remaining -= std::max(0.0, deltaTime);
}

bool PhComputerPowerNode::needsGraphTick() const {
  return _impl->remaining || _impl->asked.valid();
}

std::string PhComputerPowerNode::failureMessage() const { return _impl->error; }

void PhComputerPowerNode::process() {
  const bool triggered = _impl->trigger.detect(findInput("trigger")->value());
  const bool cancelled = _impl->cancel.detect(findInput("cancel")->value());
  bool done = false;
  bool failed = false;

  if (_impl->asked.valid() && _impl->asked.wait_for(std::chrono::seconds(0)) ==
                                  std::future_status::ready) {
    _impl->error = _impl->asked.get();
    (_impl->error.empty() ? done : failed) = true;
  }

  // One at a time, and a second trigger does not put the first off.
  if (cancelled) {
    _impl->remaining.reset();
  } else if (triggered && !_impl->remaining && !_impl->asked.valid()) {
    _impl->error.clear();
    // Said now, not when the countdown is over.
    if (PhSystemPower::isAllowed()) {
      _impl->remaining = _impl->delay;
    } else {
      _impl->error = PhSystemPower::notAllowedMessage();
      failed = true;
    }
  }

  if (_impl->remaining && *_impl->remaining <= 0.0) {
    _impl->remaining.reset();
    _impl->asked = std::async(std::launch::async,
                              [action = _impl->action, force = _impl->force] {
                                return PhSystemPower::perform(action, force);
                              });
  }

  findOutput("pending")->setValue(PhVariant(_impl->remaining.has_value()));
  findOutput("remaining")->setValue(PhVariant(_impl->remaining.value_or(0.0)));
  findOutput("error")->setValue(PhVariant(_impl->error));
  if (done)
    trigger("done");
  if (failed)
    trigger("failed");
}

PH_REGISTRATION {
  PhType<PhComputerPowerNode>("ComputerPowerNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "OS")
      .typeMeta(PhMeta::Description,
                "Shuts down, restarts or puts to sleep this computer when "
                "triggered, after a delay in which `cancel` keeps it on. Needs "
                "Allow Power Actions in this computer's settings.")
      .beginEnum<PhPowerAction>("PowerAction")
      .value("ShutDown", PhPowerAction::ShutDown)
      .value("Restart", PhPowerAction::Restart)
      .value("Sleep", PhPowerAction::Sleep)
      .endEnum()
      .property("action", &PhComputerPowerNode::action,
                &PhComputerPowerNode::setAction)
      .property("delay", &PhComputerPowerNode::delay,
                &PhComputerPowerNode::setDelay)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "From the trigger to asking the system. `cancel`, or stopping the "
            "scene, keeps the computer on until then.")
      .property("force", &PhComputerPowerNode::force,
                &PhComputerPowerNode::setForce)
      .meta(PhMeta::Description,
            "End the programs that would keep the computer on, unsaved work "
            "and all, and log off whoever else is on it. Without it one such "
            "program is enough for it to stay on. Not on macOS.");
}
