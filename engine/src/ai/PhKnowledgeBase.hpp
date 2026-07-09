#pragma once

#include "PhApi.hpp"
#include "PhVectorStore.hpp"
#include <string>
#include <vector>

class PhAiProvider;

// A retrieval knowledge base for RAG: embeds text through an embedding-capable
// provider and stores it for similarity search. This is the bridge that turns a
// provider's embed() plus a PhVectorStore into a retriever an agent can query
// (add documents -> retrieve nearest for a query -> feed into the prompt). The
// embedder is independent of the completion provider, so retrieval can use a
// local embedding model while generation uses another. Not thread-safe.
class PH_API PhKnowledgeBase {
private:
  PhAiProvider *_embedder = nullptr;
  PhVectorStore _store;

public:
  explicit PhKnowledgeBase(PhAiProvider *embedder = nullptr);

  void setEmbedder(PhAiProvider *embedder);
  bool hasEmbedder() const;

  // Embed text and store it under id. Returns false when there is no embedder
  // or the embedding comes back empty.
  bool addText(const std::string &id, const std::string &text);

  void clear();
  size_t size() const;

  // Embed the query and return the top-k most similar stored texts, highest
  // similarity first. Empty when there is no embedder or query.
  std::vector<PhVectorMatch> retrieve(const std::string &query, size_t k);
};
