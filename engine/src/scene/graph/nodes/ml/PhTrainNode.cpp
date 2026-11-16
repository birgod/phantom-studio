#include "scene/graph/nodes/ml/PhTrainNode.hpp"

#include "PhEngine.hpp"
#include "core/PhTensor.hpp"
#include "ml/PhMlBackend.hpp"
#include "ml/PhMlServer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>

struct PhTrainNode::Impl {
  // Authoring properties (graph thread).
  std::string backend; // empty = default backend
  std::string objective = "regression";
  int iterations = 100;
  std::string savePath;

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobBackend;
  std::string jobObjective;
  int jobIterations = 100;
  std::string jobSavePath;
  std::shared_ptr<PhTensor> jobFeatures;
  std::shared_ptr<PhTensor> jobLabels;

  // Result written by runJob(), moved to published fields in publishResult().
  std::string resultModelPath;
  std::string resultError;
  double resultMetric = 0.0;

  // Published outputs (graph thread), emitted every tick.
  std::string modelPath;
  std::string error;
  double metric = 0.0;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhTrainNode::PhTrainNode() : _impl(std::make_unique<Impl>()) {
  setName("Train");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("features", "tensor");
  addInput("labels", "tensor");
  addOutput("modelPath", "string");
  addOutput("metric", "number");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhTrainNode::~PhTrainNode() = default;

const std::string &PhTrainNode::backend() const { return _impl->backend; }
void PhTrainNode::setBackend(const std::string &backend) {
  if (_impl->backend == backend)
    return;
  _impl->backend = backend;
  notifyPropertyChanged("backend");
}

const std::string &PhTrainNode::objective() const { return _impl->objective; }
void PhTrainNode::setObjective(const std::string &objective) {
  if (_impl->objective == objective)
    return;
  _impl->objective = objective;
  notifyPropertyChanged("objective");
}

int PhTrainNode::iterations() const { return _impl->iterations; }
void PhTrainNode::setIterations(int iterations) {
  const int n = iterations < 1 ? 1 : iterations;
  if (_impl->iterations == n)
    return;
  _impl->iterations = n;
  notifyPropertyChanged("iterations");
}

const std::string &PhTrainNode::savePath() const { return _impl->savePath; }
void PhTrainNode::setSavePath(const std::string &savePath) {
  if (_impl->savePath == savePath)
    return;
  _impl->savePath = savePath;
  notifyPropertyChanged("savePath");
}

void PhTrainNode::onAsyncReset() {
  _impl->modelPath.clear();
  _impl->error.clear();
  _impl->metric = 0.0;
}

bool PhTrainNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  std::shared_ptr<PhTensor> features =
      ins.size() > 1 ? ins[1]->value().getAs<PhTensor>() : nullptr;
  std::shared_ptr<PhTensor> labels =
      ins.size() > 2 ? ins[2]->value().getAs<PhTensor>() : nullptr;
  if (!features || !labels)
    return false;

  _impl->jobBackend = _impl->backend;
  _impl->jobObjective = _impl->objective;
  _impl->jobIterations = _impl->iterations;
  _impl->jobSavePath = _impl->savePath;
  _impl->jobFeatures = std::move(features);
  _impl->jobLabels = std::move(labels);
  return true;
}

void PhTrainNode::runJob() {
  _impl->resultModelPath.clear();
  _impl->resultError.clear();
  _impl->resultMetric = 0.0;

  auto *server = PhEngine::getInstance().findSubsystem<PhMlServer>();
  if (!server) {
    _impl->resultError = "ML server unavailable";
    return;
  }
  PhMlBackend *backend = _impl->jobBackend.empty()
                             ? server->getDefaultBackend()
                             : server->getBackend(_impl->jobBackend);
  if (!backend) {
    _impl->resultError = "ML backend not found: " +
                         (_impl->jobBackend.empty() ? std::string("<default>")
                                                    : _impl->jobBackend);
    return;
  }
  if (!backend->supportsTraining()) {
    _impl->resultError =
        "backend does not support training: " + backend->name();
    return;
  }
  std::unique_ptr<PhMlTrainer> trainer = backend->createTrainer();
  if (!trainer) {
    _impl->resultError = "backend produced no trainer: " + backend->name();
    return;
  }

  PhMlDatasetView data;
  data.features = _impl->jobFeatures;
  data.labels = _impl->jobLabels;

  PhMlTrainConfig config;
  config.objective = _impl->jobObjective;
  config.iterations = _impl->jobIterations;

  const bool ok = trainer->fit(data, config, [this](const PhMlTrainMetric &m) {
    _impl->resultMetric = m.value; // keep the latest
  });
  if (!ok) {
    _impl->resultError = "training failed";
    return;
  }

  if (!_impl->jobSavePath.empty()) {
    if (!trainer->save(_impl->jobSavePath)) {
      _impl->resultError = "failed to save model to " + _impl->jobSavePath;
      return;
    }
    _impl->resultModelPath = _impl->jobSavePath;
  }
}

void PhTrainNode::publishResult() {
  _impl->modelPath = std::move(_impl->resultModelPath);
  _impl->error = _impl->resultError;
  _impl->metric = _impl->resultMetric;
  ++_impl->donePulse;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
}

void PhTrainNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->modelPath));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->metric));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(_impl->error));
  if (outs.size() > 3 && _impl->donePulse > 0)
    outs[3]->setValue(_impl->donePulse);
  if (outs.size() > 4 && _impl->failedPulse > 0)
    outs[4]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhTrainNode>("TrainNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "ML")
      .property(
          "backend", [](const PhTrainNode &n) { return n.backend(); },
          [](PhTrainNode &n, const std::string &v) { n.setBackend(v); })
      .meta(PhMeta::ProviderKind, "ml")
      .property(
          "objective", [](const PhTrainNode &n) { return n.objective(); },
          [](PhTrainNode &n, const std::string &v) { n.setObjective(v); })
      .property(
          "iterations", [](const PhTrainNode &n) { return n.iterations(); },
          [](PhTrainNode &n, int v) { n.setIterations(v); })
      .property(
          "savePath", [](const PhTrainNode &n) { return n.savePath(); },
          [](PhTrainNode &n, const std::string &v) { n.setSavePath(v); })
      .meta(PhMeta::Widget, "path");
}
