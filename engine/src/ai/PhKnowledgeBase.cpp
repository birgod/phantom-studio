#include "PhKnowledgeBase.hpp"
#include "PhAiProvider.hpp"

PhKnowledgeBase::PhKnowledgeBase(PhAiProvider *embedder) : _embedder(embedder) {}

void PhKnowledgeBase::setEmbedder(PhAiProvider *embedder) {
  _embedder = embedder;
}

bool PhKnowledgeBase::hasEmbedder() const { return _embedder != nullptr; }

bool PhKnowledgeBase::addText(const std::string &id, const std::string &text) {
  if (!_embedder)
    return false;
  std::vector<float> vector = _embedder->embed(text);
  if (vector.empty())
    return false;
  _store.add(id, text, std::move(vector));
  return true;
}

void PhKnowledgeBase::clear() { _store.clear(); }

size_t PhKnowledgeBase::size() const { return _store.size(); }

std::vector<PhVectorMatch> PhKnowledgeBase::retrieve(const std::string &query,
                                                     size_t k) {
  if (!_embedder || query.empty() || k == 0)
    return {};
  const std::vector<float> vector = _embedder->embed(query);
  if (vector.empty())
    return {};
  return _store.search(vector, k);
}
