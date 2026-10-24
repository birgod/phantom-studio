#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhKnowledgeBaseResource;

// Retrieves the documents most relevant to a query (RAG). Two corpus sources:
// a referenced PhKnowledgeBaseResource (a persisted .phkb asset) when set,
// otherwise the inline newline-separated "documents" property, embedded with an
// embedding-capable provider (resolved from PhAiServer). On trigger it embeds
// the query and emits the top-k nearest documents joined into a "context"
// string, ready to feed a PhLlmNode prompt. The inline corpus is re-embedded
// only when it (or the provider) changes. Embedding runs off the graph thread
// via PhAsyncGraphNode. Inputs: "trigger" (exec), "query". Outputs: "context",
// "count", "error", "done" and "failed" (exec).
class PH_API PhRetrieveNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRetrieveNode();
  ~PhRetrieveNode() override;

  // Optional persisted knowledge base. When set, it supplies the corpus and
  // resolves its own embedder; the inline "documents"/"provider" are ignored.
  PhSharedRef<PhKnowledgeBaseResource> knowledgeBase() const;
  void setKnowledgeBase(PhSharedRef<PhKnowledgeBaseResource> knowledgeBase);

  const std::string &provider() const;
  void setProvider(const std::string &provider);
  // The dropdowns (options_method).
  std::string providerChoices() const;
  int topK() const;
  void setTopK(int topK);
  const std::string &documents() const;
  void setDocuments(const std::string &documents);

protected:
  void onLoad() override;
  void onUnload() override;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
