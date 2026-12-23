#include "graph/nodes/variables/PhGoToPresetNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhVariablesPresetResource.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <stdexcept>

struct PhGoToPresetNode::Impl {
  using Clock = std::chrono::steady_clock;

  PhRef<PhVariablesPresetResource> preset;
  double duration = 0.0;
  PhTweenEasing easing = PhTweenEasing::SmoothStep;

  PhGraphTriggerState trigger;
  std::string error;
  // When it will have got there.
  std::optional<Clock::time_point> end;
};

PhGoToPresetNode::PhGoToPresetNode() : _impl(std::make_unique<Impl>()) {
  setName("Go To Preset");
  // Every frame, as Set Variable is: a trigger is taken while an earlier one is
  // waited for.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("trigger");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhGoToPresetNode::~PhGoToPresetNode() = default;

PhRef<PhVariablesPresetResource> PhGoToPresetNode::preset() const {
  return _impl->preset.shared();
}
void PhGoToPresetNode::setPreset(PhRef<PhVariablesPresetResource> preset) {
  if (_impl->preset.shared() == preset.shared())
    return;
  _impl->preset = preset.shared();
  notifyPropertyChanged("preset");
}

double PhGoToPresetNode::duration() const { return _impl->duration; }
void PhGoToPresetNode::setDuration(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->duration == seconds)
    return;
  _impl->duration = seconds;
  notifyPropertyChanged("duration");
}

PhTweenEasing PhGoToPresetNode::easing() const { return _impl->easing; }
void PhGoToPresetNode::setEasing(PhTweenEasing easing) {
  if (_impl->easing == easing)
    return;
  _impl->easing = easing;
  notifyPropertyChanged("easing");
}

void PhGoToPresetNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->error.clear();
  _impl->end.reset();
}

void PhGoToPresetNode::onStop() {
  _impl->end.reset();
  PhGraphNode::onStop();
}

bool PhGoToPresetNode::needsGraphTick() const { return _impl->end.has_value(); }

std::string PhGoToPresetNode::failureMessage() const { return _impl->error; }

void PhGoToPresetNode::process() {
  bool failed = false;
  if (_impl->trigger.detect(findInput("trigger")->value())) {
    _impl->error.clear();
    try {
      const auto preset = _impl->preset.shared();
      if (!preset)
        throw std::invalid_argument("no preset: choose a Variables Preset");
      preset->goTo(_impl->duration, _impl->easing);
      _impl->end = Impl::Clock::now() +
                   std::chrono::duration_cast<Impl::Clock::duration>(
                       std::chrono::duration<double>(_impl->duration));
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
  PhType<PhGoToPresetNode>("GoToPresetNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Variables")
      .typeMeta(PhMeta::Description,
                "Sets the variables to what a Variables Preset has when "
                "triggered, for every scene, at once or over a time.")
      .property("preset", &PhGoToPresetNode::preset,
                &PhGoToPresetNode::setPreset)
      .meta(PhMeta::Description, "The Variables Preset to go to.")
      .property("duration", &PhGoToPresetNode::duration,
                &PhGoToPresetNode::setDuration)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long it takes to get there.")
      .property("easing", &PhGoToPresetNode::easing,
                &PhGoToPresetNode::setEasing);
}
