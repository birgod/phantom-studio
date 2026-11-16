#include "resource/PhResourceUses.hpp"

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
#include "resource/PhResource.hpp"

#include <algorithm>
#include <exception>
#include <map>
#include <set>
#include <string>

namespace {

using Held = std::vector<std::shared_ptr<PhResource>>;

// A property this object uses resources through: writable, a reference or a
// container of them, and not one that only names its resource.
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

void addResource(const PhVariant &value, PhTypeInfo *declared, Held &out) {
  // A scene-object reference arrives as a borrowed pointer and is no resource;
  // so is anything that is not one.
  if (auto resource = PhVariantCast::to<PhResource>(value)) {
    out.push_back(std::move(resource));
    return;
  }
  // The object's own class need not be reflected (a subclass made for one
  // purpose, a test's stand-in). What the property holds is a pointer of the
  // type it declares, so that is what the cast starts from.
  static PhTypeInfo *const resourceType = PhTypeRegistry::getType<PhResource>();
  std::shared_ptr<void> object = value.getObjectRef();
  if (!object || !declared || !resourceType ||
      !declared->isDerivedFrom(resourceType))
    return;
  if (void *adjusted = declared->castTo(object.get(), resourceType))
    out.push_back(std::shared_ptr<PhResource>(
        object, static_cast<PhResource *>(adjusted)));
}

// The resources a property holds now: one, or each element of a container.
Held read(const PhObject &owner, const std::string &name) {
  Held out;
  PhTypeInfo *declared = declaredTarget(owner, name);
  PhVariant value;
  try {
    value = owner.getProperty(name);
  } catch (const std::exception &e) {
    PH_LOG_WARN("{}: could not read '{}' to claim its resources: {}",
                owner.getTypeName(), name, e.what());
    return out;
  }
  PhTypeInfo *type = value.isObjectRef()
                         ? PhTypeRegistry::getType(&value.getTypeInfo())
                         : nullptr;
  if (!type || !type->isContainer()) {
    addResource(value, declared, out);
    return out;
  }
  void *container = value.getObjectRef().get();
  PhContainerInfo *info = type->getContainerInfo();
  if (!container || !info)
    return out;
  if (info->getType() == PhContainerType::Associative) {
    for (const PhVariant &key : info->getKeys(container))
      addResource(info->getValue(container, key), declared, out);
  } else {
    for (size_t i = 0, n = info->getSize(container); i < n; ++i)
      addResource(info->getAt(container, i), declared, out);
  }
  return out;
}

// Enabling runs the resource's own onEnable (and loads it), which can fail. A
// resource that would not come up is not held, so it is not let go either.
Held enableAll(Held resources, const PhObject &owner) {
  Held enabled;
  enabled.reserve(resources.size());
  for (auto &resource : resources) {
    try {
      resource->enable();
      enabled.push_back(std::move(resource));
    } catch (const std::exception &e) {
      PH_LOG_ERROR("{}: '{}' did not come up: {}", owner.getTypeName(),
                   resource->getName(), e.what());
    }
  }
  return enabled;
}

void disableAll(const Held &resources) {
  for (auto it = resources.rbegin(); it != resources.rend(); ++it)
    (*it)->disable();
}

// "materials[2]" and "materials.x" are still changes to "materials".
std::string propertyOf(const std::string &path) {
  return path.substr(0, path.find_first_of(".["));
}

} // namespace

struct PhResourceUses::Impl {
  // Watched (made from a raw pointer, so a resource owner is not kept alive by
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
    Held next = enableAll(read(*object, name), *object);
    Held previous = std::move(held[name]);
    held[name] = std::move(next);
    disableAll(previous);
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
      disableAll(gone);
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
    for (auto &[_, resources] : held)
      disableAll(resources);
    held.clear();
  }
};

PhResourceUses::PhResourceUses(PhObject &owner)
    : _impl(std::make_shared<Impl>(owner)) {}

PhResourceUses::~PhResourceUses() {
  if (PhObject *object = _impl->owner.get(); object && _impl->connection)
    object->disconnectPropertyChanged(_impl->connection);
  _impl->release();
}

void PhResourceUses::setActive(bool active) {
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

bool PhResourceUses::isActive() const { return _impl->active; }

std::vector<std::shared_ptr<PhResource>> PhResourceUses::claimed() const {
  std::vector<std::shared_ptr<PhResource>> out;
  for (const auto &[_, resources] : _impl->held)
    out.insert(out.end(), resources.begin(), resources.end());
  return out;
}
