#include "graph/nodes/graph/PhGraphOutputNode.hpp"

#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "reflection/PhReflection.hpp"

#include <map>
#include <utility>

struct PhGraphOutputNode::Impl {
  std::vector<std::string> results = {"result"};
  uint64_t finishes = 0; // the revision of "finish" last seen
};

PhGraphOutputNode::PhGraphOutputNode() : _impl(std::make_unique<Impl>()) {
  setName("Graph Output");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("finish");
  addInput("result", "any");
}

PhGraphOutputNode::~PhGraphOutputNode() = default;

const std::vector<std::string> &PhGraphOutputNode::results() const {
  return _impl->results;
}
void PhGraphOutputNode::setResults(const std::vector<std::string> &results) {
  if (_impl->results == results)
    return;
  _impl->results = results;
  syncPins();
  if (auto *group = parent())
    group->contentsDeclared();
  notifyPropertyChanged("results");
}

void PhGraphOutputNode::syncPins() {
  phSyncParameterPorts(*this, PhGraphPortDirection::Input,
                       phGraphParameters(_impl->results),
                       isPlayed() ? std::vector<std::string_view>{"finish"}
                                  : std::vector<std::string_view>{});
}

void PhGraphOutputNode::setGraph(PhGraph *graph) {
  PhGraphNode::setGraph(graph);
  // Nothing in a shader finishes, and numbers are what a shader calls them.
  if (!isPlayed())
    syncPins();
}

void PhGraphOutputNode::process() {
  // A pulse it passes out of a run apart is no end of it.
  const auto *finish = findInput("finish");
  if (!finish || !isPlayed())
    return;
  const uint64_t finishes = finish->revision();
  if (std::exchange(_impl->finishes, finishes) == finishes)
    return;
  const auto current = run();
  if (!current)
    return;
  std::map<std::string, PhVariant> values;
  for (const auto &parameter : phGraphParameters(_impl->results))
    if (const auto *port = findInput(parameter.name))
      values[parameter.name] = port->value();
  current->give(values);
}

PH_REGISTRATION {
  PhType<PhGraphOutputNode>("GraphOutputNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Graph")
      .typeMeta(PhMeta::GraphFamily, "*")
      .typeMeta(PhMeta::Label, "Graph Output")
      .typeMeta(PhMeta::Description,
                "What the graph gives whoever uses it: all the while, or of a "
                "run, when finish fires. A run that comes to rest without "
                "reaching one ends as NoOutput.")
      .property("results", &PhGraphOutputNode::results,
                &PhGraphOutputNode::setResults)
      .meta(PhMeta::Description,
            "One per line: \"name\", \"name: what it is\" or \"name (type): "
            "what it is\". Each is a pin of that name, and an output of every "
            "node that is this graph.");
}
