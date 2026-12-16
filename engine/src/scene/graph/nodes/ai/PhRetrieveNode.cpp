#include "scene/graph/nodes/ai/PhRetrieveNode.hpp"

#include "ai/PhKnowledgeBase.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/ai/PhKnowledgeBaseResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/nodes/ai/PhEmbedderNode.hpp"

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
  double minScore = 0.0;
  std::string documents;
  PhRef<PhKnowledgeBaseResource> knowledgeRef;
  // Snapshot taken in prepareJob(), read by runRequest() on the worker.
  std::string jobQuery;
  std::shared_ptr<PhEmbedder> jobEmbedder;
  std::string jobError; // why there is no embedder
  int jobTopK = 4;
  double jobMinScore = 0.0;
  std::string jobDocuments;
  std::shared_ptr<PhKnowledgeBaseResource> jobResource;

  // Knowledge base state (owned by the node, only touched on the worker).
  PhKnowledgeBase knowledge;
  std::string builtDocuments;
  std::string builtEmbedder;
  bool built = false;

  // Result written by runRequest(), moved to published fields in
  // publishResult().
  std::string resultContext;
  PhVariant resultMatches;
  std::string resultError;
  int resultCount = 0;

  // Published outputs (graph thread), emitted every tick.
  std::string context;
  PhVariant matches;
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
  addOutput("matches", "json");
  addOutput("count", "number");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhRetrieveNode::~PhRetrieveNode() { onStop(); }

int PhRetrieveNode::topK() const { return _impl->topK; }
void PhRetrieveNode::setTopK(int topK) {
  const int k = topK < 1 ? 1 : topK;
  if (_impl->topK == k)
    return;
  _impl->topK = k;
  notifyPropertyChanged("topK");
}

double PhRetrieveNode::minScore() const { return _impl->minScore; }
void PhRetrieveNode::setMinScore(double score) {
  if (_impl->minScore == score)
    return;
  _impl->minScore = score;
  notifyPropertyChanged("minScore");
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

PhRef<PhKnowledgeBaseResource> PhRetrieveNode::knowledgeBase() const {
  return _impl->knowledgeRef.shared();
}
void PhRetrieveNode::setKnowledgeBase(
    PhRef<PhKnowledgeBaseResource> knowledgeBase) {
  if (_impl->knowledgeRef.shared() == knowledgeBase.shared())
    return;
  _impl->knowledgeRef = knowledgeBase.shared();
  notifyPropertyChanged("knowledgeBase");
}

void PhRetrieveNode::onAsyncReset() {
  _impl->context.clear();
  _impl->matches = PhVariant();
  _impl->error.clear();
  _impl->count = 0;
}

bool PhRetrieveNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  _impl->jobQuery = ins.size() > 1 ? phValueText(ins[1]->value()) : "";
  _impl->jobTopK = _impl->topK;
  _impl->jobMinScore = _impl->minScore;
  _impl->jobDocuments = _impl->documents;
  _impl->jobResource = _impl->knowledgeRef.shared();
  _impl->jobEmbedder =
      _impl->jobResource ? nullptr : phTakeEmbedder(*this, _impl->jobError);
  return true;
}

PhRequestOutcome PhRetrieveNode::runRequest() {
  _impl->resultContext.clear();
  _impl->resultError.clear();
  _impl->resultCount = 0;

  std::vector<PhVectorMatch> hits;
  if (_impl->jobResource) {
    // A referenced knowledge base owns its corpus and embedder.
    hits = _impl->jobResource->retrieve(_impl->jobQuery, _impl->jobTopK);
  } else {
    const std::shared_ptr<PhEmbedder> embedder = _impl->jobEmbedder;
    if (!embedder) {
      _impl->resultError = _impl->jobError;
      return PhRequestOutcome::Failed;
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

  std::erase_if(hits, [&](const PhVectorMatch &hit) {
    return hit.score < _impl->jobMinScore;
  });
  std::string context;
  auto matches = std::make_shared<std::vector<PhVariant>>();
  for (const auto &hit : hits) {
    if (!context.empty())
      context += "\n\n";
    context += hit.text;
    auto match = std::make_shared<std::map<std::string, PhVariant>>();
    (*match)["text"] = PhVariant(hit.text);
    (*match)["source"] = PhVariant(phKnowledgeSource(hit.id));
    (*match)["id"] = PhVariant(hit.id);
    (*match)["score"] = PhVariant(static_cast<double>(hit.score));
    matches->push_back(PhVariant(std::move(match)));
  }
  _impl->resultContext = std::move(context);
  _impl->resultMatches = PhVariant(std::move(matches));
  _impl->resultCount = static_cast<int>(hits.size());
  return PhRequestOutcome::Done;
}

void PhRetrieveNode::publishResult() {
  _impl->jobEmbedder.reset();
  _impl->jobResource.reset();
  _impl->context = std::move(_impl->resultContext);
  _impl->matches = std::move(_impl->resultMatches);
  _impl->error = _impl->resultError;
  _impl->count = _impl->resultCount;
  if (!_impl->error.empty())
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;
}

void PhRetrieveNode::onProcessTick() {
  findOutput("context")->setValue(PhVariant(_impl->context));
  findOutput("matches")->setValue(_impl->matches);
  findOutput("count")->setValue(PhVariant(_impl->count));
  findOutput("error")->setValue(PhVariant(_impl->error));
  if (_impl->donePulse > 0)
    findOutput("done")->setValue(_impl->donePulse);
  if (_impl->failedPulse > 0)
    findOutput("failed")->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhRetrieveNode>("RetrieveNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhRequestGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Finds the pieces nearest `query`, in a knowledge base or in "
                 "`documents` embedded with the wired `embedder`: context is "
                 "their text for a prompt, matches each with its source and "
                 "score.")
      .property("knowledgeBase", &PhRetrieveNode::knowledgeBase,
                &PhRetrieveNode::setKnowledgeBase)
      .property(
          "topK", [](const PhRetrieveNode &n) { return n.topK(); },
          [](PhRetrieveNode &n, int v) { n.setTopK(v); })
      .meta(PhMeta::Description, "How many pieces to find, at most.")
      .property("minScore", &PhRetrieveNode::minScore,
                &PhRetrieveNode::setMinScore)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "Leaves out pieces less alike than this (cosine similarity, "
            "0 to 1); none left out at 0.")
      .property(
          "documents", [](const PhRetrieveNode &n) { return n.documents(); },
          [](PhRetrieveNode &n, const std::string &v) { n.setDocuments(v); })
      .meta(PhMeta::Widget, "multiline");
}
