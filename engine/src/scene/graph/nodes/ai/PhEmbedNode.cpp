#include "PhEmbedNode.hpp"
#include "PhAiEmbedding.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhEngine.hpp"
#include "PhGraphAiChoices.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhTensor.hpp"
#include <cstdint>

struct PhEmbedNode::Impl {
  // Authoring property (graph thread).
  std::string provider; // empty = first embedding-capable provider

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobText;
  std::string jobProvider;

  // Result written by runJob(), moved to published fields in publishResult().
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
  addOutput("embedding", "tensor");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhEmbedNode::~PhEmbedNode() = default;

const std::string &PhEmbedNode::provider() const { return _impl->provider; }
void PhEmbedNode::setProvider(const std::string &provider) {
  if (_impl->provider == provider)
    return;
  _impl->provider = provider;
  notifyPropertyChanged("provider");
}

void PhEmbedNode::onAsyncReset() {
  _impl->embedding.reset();
  _impl->error.clear();
}

bool PhEmbedNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  _impl->jobText = ins.size() > 1 ? ins[1]->value().toString() : "";
  _impl->jobProvider = _impl->provider;
  return true;
}

void PhEmbedNode::runJob() {
  _impl->resultEmbedding.reset();
  _impl->resultError.clear();

  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server) {
    _impl->resultError = "AI server unavailable";
    return;
  }
  PhAiProvider *provider =
      PhAiEmbedding::resolveEmbeddingProvider(*server, _impl->jobProvider);
  if (!provider) {
    _impl->resultError = "no embedding-capable AI provider found";
    return;
  }

  const std::vector<float> vector = provider->embed(_impl->jobText);
  if (vector.empty()) {
    _impl->resultError = "embedding failed (empty result)";
    return;
  }
  _impl->resultEmbedding = PhTensor::fromFloats(
      {static_cast<int64_t>(vector.size())}, vector.data());
}

void PhEmbedNode::publishResult() {
  _impl->embedding = std::move(_impl->resultEmbedding);
  _impl->error = _impl->resultError;
  ++_impl->donePulse;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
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

std::string PhEmbedNode::providerChoices() const {
  return phAiProviderChoices(PhAiNeed::Embedding);
}

PH_REGISTRATION {
  PhType<PhEmbedNode>("EmbedNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .method("providerChoices", &PhEmbedNode::providerChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "provider", [](const PhEmbedNode &n) { return n.provider(); },
          [](PhEmbedNode &n, const std::string &v) { n.setProvider(v); })
      .meta("options_method", "providerChoices");
}
