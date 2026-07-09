#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include <memory>
#include <string>

// Retrieves the documents most relevant to a query (RAG). Holds a knowledge
// base built from the newline-separated "documents" property, embedding each
// line with an embedding-capable provider (resolved from PhAiServer). On
// trigger it embeds the query and emits the top-k nearest documents joined into
// a "context" string, ready to feed a PhLlmNode prompt. The corpus is
// re-embedded only when it (or the provider) changes. Embedding runs off the
// graph thread via PhAsyncGraphNode. Inputs: "trigger" (exec), "query".
// Outputs: "context", "count", "error", "done" and "failed" (exec).
class PH_API PhRetrieveNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRetrieveNode();
  ~PhRetrieveNode() override;

  const std::string &provider() const;
  void setProvider(const std::string &provider);
  int topK() const;
  void setTopK(int topK);
  const std::string &documents() const;
  void setDocuments(const std::string &documents);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
