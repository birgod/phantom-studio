#include "resource/ai/PhKnowledgeBaseResource.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhEmbedder.hpp"
#include "ai/PhKnowledgeBase.hpp"
#include "reflection/PhReflection.hpp"

struct PhKnowledgeBaseResource::Impl {
  std::string path;
  std::string provider; // "" -> first embedding-capable provider
  PhKnowledgeBase knowledge;
};

PhKnowledgeBaseResource::PhKnowledgeBaseResource()
    : _impl(std::make_unique<Impl>()) {}
PhKnowledgeBaseResource::~PhKnowledgeBaseResource() = default;

bool PhKnowledgeBaseResource::loadSource(const std::string &path) {
  _impl->path = path;
  return true;
}

const std::string &PhKnowledgeBaseResource::provider() const {
  return _impl->provider;
}
void PhKnowledgeBaseResource::setProvider(const std::string &provider) {
  if (_impl->provider == provider)
    return;
  _impl->provider = provider;
  _impl->knowledge.setEmbedder(nullptr); // re-resolve on next use
  markDirty();
  notifyPropertyChanged("provider");
}

namespace {

// Resolve and attach an embedder from PhAiServer if the base does not have one.
void ensureEmbedder(PhKnowledgeBase &kb, const std::string &providerName) {
  if (kb.hasEmbedder())
    return;
  auto *server = PhEngine::getInstance().findSubsystem<PhAiServer>();
  if (!server)
    return;
  if (auto embedder = phResolveEmbedder(*server, providerName))
    kb.setEmbedder(std::move(embedder));
}

} // namespace

bool PhKnowledgeBaseResource::addDocument(const std::string &id,
                                          const std::string &text) {
  ensureEmbedder(_impl->knowledge, _impl->provider);
  if (_impl->knowledge.addText(id, text)) {
    markDirty();
    return true;
  }
  return false;
}

std::vector<PhVectorMatch>
PhKnowledgeBaseResource::retrieve(const std::string &query, size_t k) {
  ensureEmbedder(_impl->knowledge, _impl->provider);
  return _impl->knowledge.retrieve(query, k);
}

size_t PhKnowledgeBaseResource::documentCount() const {
  return _impl->knowledge.size();
}

bool PhKnowledgeBaseResource::save() const {
  return _impl->path.empty() ? false : _impl->knowledge.save(_impl->path);
}
bool PhKnowledgeBaseResource::saveAs(const std::string &path) const {
  return _impl->knowledge.save(path);
}

PhKnowledgeBase *PhKnowledgeBaseResource::knowledgeBase() const {
  return &_impl->knowledge;
}

void PhKnowledgeBaseResource::onLoad() {
  ensureEmbedder(_impl->knowledge, _impl->provider);
  if (!_impl->path.empty())
    _impl->knowledge.load(_impl->path); // absent file -> empty base
}

void PhKnowledgeBaseResource::onUnload() { _impl->knowledge.clear(); }

PH_REGISTRATION {
  PhType<PhKnowledgeBaseResource>("KnowledgeBaseResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "AI")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Extensions, "phkb")
      .property(
          "provider",
          [](const PhKnowledgeBaseResource &r) { return r.provider(); },
          [](PhKnowledgeBaseResource &r, const std::string &v) {
            r.setProvider(v);
          })
      .meta(PhMeta::ProviderKind, "ai");
}
