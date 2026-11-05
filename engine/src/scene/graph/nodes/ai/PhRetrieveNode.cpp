#include "PhRetrieveNode.hpp"
#include "PhEmbedderNode.hpp"
#include "PhGraphPort.hpp"
#include "PhKnowledgeBase.hpp"
#include "PhKnowledgeBaseResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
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
  int topK = 4;
  std::string documents;
  PhResourceClaim<PhKnowledgeBaseResource> knowledgeRef;

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobQuery;
  std::shared_ptr<PhEmbedder> jobEmbedder;
  std::string jobError; // why there is no embedder
  int jobTopK = 4;
  std::string jobDocuments;
  PhKnowledgeBaseResource *jobResource = nullptr;

  // Knowledge base state (owned by the node, only touched on the worker).
  PhKnowledgeBase knowledge;
  std::string builtDocuments;
  std::string builtEmbedder;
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
  addInput("embedder", "embedder");
  addOutput("context", "string");
  addOutput("count", "number");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhRetrieveNode::~PhRetrieveNode() = default;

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
  _impl->jobTopK = _impl->topK;
  _impl->jobDocuments = _impl->documents;
  _impl->jobResource = _impl->knowledgeRef.get();
  _impl->jobEmbedder =
      _impl->jobResource ? nullptr : phTakeEmbedder(*this, _impl->jobError);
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
    const std::shared_ptr<PhEmbedder> embedder = std::move(_impl->jobEmbedder);
    if (!embedder) {
      _impl->resultError = _impl->jobError;
      return;
    }

    // Re-embed the inline corpus only when it or the embedder changed.
    if (!_impl->built || _impl->builtDocuments != _impl->jobDocuments ||
        _impl->builtEmbedder != embedder->name()) {
      _impl->knowledge.setEmbedder(embedder);
      _impl->knowledge.clear();
      int index = 0;
      for (const auto &doc : splitLines(_impl->jobDocuments))
        _impl->knowledge.addText(std::to_string(index++), doc);
      _impl->builtDocuments = _impl->jobDocuments;
      _impl->builtEmbedder = embedder->name();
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

PH_REGISTRATION {
  PhType<PhRetrieveNode>("RetrieveNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Finds the documents nearest `query`, in a knowledge base or "
                 "in `documents` embedded with the wired `embedder`.")
      .property("knowledgeBase", &PhRetrieveNode::knowledgeBase,
                &PhRetrieveNode::setKnowledgeBase)
      .property(
          "topK", [](const PhRetrieveNode &n) { return n.topK(); },
          [](PhRetrieveNode &n, int v) { n.setTopK(v); })
      .property(
          "documents", [](const PhRetrieveNode &n) { return n.documents(); },
          [](PhRetrieveNode &n, const std::string &v) { n.setDocuments(v); })
      .meta(PhMeta::Widget, "multiline");
}
