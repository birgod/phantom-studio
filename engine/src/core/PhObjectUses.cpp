#include "core/PhObjectUses.hpp"

#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariantCast.hpp"

#include <algorithm>
#include <exception>
#include <map>
#include <set>
#include <string>

namespace {

using Held = std::vector<std::shared_ptr<PhObject>>;

// A property this object uses shared objects through: writable, a reference or
// a container of them, and not one that only names its resource.
bool usesThrough(const PhPropertyInfo &property) {
  if (property.getName().empty() || property.isReadOnly())
    return false;
  if (property.hasMetadata(PhMeta::NoClaim))
    return false;
  return property.hasMetadata(PhMeta::RefType) ||
         property.hasMetadata(PhMeta::RefElement);
}

void collect(PhTypeInfo *type, std::set<std::string> &names) {
  if (!type)
    return;
  for (size_t i = 0; i < type->getPropertyCount(); ++i)
    if (const PhPropertyInfo *property = type->getPropertyAt(i);
        property && usesThrough(*property))
      names.insert(property->getName());
  for (size_t i = 0; i < type->getBaseClassCount(); ++i)
    if (const PhBaseClassInfo *base = type->getBaseClassAt(i))
      collect(base->getType(), names);
}

// What a reference property says it holds: the target of a reference, the
// element of a container of them.
PhTypeInfo *declaredTarget(const PhObject &owner, const std::string &name) {
  PhTypeInfo *type = owner.getTypeInfo();
  void *adjusted = nullptr;
  PhPropertyInfo *property =
      type ? type->findProperty(name, const_cast<PhObject *>(&owner), &adjusted)
           : nullptr;
  if (!property)
    return nullptr;
  if (property->hasMetadata(PhMeta::RefType))
    return property->getType();
  return PhTypeRegistry::getTypeByName(
      property->getMetadata(PhMeta::RefElement).toString());
}

void addShared(const PhVariant &value, PhTypeInfo *declared, Held &out) {
  // A node reference arrives as a borrowed pointer and is not shared; nor is
  // anything that is not held by references.
  if (auto object = PhVariantCast::to<PhObject>(value)) {
    if (object->isHeldByReferences())
      out.push_back(std::move(object));
    return;
  }
  // The object's own class need not be reflected (a subclass made for one
  // purpose, a test's stand-in). What the property holds is a pointer of the
  // type it declares, so that is what the cast starts from.
  static PhTypeInfo *const objectType = PhTypeRegistry::getType<PhObject>();
  std::shared_ptr<void> held = value.getObjectRef();
  if (!held || !declared || !objectType || !declared->isDerivedFrom(objectType))
    return;
  if (void *adjusted = declared->castTo(held.get(), objectType)) {
    auto *object = static_cast<PhObject *>(adjusted);
    if (object->isHeldByReferences())
      out.push_back(std::shared_ptr<PhObject>(held, object));
  }
}

// The shared objects a property holds now: one, or each element of a container.
Held read(const PhObject &owner, const std::string &name) {
  Held out;
  PhTypeInfo *declared = declaredTarget(owner, name);
  PhVariant value;
  try {
    value = owner.getProperty(name);
  } catch (const std::exception &e) {
    PH_LOG_WARN("{}: could not read '{}' to use what it holds: {}",
                owner.getTypeName(), name, e.what());
    return out;
  }
  PhTypeInfo *type = value.isObjectRef()
                         ? PhTypeRegistry::getType(&value.getTypeInfo())
                         : nullptr;
  if (!type || !type->isContainer()) {
    addShared(value, declared, out);
    return out;
  }
  void *container = value.getObjectRef().get();
  PhContainerInfo *info = type->getContainerInfo();
  if (!container || !info)
    return out;
  if (info->getType() == PhContainerType::Associative) {
    for (const PhVariant &key : info->getKeys(container))
      addShared(info->getValue(container, key), declared, out);
  } else {
    for (size_t i = 0, n = info->getSize(container); i < n; ++i)
      addShared(info->getAt(container, i), declared, out);
  }
  return out;
}

// Using a resource runs its own onEnable (and loads it), which can fail. One
// that would not come up is not held, so it is not let go either.
Held useAll(Held objects, const PhObject &owner) {
  Held used;
  used.reserve(objects.size());
  for (auto &object : objects) {
    try {
      object->beginUse();
      used.push_back(std::move(object));
    } catch (const std::exception &e) {
      PH_LOG_ERROR("{}: '{}' did not come up: {}", owner.getTypeName(),
                   object->getName(), e.what());
    }
  }
  return used;
}

void endAll(const Held &objects) {
  for (auto it = objects.rbegin(); it != objects.rend(); ++it)
    (*it)->endUse();
}

// "materials[2]" and "materials.x" are still changes to "materials".
std::string propertyOf(const std::string &path) {
  return path.substr(0, path.find_first_of(".["));
}

} // namespace

struct PhObjectUses::Impl {
  // Watched (made from a raw pointer, so a shared owner is not kept alive by
  // its own uses), and followed when the object is moved.
  PhRef<PhObject> owner;
  bool active = false;
  PhObject::PropertyChangeConnectionId connection = 0;
  std::map<std::string, Held> held;

  explicit Impl(PhObject &owner) : owner(&owner) {}

  void refresh(const std::string &name) {
    PhObject *object = owner.get();
    if (!object)
      return;
    Held next = useAll(read(*object, name), *object);
    Held previous = std::move(held[name]);
    held[name] = std::move(next);
    endAll(previous);
  }

  // Every property again: which ones there are can change with the class
  // (a script reload), so they are found anew.
  void refreshAll() {
    PhObject *object = owner.get();
    if (!object)
      return;
    std::set<std::string> names;
    collect(object->getTypeInfo(), names);
    for (auto it = held.begin(); it != held.end();) {
      if (names.contains(it->first)) {
        ++it;
        continue;
      }
      Held gone = std::move(it->second);
      it = held.erase(it);
      endAll(gone);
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
    if (std::string name = propertyOf(event.propertyPath); held.contains(name))
      refresh(name);
  }

  void release() {
    for (auto &[_, objects] : held)
      endAll(objects);
    held.clear();
  }
};

PhObjectUses::PhObjectUses(PhObject &owner)
    : _impl(std::make_shared<Impl>(owner)) {}

PhObjectUses::~PhObjectUses() {
  if (PhObject *object = _impl->owner.get(); object && _impl->connection)
    object->disconnectPropertyChanged(_impl->connection);
  _impl->release();
}

void PhObjectUses::setActive(bool active) {
  if (_impl->active == active)
    return;
  _impl->active = active;
  PhObject *object = _impl->owner.get();
  if (active) {
    // Weak: a callback the object outlives (its references were cut before it
    // went) finds nothing and does nothing.
    if (object)
      _impl->connection =
          object->onPropertyChanged([weak = std::weak_ptr<Impl>(_impl)](
                                        const PhPropertyChangeEvent &event) {
            if (auto impl = weak.lock())
              impl->changed(event);
          });
    _impl->refreshAll();
  } else {
    if (object)
      object->disconnectPropertyChanged(_impl->connection);
    _impl->connection = 0;
    _impl->release();
  }
}

bool PhObjectUses::isActive() const { return _impl->active; }

std::vector<std::shared_ptr<PhObject>> PhObjectUses::claimed() const {
  std::vector<std::shared_ptr<PhObject>> out;
  for (const auto &[_, objects] : _impl->held)
    out.insert(out.end(), objects.begin(), objects.end());
  return out;
}
