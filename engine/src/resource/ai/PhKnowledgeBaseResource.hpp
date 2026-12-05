#pragma once

#include "ai/PhVectorIndex.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhKnowledgeBase;
class PhDatabaseResource;

// Asset wrapper for a RAG knowledge base. Backed by a persisted vector index
// file (the asset source); on load it deserializes the index so retrieval works
// without re-embedding. The embedding provider is resolved from PhAiServer by
// the reflected "provider" name (empty = first embedding-capable). Authoring
// builds the corpus with addDocument() and writes it back with save(); the
// concrete provider SDK stays in a plugin.
//
// With a `database`, the records live in its `table` instead of the file
// (PhDatabaseVectorIndex): written as they are added, searched by the
// database, shared with whatever else uses that table.
class PH_API PhKnowledgeBaseResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhKnowledgeBaseResource();
  ~PhKnowledgeBaseResource() override;

  // Asset source (the persisted index file). Loaded lazily in onLoad().
  bool loadSource(const std::string &path) override;

  // Embedding provider name ("" = first embedding-capable provider).
  const std::string &provider() const;
  void setProvider(const std::string &provider);

  PhRef<PhDatabaseResource> database() const;
  void setDatabase(PhRef<PhDatabaseResource> database);
  const std::string &table() const;
  void setTable(const std::string &table);

  // Embed text and add it to the index. False when no embedder is available or
  // the embedding is empty.
  bool addDocument(const std::string &id, const std::string &text);

  // Embed the query and return the top-k nearest documents.
  std::vector<PhVectorMatch> retrieve(const std::string &query, size_t k);

  size_t documentCount() const;

  // Persist the index back to the source path (or an explicit path).
  bool save() const;
  bool saveAs(const std::string &path) const;

  // Direct access for consumers (e.g. nodes) that want the knowledge base.
  PhKnowledgeBase *knowledgeBase() const;

protected:
  void onLoad() override;
  void onUnload() override;
};
