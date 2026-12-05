#include "resource/ai/PhKnowledgeBaseResource.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhEmbedder.hpp"
#include "ai/PhKnowledgeBase.hpp"
#include "ai/PhMemoryVectorIndex.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/database/PhDatabaseResource.hpp"

struct PhKnowledgeBaseResource::Impl {
  std::string path;
  std::string provider; // "" -> first embedding-capable provider
  PhRef<PhDatabaseResource> database;
  std::string table = "knowledge";
  PhKnowledgeBase knowledge;
  bool loaded = false;

  // The file's records in memory, or the database's table.
  void useIndex() {
    if (const auto db = database.shared()) {
      knowledge.setIndex(std::make_unique<PhDatabaseVectorIndex>(db, table));
      return;
    }
    knowledge.setIndex(std::make_unique<PhMemoryVectorIndex>());
    if (!path.empty())
      knowledge.load(path); // absent file -> empty base
  }
};

PhRef<PhDatabaseResource> PhKnowledgeBaseResource::database() const {
  return _impl->database.shared();
}
void PhKnowledgeBaseResource::setDatabase(PhRef<PhDatabaseResource> database) {
  if (_impl->database.shared() == database.shared())
    return;
  _impl->database = database.shared();
  if (_impl->loaded)
    _impl->useIndex();
  markDirty();
  notifyPropertyChanged("database");
}

const std::string &PhKnowledgeBaseResource::table() const {
  return _impl->table;
}
void PhKnowledgeBaseResource::setTable(const std::string &table) {
  if (_impl->table == table)
    return;
  _impl->table = table;
  if (_impl->loaded)
    _impl->useIndex();
  markDirty();
  notifyPropertyChanged("table");
}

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
  _impl->useIndex();
  _impl->loaded = true;
}

// Not clear(): with a database that would empty its table.
void PhKnowledgeBaseResource::onUnload() {
  _impl->loaded = false;
  _impl->knowledge.setIndex(std::make_unique<PhMemoryVectorIndex>());
}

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
      .meta(PhMeta::ProviderKind, "ai")
      .property("database", &PhKnowledgeBaseResource::database,
                &PhKnowledgeBaseResource::setDatabase)
      .meta(PhMeta::Description,
            "Keep the records in a table of this Database asset rather than "
            "in the file: searched by the database (pgvector, MariaDB, "
            "DuckDB, SQLite) and shared with whatever else uses it.")
      .property(
          "table", [](const PhKnowledgeBaseResource &r) { return r.table(); },
          [](PhKnowledgeBaseResource &r, const std::string &v) {
            r.setTable(v);
          })
      .meta(PhMeta::Description,
            "The table the records are kept in, with a database: (id, "
            "content, embedding), made when the first is added.");
}
