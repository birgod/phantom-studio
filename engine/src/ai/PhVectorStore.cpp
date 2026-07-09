#include "PhVectorStore.hpp"
#include <algorithm>
#include <cmath>

namespace {

float cosine(const std::vector<float> &a, const std::vector<float> &b) {
  if (a.size() != b.size() || a.empty())
    return 0.0f;
  double dot = 0.0, na = 0.0, nb = 0.0;
  for (size_t i = 0; i < a.size(); ++i) {
    dot += static_cast<double>(a[i]) * b[i];
    na += static_cast<double>(a[i]) * a[i];
    nb += static_cast<double>(b[i]) * b[i];
  }
  const double denom = std::sqrt(na) * std::sqrt(nb);
  return denom > 0.0 ? static_cast<float>(dot / denom) : 0.0f;
}

} // namespace

void PhVectorStore::add(std::string id, std::string text,
                        std::vector<float> vector) {
  _records.push_back({std::move(id), std::move(text), std::move(vector)});
}

void PhVectorStore::clear() { _records.clear(); }

std::vector<PhVectorMatch> PhVectorStore::search(const std::vector<float> &query,
                                                 size_t k) const {
  std::vector<PhVectorMatch> matches;
  if (query.empty() || k == 0)
    return matches;
  matches.reserve(_records.size());
  for (const auto &r : _records) {
    if (r.vector.size() != query.size())
      continue;
    matches.push_back({r.id, r.text, cosine(query, r.vector)});
  }
  const size_t kn = std::min(k, matches.size());
  std::partial_sort(
      matches.begin(), matches.begin() + kn, matches.end(),
      [](const PhVectorMatch &a, const PhVectorMatch &b) {
        return a.score > b.score;
      });
  matches.resize(kn);
  return matches;
}
