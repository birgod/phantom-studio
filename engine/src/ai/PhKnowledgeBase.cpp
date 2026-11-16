#include "ai/PhKnowledgeBase.hpp"

#include "ai/PhEmbedder.hpp"
#include "ai/PhMemoryVectorIndex.hpp"

PhKnowledgeBase::PhKnowledgeBase(std::shared_ptr<PhEmbedder> embedder)
    : _embedder(std::move(embedder)),
      _index(std::make_unique<PhMemoryVectorIndex>()) {}

PhKnowledgeBase::~PhKnowledgeBase() = default;

void PhKnowledgeBase::setEmbedder(std::shared_ptr<PhEmbedder> embedder) {
  _embedder = std::move(embedder);
}

bool PhKnowledgeBase::hasEmbedder() const { return _embedder != nullptr; }

void PhKnowledgeBase::setIndex(std::unique_ptr<PhVectorIndex> index) {
  if (index)
    _index = std::move(index);
}

bool PhKnowledgeBase::addText(const std::string &id, const std::string &text) {
  if (!_embedder)
    return false;
  std::vector<float> vector = _embedder->embed(text);
  if (vector.empty())
    return false;
  _index->add(id, text, std::move(vector));
  return true;
}

void PhKnowledgeBase::clear() { _index->clear(); }

size_t PhKnowledgeBase::size() const { return _index->size(); }

std::vector<PhVectorMatch> PhKnowledgeBase::retrieve(const std::string &query,
                                                     size_t k) {
  if (!_embedder || query.empty() || k == 0)
    return {};
  const std::vector<float> vector = _embedder->embed(query);
  if (vector.empty())
    return {};
  return _index->search(vector, k);
}

bool PhKnowledgeBase::save(const std::string &path) const {
  return _index->save(path);
}

bool PhKnowledgeBase::load(const std::string &path) {
  return _index->load(path);
}
