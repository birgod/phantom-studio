#include "core/PhObjectLeases.hpp"

#include "core/PhLease.hpp"
#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhRef.hpp"
#include "core/PhSharedObject.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariantCast.hpp"

#include <algorithm>
#include <exception>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace {

using Shared = std::vector<std::shared_ptr<PhSharedObject>>;
using Leases = std::vector<PhLease<PhSharedObject>>;

// A property this object uses shared objects through: writable, a reference or
// a container of them, and not one that only names its resource.
bool usesThrough(const PhPropertyInfo &property) {
  if (property.name().empty() || property.isReadOnly())
    return false;
  if (property.meta(PhMeta::NoLease))
    return false;
  return property.refType() || property.elementRefType();
}

void collect(const PhTypeInfo *type, std::set<std::string> &names) {
  if (!type)
    return;
  for (const PhTypeInfo *each : type->lineage())
    for (const PhPropertyInfo &property : each->properties())
      if (usesThrough(property))
        names.insert(property.name());
}

// What a reference property says it holds: the target of a reference, the
// element of a container of them.
PhTypeInfo *declaredTarget(const PhObject &owner, const std::string &name) {
  PhTypeInfo *type = owner.typeInfo();
  void *adjusted = nullptr;
  PhPropertyInfo *property =
      type ? type->resolveProperty(name, const_cast<PhObject *>(&owner),
                                   &adjusted)
           : nullptr;
  if (!property)
    return nullptr;
  if (PhTypeInfo *referred = property->refType())
    return referred;
  return property->elementRefType();
}

void addShared(const PhVariant &value, PhTypeInfo *declared, Shared &out) {
  if (const auto [pointer, owner] =
          PhVariantCast::toObject(value, typeid(PhObject));
      owner) {
    if (auto *shared =
            dynamic_cast<PhSharedObject *>(static_cast<PhObject *>(pointer)))
      out.push_back(std::shared_ptr<PhSharedObject>(owner, shared));
    return;
  }
  // The object's own class need not be reflected (a subclass made for one
  // purpose, a test's stand-in). What the property holds is a pointer of the
  // type it declares, so that is what the cast starts from.
  static PhTypeInfo *const objectType = PhTypeRegistry::getType<PhObject>();
  std::shared_ptr<void> held = value.objectRef();
  if (!declared)
    return;
  if (void *adjusted = declared->castTo(held.get(), objectType))
    if (auto *shared =
            dynamic_cast<PhSharedObject *>(static_cast<PhObject *>(adjusted)))
      out.push_back(std::shared_ptr<PhSharedObject>(held, shared));
}

// The shared objects a property holds now: one, or each element of a container.
Shared read(const PhObject &owner, const std::string &name) {
  Shared out;
  PhTypeInfo *declared = declaredTarget(owner, name);
  PhVariant value;
  try {
    value = owner.getProperty(name);
  } catch (const std::exception &e) {
    PH_LOG_WARN("{}: could not read '{}' to use what it holds: {}",
                owner.typeName(), name, e.what());
    return out;
  }
  PhTypeInfo *type = value.isObjectRef()
                         ? PhTypeRegistry::findType(&value.typeInfo())
                         : nullptr;
  if (!type || !type->isContainer()) {
    addShared(value, declared, out);
    return out;
  }
  void *container = value.objectRef().get();
  PhContainerInfo *info = type->containerInfo();
  if (!container || !info)
    return out;
  if (info->type() == PhContainerType::Associative) {
    for (const PhVariant &key : info->getKeys(container))
      addShared(info->getValue(container, key), declared, out);
  } else {
    for (size_t i = 0, n = info->getSize(container); i < n; ++i)
      addShared(info->getAt(container, i), declared, out);
  }
  return out;
}

// Using a resource runs its own onEnable (and loads it), which can fail; the
// others are used all the same.
Leases leaseAll(const Shared &objects, const PhObject &owner) {
  Leases leases;
  leases.reserve(objects.size());
  for (const auto &object : objects) {
    try {
      leases.emplace_back(object);
    } catch (const std::exception &e) {
      PH_LOG_ERROR("{}: '{}' did not come up: {}", owner.typeName(),
                   object->name(), e.what());
    }
  }
  return leases;
}

// The last one taken first.
void letGo(Leases leases) {
  while (!leases.empty())
    leases.pop_back();
}

// "materials[2]" and "materials.x" are still changes to "materials".
std::string_view propertyOf(std::string_view path) {
  return path.substr(0, path.find_first_of(".["));
}

} // namespace

struct PhObjectLeases::Impl {
  // Watched (made from a raw pointer, so a shared owner is not kept alive by
  // its own uses), and followed when the object is moved.
  PhRef<PhObject> owner;
  bool active = false;
  PhSignal<PhPropertyChangeEvent>::ConnectionId connection = 0;
  std::map<std::string, Leases, std::less<>> held;

  explicit Impl(PhObject &owner) : owner(&owner) {}

  void refresh(const std::string &name) {
    PhObject *object = owner.get();
    if (!object)
      return;
    const Shared used = read(*object, name);
    if (const PhPropertyInfo *property =
            object->typeInfo()->resolveProperty(name, nullptr, nullptr))
      for (const auto &shared : used)
        shared->usedThrough(*property);
    Leases next = leaseAll(used, *object);
    letGo(std::exchange(held[name], std::move(next)));
  }

  // Every property again: which ones there are can change with the class
  // (a script reload), so they are found anew.
  void refreshAll() {
    PhObject *object = owner.get();
    if (!object)
      return;
    std::set<std::string> names;
    collect(object->typeInfo(), names);
    for (auto it = held.begin(); it != held.end();) {
      if (names.contains(it->first)) {
        ++it;
        continue;
      }
      Leases gone = std::move(it->second);
      it = held.erase(it);
      letGo(std::move(gone));
    }
    for (const std::string &name : names)
      refresh(name);
  }

  void changed(const PhPropertyChangeEvent &event) {
    if (!active)
      return;
    if (event.propertyPath.empty()) {
      refreshAll();
      return;
    }
    if (const auto it = held.find(propertyOf(event.propertyPath));
        it != held.end())
      refresh(std::string(it->first));
  }

  static void listen(const std::shared_ptr<Impl> &impl) {
    PhObject *object = impl->owner.get();
    if (!object || impl->connection)
      return;
    // Weak: a callback the object outlives (its references were cut before it
    // went) finds nothing and does nothing.
    impl->connection = object->propertyChanged().connect(
        [weak = std::weak_ptr<Impl>(impl)](const PhPropertyChangeEvent &event) {
          if (auto impl = weak.lock())
            impl->changed(event);
        });
  }
  void stopListening() {
    if (PhObject *object = owner.get(); object && connection)
      object->propertyChanged().disconnect(connection);
    connection = 0;
  }

  void release() {
    for (auto &[_, leases] : held)
      letGo(std::move(leases));
    held.clear();
  }
};

PhObjectLeases::PhObjectLeases(PhObject &owner)
    : _impl(std::make_shared<Impl>(owner)) {}

PhObjectLeases::~PhObjectLeases() {
  _impl->stopListening();
  _impl->release();
}

void PhObjectLeases::setActive(bool active) {
  if (_impl->active == active)
    return;
  _impl->active = active;
  if (!active) {
    _impl->stopListening();
    _impl->release();
    return;
  }
  Impl::listen(_impl);
  _impl->refreshAll();
  if (const PhObject *object = _impl->owner.get();
      object && !object->script() && _impl->held.empty())
    _impl->stopListening();
}

void PhObjectLeases::onScriptGiven() {
  if (_impl->active)
    Impl::listen(_impl);
}

bool PhObjectLeases::isActive() const { return _impl->active; }

std::vector<std::shared_ptr<PhSharedObject>> PhObjectLeases::leased() const {
  std::vector<std::shared_ptr<PhSharedObject>> out;
  for (const auto &[_, leases] : _impl->held)
    for (const auto &lease : leases)
      out.push_back(lease.shared());
  return out;
}
