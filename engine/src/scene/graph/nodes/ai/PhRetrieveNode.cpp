#include "PhRetrieveNode.hpp"
#include "PhAiEmbedding.hpp"
#include "PhAiServer.hpp"
#include "PhEngine.hpp"
#include "PhGraphAiChoices.hpp"
#include "PhGraphPort.hpp"
#include "PhKnowledgeBase.hpp"
#include "PhKnowledgeBaseResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include <cstdint>
#include <sstream>

namespace {

// Split a corpus into non-empty, trimmed lines (one document per line).
std::vector<std::string> splitLines(const std::string &text) {
  std::vector<std::string> lines;
  std::istringstream stream(text);
  std::string line;
  while (std::getline(stream, line)) {
    const size_t begin = line.find_first_not_of(" \t\r");
    if (begin == std::string::npos)
      continue;
    const size_t end = line.find_last_not_of(" \t\r");
    lines.push_back(line.substr(begin, end - begin + 1));
  }
  return lines;
}

} // namespace

struct PhRetrieveNode::Impl {
  // Authoring properties (graph thread).
  std::string provider; // empty = first embedding-capable provider
  int topK = 4;
  std::string documents;
  PhResourceRef<PhKnowledgeBaseResource> knowledgeRef;

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobQuery;
  std::string jobProvider;
  int jobTopK = 4;
  std::string jobDocuments;
  PhKnowledgeBaseResource *jobResource = nullptr;

  // Knowledge base state (owned by the node, only touched on the worker).
  PhKnowledgeBase knowledge;
  std::string builtDocuments;
  std::string builtProvider;
  bool built = false;

  // Result written by runJob(), moved to published fields in publishResult().
  std::string resultContext;
  std::string resultError;
  int resultCount = 0;

  // Published outputs (graph thread), emitted every tick.
  std::string context;
  std::string error;
  int count = 0;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhRetrieveNode::PhRetrieveNode() : _impl(std::make_unique<Impl>()) {
  setName("Retrieve");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("query", "string");
  addOutput("context", "string");
  addOutput("count", "number");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhRetrieveNode::~PhRetrieveNode() = default;

const std::string &PhRetrieveNode::provider() const { return _impl->provider; }
void PhRetrieveNode::setProvider(const std::string &provider) {
  if (_impl->provider == provider)
    return;
  _impl->provider = provider;
  notifyPropertyChanged("provider");
}

int PhRetrieveNode::topK() const { return _impl->topK; }
void PhRetrieveNode::setTopK(int topK) {
  const int k = topK < 1 ? 1 : topK;
  if (_impl->topK == k)
    return;
  _impl->topK = k;
  notifyPropertyChanged("topK");
}

const std::string &PhRetrieveNode::documents() const {
  return _impl->documents;
}
void PhRetrieveNode::setDocuments(const std::string &documents) {
  if (_impl->documents == documents)
    return;
  _impl->documents = documents;
  notifyPropertyChanged("documents");
}

PhSharedRef<PhKnowledgeBaseResource> PhRetrieveNode::knowledgeBase() const {
  return _impl->knowledgeRef.shared();
}
void PhRetrieveNode::setKnowledgeBase(
    PhSharedRef<PhKnowledgeBaseResource> knowledgeBase) {
  if (_impl->knowledgeRef.shared() == knowledgeBase.shared())
    return;
  _impl->knowledgeRef.set(knowledgeBase.shared());
  notifyPropertyChanged("knowledgeBase");
}

void PhRetrieveNode::onLoad() { _impl->knowledgeRef.setActive(true); }
void PhRetrieveNode::onUnload() { _impl->knowledgeRef.setActive(false); }

void PhRetrieveNode::onAsyncReset() {
  _impl->context.clear();
  _impl->error.clear();
  _impl->count = 0;
}

bool PhRetrieveNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  _impl->jobQuery = ins.size() > 1 ? ins[1]->value().toString() : "";
  _impl->jobProvider = _impl->provider;
  _impl->jobTopK = _impl->topK;
  _impl->jobDocuments = _impl->documents;
  _impl->jobResource = _impl->knowledgeRef.get();
  return true;
}

void PhRetrieveNode::runJob() {
  _impl->resultContext.clear();
  _impl->resultError.clear();
  _impl->resultCount = 0;

  std::vector<PhVectorMatch> hits;
  if (_impl->jobResource) {
    // A referenced knowledge base owns its corpus and embedder.
    hits = _impl->jobResource->retrieve(_impl->jobQuery, _impl->jobTopK);
  } else {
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

    // Re-embed the inline corpus only when it or the provider changed.
    if (!_impl->built || _impl->builtDocuments != _impl->jobDocuments ||
        _impl->builtProvider != _impl->jobProvider) {
      _impl->knowledge.setEmbedder(provider);
      _impl->knowledge.clear();
      int index = 0;
      for (const auto &doc : splitLines(_impl->jobDocuments))
        _impl->knowledge.addText(std::to_string(index++), doc);
      _impl->builtDocuments = _impl->jobDocuments;
      _impl->builtProvider = _impl->jobProvider;
      _impl->built = true;
    }
    hits = _impl->knowledge.retrieve(_impl->jobQuery, _impl->jobTopK);
  }

  std::string context;
  for (const auto &hit : hits) {
    if (!context.empty())
      context += "\n";
    context += hit.text;
  }
  _impl->resultContext = std::move(context);
  _impl->resultCount = static_cast<int>(hits.size());
}

void PhRetrieveNode::publishResult() {
  _impl->context = std::move(_impl->resultContext);
  _impl->error = _impl->resultError;
  _impl->count = _impl->resultCount;
  ++_impl->donePulse;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
}

void PhRetrieveNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->context));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->count));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(_impl->error));
  if (outs.size() > 3 && _impl->donePulse > 0)
    outs[3]->setValue(_impl->donePulse);
  if (outs.size() > 4 && _impl->failedPulse > 0)
    outs[4]->setValue(_impl->failedPulse);
}

std::string PhRetrieveNode::providerChoices() const {
  return phAiProviderChoices(PhAiNeed::Embedding);
}

PH_REGISTRATION {
  PhType<PhRetrieveNode>("RetrieveNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .method("providerChoices", &PhRetrieveNode::providerChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("knowledgeBase", &PhRetrieveNode::knowledgeBase,
                &PhRetrieveNode::setKnowledgeBase)
      .property(
          "provider", [](const PhRetrieveNode &n) { return n.provider(); },
          [](PhRetrieveNode &n, const std::string &v) { n.setProvider(v); })
      .meta("options_method", "providerChoices")
      .property(
          "topK", [](const PhRetrieveNode &n) { return n.topK(); },
          [](PhRetrieveNode &n, int v) { n.setTopK(v); })
      .property(
          "documents", [](const PhRetrieveNode &n) { return n.documents(); },
          [](PhRetrieveNode &n, const std::string &v) { n.setDocuments(v); })
      .meta(PhMeta::Widget, "multiline");
}
