#include "ai/PhKnowledgeBase.hpp"

#include "ai/PhEmbedder.hpp"
#include "ai/PhMemoryVectorIndex.hpp"

PhKnowledgeBase::PhKnowledgeBase(std::shared_ptr<PhEmbedder> embedder)
    : _embedder(std::move(embedder)),
      _index(std::make_unique<PhMemoryVectorIndex>()) {}

PhKnowledgeBase::~PhKnowledgeBase() = default;

void PhKnowledgeBase::setEmbedder(std::shared_ptr<PhEmbedder> embedder) {
  std::lock_guard lock(_mutex);
  _embedder = std::move(embedder);
}

std::shared_ptr<PhEmbedder> PhKnowledgeBase::embedder() const {
  std::lock_guard lock(_mutex);
  return _embedder;
}

bool PhKnowledgeBase::hasEmbedder() const { return embedder() != nullptr; }

void PhKnowledgeBase::setIndex(std::unique_ptr<PhVectorIndex> index) {
  if (!index)
    return;
  std::lock_guard lock(_mutex);
  _index = std::move(index);
}

bool PhKnowledgeBase::addText(const std::string &id, const std::string &text) {
  const auto embedder = this->embedder();
  if (!embedder)
    return false;
  std::vector<float> vector = embedder->embed(text);
  if (vector.empty())
    return false;
  add(id, text, std::move(vector));
  return true;
}

void PhKnowledgeBase::add(std::string id, std::string text,
                          std::vector<float> vector) {
  std::lock_guard lock(_mutex);
  _index->add(std::move(id), std::move(text), std::move(vector));
}

void PhKnowledgeBase::removePrefix(std::string_view prefix) {
  std::lock_guard lock(_mutex);
  _index->removePrefix(prefix);
}

std::vector<std::string> PhKnowledgeBase::ids() const {
  std::lock_guard lock(_mutex);
  return _index->ids();
}

void PhKnowledgeBase::clear() {
  std::lock_guard lock(_mutex);
  _index->clear();
}

size_t PhKnowledgeBase::size() const {
  std::lock_guard lock(_mutex);
  return _index->size();
}

std::vector<PhVectorMatch> PhKnowledgeBase::retrieve(const std::string &query,
                                                     size_t k) {
  const auto embedder = this->embedder();
  if (!embedder || query.empty() || k == 0)
    return {};
  const std::vector<float> vector = embedder->embed(query);
  if (vector.empty())
    return {};
  std::lock_guard lock(_mutex);
  return _index->search(vector, k);
}

bool PhKnowledgeBase::save(const std::string &path) const {
  std::lock_guard lock(_mutex);
  return _index->save(path);
}

bool PhKnowledgeBase::load(const std::string &path) {
  std::lock_guard lock(_mutex);
  return _index->load(path);
}

std::string phKnowledgeSource(std::string_view id) {
  const size_t hash = id.rfind('#');
  if (hash == std::string_view::npos)
    return std::string(id);
  std::string_view source = id.substr(0, hash);
  // A fingerprint is 16 hex digits after the last @.
  const size_t at = source.rfind('@');
  if (at != std::string_view::npos && source.size() - at == 17 &&
      source.substr(at + 1).find_first_not_of("0123456789abcdef") ==
          std::string_view::npos)
    source = source.substr(0, at);
  return std::string(source);
}
