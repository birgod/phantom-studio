#include "graph/nodes/variables/PhSetVariableNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhVariablesResource.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <stdexcept>

struct PhSetVariableNode::Impl {
  using Clock = std::chrono::steady_clock;

  PhRef<PhVariablesResource> variables;
  std::string variable;
  double duration = 0.0;
  PhTweenEasing easing = PhTweenEasing::SmoothStep;

  PhGraphTriggerState trigger;
  std::string error;
  // When it will have got there.
  std::optional<Clock::time_point> end;
};

PhSetVariableNode::PhSetVariableNode() : _impl(std::make_unique<Impl>()) {
  setName("Set Variable");
  // Every frame, for the reason Insert Row is: a trigger is taken with its own
  // frame's values, even while a fade is waited for.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("trigger");
  addInput("value", "any");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhSetVariableNode::~PhSetVariableNode() = default;

PhRef<PhVariablesResource> PhSetVariableNode::variables() const {
  return _impl->variables.shared();
}
void PhSetVariableNode::setVariables(PhRef<PhVariablesResource> variables) {
  if (_impl->variables.shared() == variables.shared())
    return;
  _impl->variables = variables.shared();
  follow();
  notifyPropertyChanged("variables");
}

const std::string &PhSetVariableNode::variable() const {
  return _impl->variable;
}
void PhSetVariableNode::setVariable(const std::string &name) {
  if (_impl->variable == name)
    return;
  _impl->variable = name;
  follow();
  notifyPropertyChanged("variable");
}

std::string PhSetVariableNode::variableOptions() const {
  const auto variables = _impl->variables.shared();
  return variables ? variables->variableOptions() : std::string();
}

double PhSetVariableNode::duration() const { return _impl->duration; }
void PhSetVariableNode::setDuration(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->duration == seconds)
    return;
  _impl->duration = seconds;
  notifyPropertyChanged("duration");
}

PhTweenEasing PhSetVariableNode::easing() const { return _impl->easing; }
void PhSetVariableNode::setEasing(PhTweenEasing easing) {
  if (_impl->easing == easing)
    return;
  _impl->easing = easing;
  notifyPropertyChanged("easing");
}

// The pin has the variable's type, once that is known.
void PhSetVariableNode::follow() {
  const auto variables = _impl->variables.shared();
  const std::string type =
      variables ? variables->typeOf(_impl->variable) : std::string();
  if (!type.empty())
    findInput("value")->setDataType(type);
}

void PhSetVariableNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->error.clear();
  _impl->end.reset();
  follow();
}

void PhSetVariableNode::onStop() {
  _impl->end.reset();
  PhGraphNode::onStop();
}

bool PhSetVariableNode::needsGraphTick() const {
  return _impl->end.has_value();
}

std::string PhSetVariableNode::failureMessage() const { return _impl->error; }

void PhSetVariableNode::process() {
  bool failed = false;
  if (_impl->trigger.detect(findInput("trigger")->value())) {
    _impl->error.clear();
    try {
      const auto variables = _impl->variables.shared();
      if (!variables)
        throw std::invalid_argument("no variables: choose a Variables asset");
      if (_impl->variable.empty())
        throw std::invalid_argument("no variable: choose one");
      const PhVariant &value = findInput("value")->value();
      if (!value.isValid())
        throw std::invalid_argument("no value to set " + _impl->variable +
                                    " to");
      variables->fadeTo(_impl->variable, value, _impl->duration, _impl->easing);
      _impl->end =
          Impl::Clock::now() +
          std::chrono::duration_cast<Impl::Clock::duration>(
              std::chrono::duration<double>(variables->isFading(_impl->variable)
                                                ? _impl->duration
                                                : 0.0));
    } catch (const std::invalid_argument &e) {
      _impl->error = e.what();
      failed = true;
    }
  }
  findOutput("error")->setValue(PhVariant(_impl->error));
  if (failed)
    trigger("failed");
  if (_impl->end && Impl::Clock::now() >= *_impl->end) {
    _impl->end.reset();
    trigger("done");
  }
}

PH_REGISTRATION {
  PhType<PhSetVariableNode>("SetVariableNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Variables")
      .typeMeta(PhMeta::Description,
                "Sets a variable of a Variables asset when triggered, for "
                "every scene, at once or over a time.")
      .property("variables", &PhSetVariableNode::variables,
                &PhSetVariableNode::setVariables)
      .meta(PhMeta::Description, "The Variables asset it is in.")
      .property("variable", &PhSetVariableNode::variable,
                &PhSetVariableNode::setVariable)
      .meta(PhMeta::OptionsMethod, "variableOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .method("variableOptions", &PhSetVariableNode::variableOptions)
      .meta(PhMeta::ReadOnly)
      .property("duration", &PhSetVariableNode::duration,
                &PhSetVariableNode::setDuration)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it takes to get there. What has nothing in between, a "
            "text or a truth value, is there at once.")
      .property("easing", &PhSetVariableNode::easing,
                &PhSetVariableNode::setEasing);
}
