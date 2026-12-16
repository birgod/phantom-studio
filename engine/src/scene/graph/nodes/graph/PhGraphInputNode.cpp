#include "scene/graph/nodes/graph/PhGraphInputNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/run/PhGraphParameterPorts.hpp"

#include <algorithm>
#include <map>

struct PhGraphInputNode::Impl {
  std::string description;
  std::vector<std::string> inputs;
  double timeout = 600.0;
  double stopTimeout = 2.0;
  PhGraphWhenRunning whenRunning = PhGraphWhenRunning::Ignore;
  std::vector<std::string> exclusive;
  std::string sample;
};

PhGraphInputNode::PhGraphInputNode() : _impl(std::make_unique<Impl>()) {
  setName("Graph Input");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addExecOutput("started");
  addExecOutput("stopping");
  addOutput("input", "json");
}

PhGraphInputNode::~PhGraphInputNode() = default;

const std::string &PhGraphInputNode::description() const {
  return _impl->description;
}
void PhGraphInputNode::setDescription(const std::string &description) {
  if (_impl->description == description)
    return;
  _impl->description = description;
  notifyPropertyChanged("description");
}

const std::vector<std::string> &PhGraphInputNode::inputs() const {
  return _impl->inputs;
}
void PhGraphInputNode::setInputs(const std::vector<std::string> &inputs) {
  if (_impl->inputs == inputs)
    return;
  _impl->inputs = inputs;
  phSyncParameterPorts(*this, PhGraphPortDirection::Output,
                       phGraphParameters(inputs),
                       {"started", "stopping", "input"});
  giveDefaults();
  if (auto *group = getParent())
    group->contentsDeclared();
  notifyPropertyChanged("inputs");
}

double PhGraphInputNode::timeout() const { return _impl->timeout; }
void PhGraphInputNode::setTimeout(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->timeout == seconds)
    return;
  _impl->timeout = seconds;
  notifyPropertyChanged("timeout");
}

double PhGraphInputNode::stopTimeout() const { return _impl->stopTimeout; }
void PhGraphInputNode::setStopTimeout(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->stopTimeout == seconds)
    return;
  _impl->stopTimeout = seconds;
  notifyPropertyChanged("stopTimeout");
}

PhGraphWhenRunning PhGraphInputNode::whenRunning() const {
  return _impl->whenRunning;
}
void PhGraphInputNode::setWhenRunning(PhGraphWhenRunning when) {
  if (_impl->whenRunning == when)
    return;
  _impl->whenRunning = when;
  notifyPropertyChanged("whenRunning");
}

const std::vector<std::string> &PhGraphInputNode::exclusive() const {
  return _impl->exclusive;
}
void PhGraphInputNode::setExclusive(const std::vector<std::string> &assets) {
  if (_impl->exclusive == assets)
    return;
  _impl->exclusive = assets;
  notifyPropertyChanged("exclusive");
}

const std::string &PhGraphInputNode::sample() const { return _impl->sample; }
void PhGraphInputNode::setSample(const std::string &json) {
  if (_impl->sample == json)
    return;
  _impl->sample = json;
  giveDefaults();
  notifyPropertyChanged("sample");
}

void PhGraphInputNode::onStart() { giveDefaults(); }

// Opened to be tried, the graph has the sample; as another graph's part, what
// that one gives it (PhGraphExecutor), or this.
void PhGraphInputNode::giveDefaults() {
  give(getParent() ? PhVariant()
                   : phValueFromJson(_impl->sample).value_or(PhVariant()));
}

void PhGraphInputNode::give(const PhVariant &input) {
  using Values = std::map<std::string, PhVariant>;
  const auto given = input.getAs<Values>();
  auto all = std::make_shared<Values>(given ? *given : Values{});
  for (const auto &parameter : phGraphParameters(_impl->inputs)) {
    auto *port = findOutput(parameter.name);
    if (!port || port->isExec() || parameter.name == "input")
      continue;
    const auto value = all->find(parameter.name);
    port->setValue(value != all->end() ? value->second : parameter.fallback);
    (*all)[parameter.name] = port->value();
  }
  findOutput("input")->setValue(PhVariant(all));
}

void PhGraphInputNode::startRun(const PhVariant &event) {
  give(event.isValid() ? event
                       : phValueFromJson(_impl->sample).value_or(PhVariant()));
  trigger("started");
}

PH_REGISTRATION {
  PhEnum<PhGraphWhenRunning>("GraphWhenRunning")
      .module("SceneGraph")
      .value("Ignore", PhGraphWhenRunning::Ignore)
      .value("Restart", PhGraphWhenRunning::Restart);

  PhType<PhGraphInputNode>("GraphInputNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Graph")
      .type_meta(PhMeta::StartsRuns, true)
      .type_meta("label", std::string("Graph Input"))
      .type_meta(PhMeta::Description,
                 "What the graph takes from whoever uses it: the graph it is "
                 "a node of, or a call. Its button tries it with the sample.")
      .property("description", &PhGraphInputNode::description,
                &PhGraphInputNode::setDescription)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "What the graph does, for whoever uses it: a person, an AI.")
      .property("inputs", &PhGraphInputNode::inputs,
                &PhGraphInputNode::setInputs)
      .meta(PhMeta::Description,
            "One per line: \"name\", \"name: what it is\" or \"name (type) = "
            "default: what it is\", a type being text, number, bool, list, "
            "object, asset or pulse. Each comes out on a pin of that name, "
            "and is an input of every node that is this graph.")
      .property("sample", &PhGraphInputNode::sample,
                &PhGraphInputNode::setSample)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "The input to try it with, as JSON: {\"order\": 3}.")
      .property("timeout", &PhGraphInputNode::timeout,
                &PhGraphInputNode::setTimeout)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "The longest a run of it per event, or a Task, may take; then it "
            "is stopped and has failed. 0 is no limit.")
      .property("stopTimeout", &PhGraphInputNode::stopTimeout,
                &PhGraphInputNode::setStopTimeout)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "A Task ended before it finished fires `stopping`: how long what "
            "is wired there may take to put things in order.")
      .property("whenRunning", &PhGraphInputNode::whenRunning,
                &PhGraphInputNode::setWhenRunning)
      .meta(PhMeta::Description,
            "What starting a Task that is going on does: Ignore it, or "
            "Restart once it has cleaned up.")
      .property("exclusive", &PhGraphInputNode::exclusive,
                &PhGraphInputNode::setExclusive)
      .meta(PhMeta::Description,
            "What no other Task may use while this one goes on, one per line: "
            "an input that is an asset, or an asset's name. Another that "
            "needs it fails instead of starting.");
}
