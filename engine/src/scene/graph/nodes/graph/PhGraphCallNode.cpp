#include "scene/graph/nodes/graph/PhGraphCallNode.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/run/PhGraphParameterPorts.hpp"
#include "scene/graph/run/PhGraphRunServer.hpp"

#include <map>

namespace {

using Values = std::map<std::string, PhVariant>;

PhGraphRunServer *runs() {
  return PhEngine::getInstance().findSubsystem<PhGraphRunServer>();
}

} // namespace

struct PhGraphCallNode::Impl {
  std::string asset;
  // Keeps it read, and the model it asks loaded, between calls.
  std::shared_ptr<void> held;

  std::shared_ptr<Values> jobInput;
  int jobDepth = 0;
  PhGraphRunInfo jobResult;

  PhVariant output;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhGraphCallNode::PhGraphCallNode() : _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("start");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhGraphCallNode::~PhGraphCallNode() { onStop(); }

void PhGraphCallNode::setAsset(const std::string &graph,
                               const PhGraphSignature &signature) {
  _impl->asset = graph;
  phSyncParameterPorts(*this, PhGraphPortDirection::Input, signature.inputs,
                       {"start"});
  phSyncParameterPorts(*this, PhGraphPortDirection::Output, signature.outputs,
                       {"error", "done", "failed"});
}

void PhGraphCallNode::onLoad() {
  // A run's instance is held through the graph it was made from.
  if (getGraph() && getGraph()->run())
    return;
  if (auto *server = runs())
    _impl->held = server->hold(_impl->asset);
}

void PhGraphCallNode::onUnload() { _impl->held.reset(); }

void PhGraphCallNode::onAsyncReset() {
  _impl->output = PhVariant();
  _impl->error.clear();
}

bool PhGraphCallNode::prepareJob() {
  if (!detectTrigger(findInput("start")->value()))
    return false;
  _impl->jobInput = std::make_shared<Values>();
  // What nobody gave is left out: the graph has its own word for it.
  for (const auto *port : getInputs())
    if (port->isData() && port->value().isValid())
      (*_impl->jobInput)[port->getName()] = port->value();
  const auto run = getGraph() ? getGraph()->run() : nullptr;
  _impl->jobDepth = run ? run->depth + 1 : 0;
  return true;
}

PhRequestOutcome PhGraphCallNode::runRequest() {
  _impl->jobResult = {};
  if (auto *server = runs())
    _impl->jobResult = server->runHere(_impl->asset, PhVariant(_impl->jobInput),
                                       stopToken(), _impl->jobDepth);
  return _impl->jobResult.state == PhGraphRunState::Succeeded
             ? PhRequestOutcome::Done
             : PhRequestOutcome::Failed;
}

void PhGraphCallNode::publishResult() {
  const PhGraphRunInfo result = std::move(_impl->jobResult);
  _impl->jobInput.reset();
  _impl->output = result.output;
  _impl->error = result.nodeName.empty()
                     ? result.error
                     : result.nodeName + ": " + result.error;
  ++(result.state == PhGraphRunState::Succeeded ? _impl->donePulse
                                                : _impl->failedPulse);
}

void PhGraphCallNode::onProcessTick() {
  findOutput("error")->setValue(PhVariant(_impl->error));
  const auto values = _impl->output.getAs<Values>();
  for (auto *port : getOutputs()) {
    if (!port->isData() || port->getName() == "error")
      continue;
    const auto value =
        values ? values->find(port->getName()) : Values::iterator{};
    port->setValue(values && value != values->end() ? value->second
                                                    : PhVariant());
  }
  if (_impl->donePulse > 0)
    findOutput("done")->setValue(_impl->donePulse);
  if (_impl->failedPulse > 0)
    findOutput("failed")->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  // No constructor: the menu of nodes does not offer it.
  PhType<PhGraphCallNode>("GraphCallNode")
      .module("SceneGraph")
      .base_class<PhRequestGraphNode>()
      .type_meta(PhMeta::Category, "Graph")
      .type_meta("label", std::string("Call Graph"))
      .type_meta(PhMeta::Description,
                 "What a Graph node runs a graph that runs per event with.");
}
