#include "scene/graph/nodes/ml/PhModelInferNode.hpp"

#include "core/PhTensor.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhModelInferNode::Impl {
  PhRef<PhModelResource> model;
  // Dynamic port bookkeeping. Ports are rebuilt when the resident session
  // changes (model swapped / (re)loaded).
  std::shared_ptr<PhMlSession> portsBuiltFor;
  std::vector<std::string> inputPorts;
  std::vector<std::string> outputPorts;

  // Change detection: only re-run when the input tensors actually change.
  std::vector<const PhTensor *> lastInputs;

  // Job snapshot (prepareJob -> runJob, worker thread).
  std::shared_ptr<PhMlSession> jobSession;
  PhTensorMap jobInputs;

  // Result (runJob -> publishResult).
  PhTensorMap resultOutputs;

  // Published outputs, emitted every tick.
  PhTensorMap lastOutputs;
};

PhModelInferNode::PhModelInferNode() : _impl(std::make_unique<Impl>()) {
  setName("Model Infer");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
}

PhModelInferNode::~PhModelInferNode() = default;

PhRef<PhModelResource> PhModelInferNode::model() const {
  return _impl->model.shared();
}

void PhModelInferNode::setModel(PhRef<PhModelResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = model.shared();
  notifyPropertyChanged("model");
}

void PhModelInferNode::onAsyncReset() {
  _impl->lastInputs.clear();
  _impl->lastOutputs.clear();
}

// Rebuild tensor ports to match the resident session's I/O specs. Cheap no-op
// once built for the current session.
void PhModelInferNode::syncPorts() {
  auto *model = _impl->model.get();
  std::shared_ptr<PhMlSession> session = model ? model->session() : nullptr;
  if (session == _impl->portsBuiltFor)
    return;

  for (const auto &name : _impl->inputPorts)
    removePortByName(name);
  for (const auto &name : _impl->outputPorts)
    removePortByName(name);
  _impl->inputPorts.clear();
  _impl->outputPorts.clear();

  if (session) {
    for (const auto &spec : session->inputSpecs()) {
      addInput(spec.name, "tensor");
      _impl->inputPorts.push_back(spec.name);
    }
    for (const auto &spec : session->outputSpecs()) {
      addOutput(spec.name, "tensor");
      _impl->outputPorts.push_back(spec.name);
    }
  }
  _impl->portsBuiltFor = std::move(session);
  _impl->lastInputs.clear();
}

bool PhModelInferNode::prepareJob() {
  syncPorts();
  // The one the ports were built for: a session replaced since is picked up
  // on the next tick, with its own ports.
  const std::shared_ptr<PhMlSession> &session = _impl->portsBuiltFor;
  if (!session || _impl->inputPorts.empty())
    return false;

  // Gather input tensors; require all to be present.
  PhTensorMap inputs;
  std::vector<const PhTensor *> ptrs;
  ptrs.reserve(_impl->inputPorts.size());
  for (const auto &name : _impl->inputPorts) {
    PhGraphPort *port = findInput(name);
    std::shared_ptr<PhTensor> t =
        port ? port->value().getAs<PhTensor>() : nullptr;
    if (!t)
      return false;
    ptrs.push_back(t.get());
    inputs[name] = std::move(t);
  }

  // Only fire when the inputs changed since the last run.
  if (ptrs == _impl->lastInputs)
    return false;
  _impl->lastInputs = std::move(ptrs);

  _impl->jobSession = session;
  _impl->jobInputs = std::move(inputs);
  return true;
}

void PhModelInferNode::runJob() {
  _impl->resultOutputs = _impl->jobSession->run(_impl->jobInputs);
}

void PhModelInferNode::publishResult() {
  _impl->lastOutputs = std::move(_impl->resultOutputs);
}

void PhModelInferNode::onProcessTick() {
  syncPorts();
  for (const auto &name : _impl->outputPorts) {
    PhGraphPort *port = findOutput(name);
    auto it = _impl->lastOutputs.find(name);
    if (port && it != _impl->lastOutputs.end() && it->second)
      port->setValue(PhVariant(it->second));
  }
}

PH_REGISTRATION {
  PhType<PhModelInferNode>("ModelInferNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "ML")
      .property("model", &PhModelInferNode::model, &PhModelInferNode::setModel);
}
