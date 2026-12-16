#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>
#include <vector>

// One retrieval hit: the stored record plus its cosine similarity to the query.
struct PhVectorMatch {
  std::string id;
  std::string text;
  float score = 0.0f;
};

// Abstract vector index for retrieval / RAG: stores text records with embedding
// vectors and returns the top-k most similar to a query by cosine similarity.
// The builtin PhMemoryVectorIndex is an in-memory brute-force implementation
// that serializes to a file; future database backends (sqlite-vec / qdrant /
// faiss) implement this same interface as plugins and are inherently persistent
// (save/load become no-ops). Not thread-safe; guard externally if shared.
class PH_API PhVectorIndex {
public:
  virtual ~PhVectorIndex() = default;

  // Replaces the record of that id, when there is one.
  virtual void add(std::string id, std::string text,
                   std::vector<float> vector) = 0;
  // Every record whose id starts with `prefix`: the pieces of one document.
  virtual void removePrefix(std::string_view prefix) = 0;
  // Of every record, in no order.
  virtual std::vector<std::string> ids() const = 0;

  // Top-k by cosine similarity, highest first. Records whose dimension differs
  // from the query are skipped.
  virtual std::vector<PhVectorMatch> search(const std::vector<float> &query,
                                            size_t k) const = 0;

  virtual void clear() = 0;
  virtual size_t size() const = 0;

  // Persist / restore. In-memory indexes serialize to a file; database-backed
  // indexes are already durable and override these to return true without work.
  // The default reports "not supported".
  virtual bool save(const std::string &path) const {
    (void)path;
    return false;
  }
  virtual bool load(const std::string &path) {
    (void)path;
    return false;
  }
};
