#include "graph/nodes/variables/PhControlPanelNode.hpp"

#include "core/PhLease.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhControlPanelResource.hpp"

#include <deque>

struct PhControlPanelNode::Impl {
  PhRef<PhControlPanelResource> panel;
  std::string button;

  // Taken here, not by the base class: that has it as long as the scene is
  // open, and browsers are to be let in only while it plays.
  PhLease<PhControlPanelResource> use;
  std::unique_ptr<PhPanelListener> listener;
  std::deque<std::string> pressed;
  bool started = false;

  void listen() {
    pressed.clear();
    const auto resource = panel.shared();
    listener = resource && started ? resource->listen() : nullptr;
    try {
      use = PhLease(started ? resource : nullptr);
    } catch (const std::exception &e) {
      use.reset();
      PH_LOG_ERROR("Control Panel: '{}' did not come up: {}", resource->name(),
                   e.what());
    }
  }
};

PhControlPanelNode::PhControlPanelNode() : _impl(std::make_unique<Impl>()) {
  setName("Control Panel");
  // Every frame: a button is pressed in a browser, and nothing here says so.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("name", "string");
  addOutput("viewers", "number");
  addOutput("error", "string");
  addExecOutput("pressed");
}

PhControlPanelNode::~PhControlPanelNode() = default;

PhRef<PhControlPanelResource> PhControlPanelNode::panel() const {
  return _impl->panel;
}
void PhControlPanelNode::setPanel(PhRef<PhControlPanelResource> panel) {
  if (_impl->panel.get() == panel.get())
    return;
  _impl->panel = std::move(panel);
  _impl->listen();
  notifyPropertyChanged("panel");
}

const std::string &PhControlPanelNode::button() const { return _impl->button; }
void PhControlPanelNode::setButton(const std::string &name) {
  if (_impl->button == name)
    return;
  _impl->button = name;
  notifyPropertyChanged("button");
}

std::string PhControlPanelNode::buttonOptions() const {
  return _impl->panel ? _impl->panel->buttonOptions() : std::string();
}

void PhControlPanelNode::onStart() {
  PhGraphNode::onStart();
  _impl->started = true;
  _impl->listen();
}

void PhControlPanelNode::onStop() {
  _impl->started = false;
  _impl->listen();
  PhGraphNode::onStop();
}

bool PhControlPanelNode::needsGraphTick() const {
  return _impl->listener != nullptr;
}

void PhControlPanelNode::process() {
  std::string error;
  double viewers = 0.0;
  if (_impl->panel) {
    const PhDiagnostic status = _impl->panel->status();
    if (status.severity == PhSeverity::Error)
      error = status.message;
    viewers = _impl->panel->viewers();
  } else {
    error = "No panel: choose a Control Panel asset.";
  }
  const auto say = [this](const char *pin, const PhVariant &value) {
    if (auto *output = findOutput(pin); !(output->value() == value))
      output->setValue(value);
  };
  say("error", PhVariant(error));
  say("viewers", PhVariant(viewers));

  if (_impl->listener)
    for (std::string &name : _impl->listener->take())
      if (_impl->button.empty() || name == _impl->button)
        _impl->pressed.push_back(std::move(name));
  // One a step: two at once would be one pulse.
  if (_impl->pressed.empty())
    return;
  say("name", PhVariant(_impl->pressed.front()));
  _impl->pressed.pop_front();
  trigger("pressed");
}

PH_REGISTRATION {
  using N = PhControlPanelNode;
  PhType<N>("ControlPanelNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Variables")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Control Panel")
      .typeMeta(PhMeta::Description,
                "Serves a Control Panel to browsers while the graph plays, "
                "and fires when a button on it is pressed.")
      .property("panel", &N::panel, &N::setPanel)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description, "The Control Panel asset.")
      .property("button", &N::button, &N::setButton)
      .meta(PhMeta::OptionsMethod, "buttonOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The button it fires for, by its name; any when empty.")
      .method("buttonOptions", &N::buttonOptions)
      .meta(PhMeta::ReadOnly);
}
