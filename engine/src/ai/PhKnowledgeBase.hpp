#pragma once

#include "ai/PhVectorIndex.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

class PhEmbedder;

// A retrieval knowledge base for RAG: embeds text through a PhEmbedder and
// stores it in a PhVectorIndex for similarity search. This is the
// bridge that turns an embedder plus a vector index into a retriever an
// agent can query (add documents -> retrieve nearest for a query -> feed into
// the prompt). The embedder is independent of the chat model, so
// retrieval can use a local embedding model while generation uses another. The
// index defaults to the in-memory builtin; inject another (e.g. a database
// backend) with setIndex(). Persist / restore via save() / load(). Any
// thread: embedding happens outside the lock, so a long document being read
// does not hold up a search.
class PH_API PhKnowledgeBase {
private:
  mutable std::mutex _mutex;
  std::shared_ptr<PhEmbedder> _embedder;
  std::unique_ptr<PhVectorIndex> _index;

public:
  explicit PhKnowledgeBase(std::shared_ptr<PhEmbedder> embedder = nullptr);
  ~PhKnowledgeBase();

  PhKnowledgeBase(const PhKnowledgeBase &) = delete;
  PhKnowledgeBase &operator=(const PhKnowledgeBase &) = delete;

  void setEmbedder(std::shared_ptr<PhEmbedder> embedder);
  std::shared_ptr<PhEmbedder> embedder() const;
  bool hasEmbedder() const;

  // Replace the backing index (e.g. with a database-backed one). Never null:
  // a null argument is ignored.
  void setIndex(std::unique_ptr<PhVectorIndex> index);

  // Embed text and store it under id. Returns false when there is no embedder
  // or the embedding comes back empty.
  bool addText(const std::string &id, const std::string &text);
  // An embedding made already (by embedder()).
  void add(std::string id, std::string text, std::vector<float> vector);
  void removePrefix(std::string_view prefix);
  std::vector<std::string> ids() const;

  void clear();
  size_t size() const;

  // Embed the query and return the top-k most similar stored texts, highest
  // similarity first. Empty when there is no embedder or query.
  std::vector<PhVectorMatch> retrieve(const std::string &query, size_t k);

  // Persist / restore the underlying index.
  bool save(const std::string &path) const;
  bool load(const std::string &path);
};

// The document a record of a knowledge base is a piece of, by its id:
// "docs/a.md@<fingerprint>#3" and "subject#0" are pieces of "docs/a.md" and
// "subject". An id of neither shape is its own.
PH_API std::string phKnowledgeSource(std::string_view id);
