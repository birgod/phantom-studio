#pragma once

#include "PhApi.hpp"
#include <string>
#include <vector>

// One retrieval hit: the stored record plus its cosine similarity to the query.
struct PhVectorMatch {
  std::string id;
  std::string text;
  float score = 0.0f;
};

// In-memory vector store for retrieval / RAG: holds text records with their
// embedding vectors and returns the top-k most similar to a query vector by
// cosine similarity. This is the retrieval foundation (embed docs -> add ->
// query embed -> search -> feed hits into a prompt); a persistent backing store
// comes later. Not thread-safe; guard externally if shared.
class PH_API PhVectorStore {
private:
  struct Record {
    std::string id;
    std::string text;
    std::vector<float> vector;
  };
  std::vector<Record> _records;

public:
  void add(std::string id, std::string text, std::vector<float> vector);
  void clear();
  size_t size() const { return _records.size(); }

  // Top-k by cosine similarity, highest first. Records whose dimension differs
  // from the query are skipped.
  std::vector<PhVectorMatch> search(const std::vector<float> &query,
                                    size_t k) const;
};
