#include "PhPjLinkNode.hpp"

#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphTriggerState.hpp>
#include <reflection/PhReflection.hpp>
#include "PhPjLinkResource.hpp"

#include <algorithm>
#include <map>
#include <optional>

struct PhPjLinkNode::Impl {
  PhRef<PhPjLinkResource> projector;
  std::string source;

  PhGraphTriggerState turnOn;
  PhGraphTriggerState turnOff;
  PhGraphTriggerState select;
  std::map<std::string, bool> sent; // by pin
  std::optional<bool> wasOn;

  void forget() {
    sent.clear();
    wasOn.reset();
  }
};

PhPjLinkNode::PhPjLinkNode() : _impl(std::make_unique<Impl>()) {
  setName("PJLink Projector");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("turnOn");
  addExecInput("turnOff");
  addExecInput("select");
  addInput("source", "string");
  addInput("videoMute", "bool");
  addInput("audioMute", "bool");
  addInput("freeze", "bool");
  addOutput("on", "bool");
  addOutput("state", "string");
  addOutput("shown", "string");
  addOutput("lampHours", "number");
  addOutput("problem", "string");
  addExecOutput("turnedOn");
  addExecOutput("turnedOff");
}

PhPjLinkNode::~PhPjLinkNode() = default;

PhRef<PhPjLinkResource> PhPjLinkNode::projector() const {
  return _impl->projector.shared();
}
void PhPjLinkNode::setProjector(PhRef<PhPjLinkResource> projector) {
  if (_impl->projector.shared() == projector.shared())
    return;
  _impl->projector = projector.shared();
  _impl->forget();
  notifyPropertyChanged("projector");
}

const std::string &PhPjLinkNode::source() const { return _impl->source; }
void PhPjLinkNode::setSource(const std::string &source) {
  if (_impl->source == source)
    return;
  _impl->source = source;
  notifyPropertyChanged("source");
}
std::string PhPjLinkNode::sourceOptions() const {
  const auto *projector = _impl->projector.get();
  return projector ? projector->inputOptions() : std::string();
}

void PhPjLinkNode::onStart() {
  PhGraphNode::onStart();
  _impl->turnOn.reset();
  _impl->turnOff.reset();
  _impl->select.reset();
  _impl->forget();
}

bool PhPjLinkNode::needsGraphTick() const {
  return static_cast<bool>(_impl->projector);
}

void PhPjLinkNode::process() {
  auto *projector = _impl->projector.get();
  const bool turnOn = _impl->turnOn.detect(findInput("turnOn")->value());
  const bool turnOff = _impl->turnOff.detect(findInput("turnOff")->value());
  const bool select = _impl->select.detect(findInput("select")->value());
  PhPjLinkState now;
  std::string problem;
  if (projector) {
    if (turnOn || turnOff)
      projector->setPower(turnOn);
    if (select) {
      const PhVariant wired = findInput("source")->value();
      projector->selectInput(wired.isValid() ? wired.toString()
                                             : _impl->source);
    }
    const auto follow = [&](const char *pin,
                            bool (PhPjLinkResource::*command)(bool)) {
      const PhVariant value = findInput(pin)->value();
      if (!value.isValid())
        return;
      const bool on = value.toBool();
      const auto it = _impl->sent.find(pin);
      if ((it == _impl->sent.end() || it->second != on) &&
          (projector->*command)(on))
        _impl->sent[pin] = on;
    };
    follow("videoMute", &PhPjLinkResource::muteVideo);
    follow("audioMute", &PhPjLinkResource::muteAudio);
    follow("freeze", &PhPjLinkResource::freeze);

    now = projector->state();
    const PhDiagnostic status = projector->status();
    if (status.severity >= PhSeverity::Warning)
      problem = status.message;
  } else {
    problem = "No projector: choose a PJLink Projector asset.";
  }

  const auto say = [this](const char *pin, const PhVariant &value) {
    if (auto *output = findOutput(pin); !(output->value() == value))
      output->setValue(value);
  };
  say("on", PhVariant(now.power == PhPjLinkPower::On));
  say("state", PhVariant(std::string(
                   now.power == PhPjLinkPower::Off         ? "off"
                   : now.power == PhPjLinkPower::On        ? "on"
                   : now.power == PhPjLinkPower::Cooling   ? "cooling"
                   : now.power == PhPjLinkPower::WarmingUp ? "warming up"
                                                           : "unknown")));
  say("shown",
      PhVariant(now.input.empty() ? std::string() : now.labelOf(now.input)));
  int hours = 0;
  for (const auto &lamp : now.lamps)
    hours = std::max(hours, lamp.hours);
  say("lampHours", PhVariant(static_cast<double>(hours)));
  say("problem", PhVariant(problem));

  // Neither one nor the other on the way there, or while it is not heard from.
  if (now.power != PhPjLinkPower::On && now.power != PhPjLinkPower::Off)
    return;
  const bool on = now.power == PhPjLinkPower::On;
  const auto before = std::exchange(_impl->wasOn, on);
  if (before && *before != on)
    trigger(on ? "turnedOn" : "turnedOff");
}

PH_REGISTRATION {
  using N = PhPjLinkNode;
  PhType<N>("PjLinkNode")
      .module("PJLink")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "PJLink Projector")
      .typeMeta(PhMeta::Description,
                "Switches a projector on and off, chooses its input, mutes "
                "it, and says how it is.")
      .property("projector", &N::projector, &N::setProjector)
      .meta(PhMeta::Description, "The PJLink Projector asset.")
      .property("source", &N::source, &N::setSource)
      .meta(PhMeta::OptionsMethod, "sourceOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The input \"select\" shows: its name (HDMI 1), its kind and "
            "number (Digital 1) or its code (31). The input of the same name "
            "takes its place.")
      .method("sourceOptions", &N::sourceOptions)
      .meta(PhMeta::ReadOnly);
}
