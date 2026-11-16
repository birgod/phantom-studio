#pragma once

#include "ai/PhVectorIndex.hpp"

// In-memory brute-force vector index: the builtin PhVectorIndex. Holds records
// in a flat vector and scans them all on search. save()/load() serialize to a
// compact binary file. Good up to moderate corpus sizes; swap in a
// database-backed PhVectorIndex plugin when brute force stops scaling.
class PH_API PhMemoryVectorIndex : public PhVectorIndex {
private:
  struct Record {
    std::string id;
    std::string text;
    std::vector<float> vector;
  };
  std::vector<Record> _records;

public:
  void add(std::string id, std::string text,
           std::vector<float> vector) override;
  std::vector<PhVectorMatch> search(const std::vector<float> &query,
                                    size_t k) const override;
  void clear() override;
  size_t size() const override { return _records.size(); }

  bool save(const std::string &path) const override;
  bool load(const std::string &path) override;
};
