#include "scene/graph/nodes/ai/PhEmbedNode.hpp"

#include "core/PhTensor.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/nodes/ai/PhEmbedderNode.hpp"

#include <cstdint>

struct PhEmbedNode::Impl {
  // Snapshot taken in prepareJob(), read by runRequest() on the worker.
  std::string jobText;
  std::shared_ptr<PhEmbedder> jobEmbedder;
  std::string jobError; // why there is no embedder

  // Result written by runRequest(), moved to published fields in
  // publishResult().
  std::shared_ptr<PhTensor> resultEmbedding;
  std::string resultError;

  // Published outputs (graph thread), emitted every tick.
  std::shared_ptr<PhTensor> embedding;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhEmbedNode::PhEmbedNode() : _impl(std::make_unique<Impl>()) {
  setName("Embed");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("text", "string");
  addInput("embedder", "embedder");
  addOutput("embedding", "tensor");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhEmbedNode::~PhEmbedNode() { onStop(); }

void PhEmbedNode::onAsyncReset() {
  _impl->embedding.reset();
  _impl->error.clear();
}

bool PhEmbedNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  _impl->jobText = ins.size() > 1 ? phValueText(ins[1]->value()) : "";
  _impl->jobEmbedder = phTakeEmbedder(*this, _impl->jobError);
  return true;
}

PhRequestOutcome PhEmbedNode::runRequest() {
  _impl->resultEmbedding.reset();
  _impl->resultError.clear();

  const std::shared_ptr<PhEmbedder> embedder = _impl->jobEmbedder;
  if (!embedder) {
    _impl->resultError = _impl->jobError;
    return PhRequestOutcome::Failed;
  }
  const std::vector<float> vector = embedder->embed(_impl->jobText);
  if (vector.empty()) {
    _impl->resultError = "embedding failed (empty result)";
    return PhRequestOutcome::TryAgain;
  }
  _impl->resultEmbedding = PhTensor::fromFloats(
      {static_cast<int64_t>(vector.size())}, vector.data());
  return PhRequestOutcome::Done;
}

void PhEmbedNode::publishResult() {
  _impl->jobEmbedder.reset();
  _impl->embedding = std::move(_impl->resultEmbedding);
  _impl->error = _impl->resultError;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;
}

void PhEmbedNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(_impl->embedding ? PhVariant(_impl->embedding)
                                       : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->error));
  if (outs.size() > 2 && _impl->donePulse > 0)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhEmbedNode>("EmbedNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhRequestGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Embeds `text` with the embedder wired into `embedder`.");
}
