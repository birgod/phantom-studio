#include "scene/graph/nodes/graph/PhGraphOutputNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/run/PhGraphParameterPorts.hpp"

#include <map>

struct PhGraphOutputNode::Impl {
  std::vector<std::string> outputs = {"result"};
};

PhGraphOutputNode::PhGraphOutputNode() : _impl(std::make_unique<Impl>()) {
  setName("Graph Output");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("finish");
  addInput("result", "any");
}

PhGraphOutputNode::~PhGraphOutputNode() = default;

const std::vector<std::string> &PhGraphOutputNode::outputs() const {
  return _impl->outputs;
}
void PhGraphOutputNode::setOutputs(const std::vector<std::string> &outputs) {
  if (_impl->outputs == outputs)
    return;
  _impl->outputs = outputs;
  phSyncParameterPorts(*this, PhGraphPortDirection::Input,
                       phGraphParameters(outputs), {"finish"});
  notifyPropertyChanged("outputs");
}

void PhGraphOutputNode::process() {
  const auto run = getGraph() ? getGraph()->run() : nullptr;
  if (!run)
    return;
  std::map<std::string, PhVariant> values;
  for (const auto &parameter : phGraphParameters(_impl->outputs))
    if (const auto *port = findInput(parameter.name))
      values[parameter.name] = port->value();
  run->give(values);
}

PH_REGISTRATION {
  PhType<PhGraphOutputNode>("GraphOutputNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Graph")
      .type_meta("label", std::string("Graph Output"))
      .type_meta(PhMeta::Description,
                 "What the graph gives whoever uses it: all the while, or per "
                 "event when finish fires. A run that comes to rest without "
                 "reaching one ends as NoOutput.")
      .property("outputs", &PhGraphOutputNode::outputs,
                &PhGraphOutputNode::setOutputs)
      .meta(PhMeta::Description,
            "One per line: \"name\", \"name: what it is\" or \"name (type): "
            "what it is\". Each is a pin of that name, and an output of every "
            "node that is this graph.");
}
