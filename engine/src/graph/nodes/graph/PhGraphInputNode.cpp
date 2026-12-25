#include "graph/nodes/graph/PhGraphInputNode.hpp"

#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <map>
#include <string_view>

namespace {
// What it has beside what it declares, where a run may start.
constexpr std::string_view kRunPins[] = {"started", "stopping", "input"};
} // namespace

struct PhGraphInputNode::Impl {
  std::string description;
  std::vector<std::string> parameters;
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

const std::vector<std::string> &PhGraphInputNode::parameters() const {
  return _impl->parameters;
}
void PhGraphInputNode::setParameters(
    const std::vector<std::string> &parameters) {
  if (_impl->parameters == parameters)
    return;
  _impl->parameters = parameters;
  syncPins();
  giveDefaults();
  if (auto *group = parent())
    group->contentsDeclared();
  notifyPropertyChanged("parameters");
}

void PhGraphInputNode::syncPins() {
  std::vector<std::string_view> fixed;
  if (isPlayed())
    fixed.assign(std::begin(kRunPins), std::end(kRunPins));
  phSyncParameterPorts(*this, PhGraphPortDirection::Output,
                       phGraphParameters(_impl->parameters), fixed);
}

void PhGraphInputNode::setGraph(PhGraph *graph) {
  PhGraphNode::setGraph(graph);
  // Those of a run go, and numbers are what a shader calls them.
  if (isPlayed())
    return;
  syncPins();
  giveDefaults();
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
  give(parent() ? PhVariant()
                : phValueFromJson(_impl->sample).value_or(PhVariant()));
}

void PhGraphInputNode::give(const PhVariant &input) {
  using Values = std::map<std::string, PhVariant>;
  const auto given = input.getAs<Values>();
  auto all = std::make_shared<Values>(given ? *given : Values{});
  for (const auto &parameter : phGraphParameters(_impl->parameters)) {
    auto *port = findOutput(parameter.name);
    if (!port || port->isExec() || (parameter.name == "input" && isPlayed()))
      continue;
    const auto value = all->find(parameter.name);
    port->setValue(value != all->end() ? value->second : parameter.fallback);
    (*all)[parameter.name] = port->value();
  }
  if (auto *whole = findOutput("input"); whole && isPlayed())
    whole->setValue(PhVariant(all));
}

void PhGraphInputNode::startRun(const PhVariant &event) {
  give(event.isValid() ? event
                       : phValueFromJson(_impl->sample).value_or(PhVariant()));
  trigger("started");
}

PH_REGISTRATION {
  PhEnum<PhGraphWhenRunning>("GraphWhenRunning")
      .module("Graph")
      .value("Ignore", PhGraphWhenRunning::Ignore)
      .value("Restart", PhGraphWhenRunning::Restart);

  PhType<PhGraphInputNode>("GraphInputNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Graph")
      .typeMeta(PhMeta::GraphFamily, "*")
      .typeMeta(PhMeta::StartsRuns)
      .typeMeta(PhMeta::Label, "Graph Input")
      .typeMeta(PhMeta::Description,
                "What the graph takes from whoever uses it: the graph it is "
                "a node of, or a call. Its button tries it with the sample.")
      .property("description", &PhGraphInputNode::description,
                &PhGraphInputNode::setDescription)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "What the graph does, for whoever uses it: a person, an AI.")
      .property("parameters", &PhGraphInputNode::parameters,
                &PhGraphInputNode::setParameters)
      .meta(PhMeta::Description,
            "One per line: \"name\", \"name: what it is\" or \"name (type) = "
            "default: what it is\", a type being text, number, bool, list, "
            "object, asset or pulse; in a shader, float, float2, float3, "
            "color or texture2d. Each comes out on a pin of that name, and is "
            "an input of every node that is this graph.")
      .readOnlyProperty("isPlayed", &PhGraphInputNode::isPlayed)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether its graph is one that plays, rather than one that is "
            "made into a shader.")
      .property("sample", &PhGraphInputNode::sample,
                &PhGraphInputNode::setSample)
      .meta(PhMeta::EditorVisibleWhen, "isPlayed")
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "The input to try it with, as JSON: {\"order\": 3}.")
      .property("timeout", &PhGraphInputNode::timeout,
                &PhGraphInputNode::setTimeout)
      .meta(PhMeta::EditorVisibleWhen, "isPlayed")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "The longest a run of it may take; then it is stopped and has "
            "failed. 0 is no limit.")
      .property("stopTimeout", &PhGraphInputNode::stopTimeout,
                &PhGraphInputNode::setStopTimeout)
      .meta(PhMeta::EditorVisibleWhen, "isPlayed")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "A run ended before it finished fires `stopping`: how long what "
            "is wired there may take to put things in order.")
      .property("whenRunning", &PhGraphInputNode::whenRunning,
                &PhGraphInputNode::setWhenRunning)
      .meta(PhMeta::EditorVisibleWhen, "isPlayed")
      .meta(PhMeta::Description,
            "What starting a run that is going on does: Ignore it, or "
            "Restart once it has cleaned up.")
      .property("exclusive", &PhGraphInputNode::exclusive,
                &PhGraphInputNode::setExclusive)
      .meta(PhMeta::EditorVisibleWhen, "isPlayed")
      .meta(PhMeta::Description,
            "What no other run may use while this one goes on, one per line: "
            "an input that is an asset, or an asset's name. Another that "
            "needs it fails instead of starting.");
}
