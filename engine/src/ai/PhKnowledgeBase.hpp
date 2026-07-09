#pragma once

#include "PhApi.hpp"
#include "PhVectorIndex.hpp"
#include <memory>
#include <string>
#include <vector>

class PhAiProvider;

// A retrieval knowledge base for RAG: embeds text through an embedding-capable
// provider and stores it in a PhVectorIndex for similarity search. This is the
// bridge that turns a provider's embed() plus a vector index into a retriever an
// agent can query (add documents -> retrieve nearest for a query -> feed into
// the prompt). The embedder is independent of the completion provider, so
// retrieval can use a local embedding model while generation uses another. The
// index defaults to the in-memory builtin; inject another (e.g. a database
// backend) with setIndex(). Persist / restore via save() / load(). Not
// thread-safe.
class PH_API PhKnowledgeBase {
private:
  PhAiProvider *_embedder = nullptr;
  std::unique_ptr<PhVectorIndex> _index;

public:
  explicit PhKnowledgeBase(PhAiProvider *embedder = nullptr);
  ~PhKnowledgeBase();

  PhKnowledgeBase(const PhKnowledgeBase &) = delete;
  PhKnowledgeBase &operator=(const PhKnowledgeBase &) = delete;

  void setEmbedder(PhAiProvider *embedder);
  bool hasEmbedder() const;

  // Replace the backing index (e.g. with a database-backed one). Never null:
  // a null argument is ignored.
  void setIndex(std::unique_ptr<PhVectorIndex> index);

  // Embed text and store it under id. Returns false when there is no embedder
  // or the embedding comes back empty.
  bool addText(const std::string &id, const std::string &text);

  void clear();
  size_t size() const;

  // Embed the query and return the top-k most similar stored texts, highest
  // similarity first. Empty when there is no embedder or query.
  std::vector<PhVectorMatch> retrieve(const std::string &query, size_t k);

  // Persist / restore the underlying index.
  bool save(const std::string &path) const;
  bool load(const std::string &path);
};
