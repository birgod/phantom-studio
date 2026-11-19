#include "resource/PhResourceContainer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"

#include <unordered_map>

struct PhResourceContainer::Impl {
  std::vector<Entry> entries;
  std::unordered_map<std::string, size_t> indexById;
};

PhResourceContainer::PhResourceContainer() : _impl(std::make_unique<Impl>()) {}

PhResourceContainer::~PhResourceContainer() = default;

bool PhResourceContainer::addResource(const std::string &id,
                                      const std::string &name,
                                      const std::string &typeName,
                                      std::shared_ptr<PhResource> resource) {
  if (id.empty() || !resource) {
    return false;
  }
  // The entry's name is the resource's own name: every reference field and
  // the property panel read the object, and fall back to its id
  // ("<container>#mat:materials/0") when it has none.
  if (!name.empty())
    resource->setName(name);

  auto found = _impl->indexById.find(id);
  if (found != _impl->indexById.end()) {
    Entry &entry = _impl->entries[found->second];
    entry.name = name;
    entry.typeName = typeName;
    entry.resource = std::move(resource);
    markDirty();
    incrementVersion();
    return true;
  }

  const size_t index = _impl->entries.size();
  _impl->entries.push_back({id, name, typeName, std::move(resource)});
  _impl->indexById.emplace(id, index);
  markDirty();
  incrementVersion();
  return true;
}

std::shared_ptr<PhResource>
PhResourceContainer::getResource(const std::string &id) const {
  const Entry *entry = getResourceEntry(id);
  return entry ? entry->resource : nullptr;
}

const PhResourceContainer::Entry *
PhResourceContainer::getResourceEntry(const std::string &id) const {
  auto found = _impl->indexById.find(id);
  if (found == _impl->indexById.end()) {
    return nullptr;
  }
  return &_impl->entries[found->second];
}

const std::vector<PhResourceContainer::Entry> &
PhResourceContainer::getResourceEntries() const {
  return _impl->entries;
}

size_t PhResourceContainer::getResourceCount() const {
  return _impl->entries.size();
}

void PhResourceContainer::publishInto(PhResourceServer &rs) const {
  const std::string owner = getId();
  if (owner.empty())
    return;
  for (const auto &entry : _impl->entries) {
    if (!entry.resource)
      continue;
    const std::string gid = PhSubAsset::makeId(owner, entry.id);
    if (rs.isCreated(gid))
      continue;
    rs.createInternal(gid, [r = entry.resource]() { return r; });
  }
}

std::shared_ptr<PhResourceContainer>
PhResourceContainer::ownerOf(const PhResource &resource) {
  const std::string &id = resource.getId();
  if (!PhSubAsset::isSubAsset(id))
    return nullptr;
  auto *server = PhEngine::getInstance().findSubsystem<PhResourceServer>();
  return server ? std::dynamic_pointer_cast<PhResourceContainer>(
                      server->getById(PhSubAsset::ownerOf(id)))
                : nullptr;
}

void PhResourceContainer::clearResources() {
  if (_impl->entries.empty()) {
    return;
  }
  _impl->entries.clear();
  _impl->indexById.clear();
  markDirty();
  incrementVersion();
}

PH_REGISTRATION {
  PhType<PhResourceContainer::Entry>("ResourceEntry")
      .module("Resource")
      .constructor<>()
      .property("id", &PhResourceContainer::Entry::id)
      .property("name", &PhResourceContainer::Entry::name)
      .property("typeName", &PhResourceContainer::Entry::typeName);

  PhType<PhResourceContainer>("ResourceContainer")
      .module("Resource")
      .constructor<>()
      .base_class<PhResource>()
      .method("getResourceCount", &PhResourceContainer::getResourceCount)
      // Each by the global id a reference to it takes ("<container>#<local>"),
      // not the local one the container files it under.
      .readonly_property("resources",
                         [](const PhResourceContainer &container) {
                           auto entries = container.getResourceEntries();
                           for (auto &entry : entries)
                             entry.id = PhSubAsset::makeId(container.getId(),
                                                           entry.id);
                           return entries;
                         })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true);
}
