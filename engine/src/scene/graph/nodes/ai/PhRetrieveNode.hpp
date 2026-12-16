#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhRequestGraphNode.hpp"

#include <memory>
#include <string>

class PhKnowledgeBaseResource;

// Retrieves the documents most relevant to a query (RAG). Two corpus sources:
// a referenced PhKnowledgeBaseResource (a persisted .phkb asset) when set --
// it embeds with the provider it was built with, since only that compares --
// otherwise the inline newline-separated "documents" property, embedded with
// the embedder wired into `embedder`. On trigger it embeds the query and
// emits the top-k nearest documents joined into a "context" string, ready to
// feed a PhLlmNode prompt, and as "matches" ({text, source, id, score}). The
// inline corpus is re-embedded only when it (or the embedder) changes.
// Embedding runs off the graph thread via PhAsyncGraphNode. Inputs: "trigger"
// (exec), "query", "embedder". Outputs: "context", "matches", "count", "error",
// "done" and "failed" (exec).
class PH_API PhRetrieveNode : public PhRequestGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRetrieveNode();
  ~PhRetrieveNode() override;

  // Optional persisted knowledge base. When set, it supplies the corpus and
  // resolves its own embedder; the inline "documents" and the wired embedder
  // are not used.
  PhRef<PhKnowledgeBaseResource> knowledgeBase() const;
  void setKnowledgeBase(PhRef<PhKnowledgeBaseResource> knowledgeBase);

  int topK() const;
  void setTopK(int topK);
  double minScore() const;
  void setMinScore(double score);
  const std::string &documents() const;
  void setDocuments(const std::string &documents);

protected:
  bool prepareJob() override;
  PhRequestOutcome runRequest() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
