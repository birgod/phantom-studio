#include "serialization/PhReflectionArchive.hpp"

#include "animation/PhPreviewValues.hpp"
#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectMeta.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"
#include "serialization/PhAbsentValues.hpp"

#include <map>
#include <string>
#include <vector>

namespace {

// The PhObject `obj` is, seen as `type`; null when it is no PhObject.
PhObject *asObject(void *obj, const PhTypeInfo *type) {
  static PhTypeInfo *const root = PhTypeRegistry::getType<PhObject>();
  return obj && type && root ? static_cast<PhObject *>(type->castTo(obj, root))
                             : nullptr;
}

// No value, or a reference to no object.
bool isEmpty(const PhVariant &v) {
  if (!v.isValid() || v.isNull())
    return true;
  if (v.isObjectRef())
    return !v.objectRef();
  if (v.isRawRef())
    return !v.rawPtr();
  return false;
}

// An object of a type no loaded plugin registers, as a file holds one: what
// cannot be built until that plugin is on again, and must not be lost before.
bool isOfAnAbsentType(const PhArchive &value) {
  const PhArchive *type = value.find("__type");
  return type && type->isString() && !type->asString().empty() &&
         !PhTypeRegistry::findType(type->asString());
}

// A reference serializes as an id string, except when marked "owned":
// an owned sub-resource (e.g. a collider's collision shape) has no independent
// identity in the resource graph, so it is serialized inline like a value.
bool isReference(PhPropertyInfo *prop) {
  return prop && prop->refType() && !prop->meta(PhMeta::Owned);
}

// A list or an object of plain values: what JSON is as a value.
bool isStructured(const PhVariant &v) {
  return v.isObjectRef() && (v.getAs<std::map<std::string, PhVariant>>() ||
                             v.getAs<std::vector<PhVariant>>());
}

// Whether a list in this property is the value it was given, and not a
// container of the object's own to fill in.
bool holdsList(const PhPropertyInfo &prop) {
  return prop.holdsAnything() && !prop.elementRefType();
}

PhArchive valueToArchive(const PhVariant &v, PhPropertyInfo *prop,
                         const PhArchiveRefResolver *refs);

PhArchive containerToArchive(void *ptr, PhTypeInfo *containerType,
                             const PhArchiveRefResolver *refs) {
  auto *ci = containerType->containerInfo();
  if (ci->type() == PhContainerType::Associative) {
    PhArchive out = PhArchive::object();
    for (const auto &k : ci->getKeys(ptr))
      out[k.toString()] = valueToArchive(ci->getValue(ptr, k), nullptr, refs);
    return out;
  }
  PhArchive out = PhArchive::array();
  const size_t n = ci->getSize(ptr);
  for (size_t i = 0; i < n; ++i)
    out.push(valueToArchive(ci->getAt(ptr, i), nullptr, refs));
  return out;
}

PhArchive valueToArchive(const PhVariant &v, PhPropertyInfo *prop,
                         const PhArchiveRefResolver *refs) {
  if (!v.isValid() || v.isNull())
    return PhArchive{};

  if (prop) {
    if (holdsList(*prop) && isStructured(v))
      return PhArchive::fromVariant(v);
    PhTypeInfo *pt = prop->type();
    if (pt && pt->isEnum()) {
      if (auto *ei = pt->enumInfo())
        return PhArchive(ei->toString(v.toInteger()));
    }
    // References serialize as an id string, never inlined. A script's is one
    // already.
    if (isReference(prop)) {
      if (v.isString())
        return PhArchive(v.toString());
      std::string id = (refs && *refs) ? refs->idOf(v) : std::string{};
      return PhArchive(id);
    }
    // A container of references -> sequential: array of id strings;
    // associative: object mapping key -> id string.
    if (prop->elementRefType()) {
      void *ptr = v.isRawRef() ? v.rawPtr() : v.objectRef().get();
      PhTypeInfo *subType =
          ptr ? PhTypeRegistry::findType(&v.typeInfo()) : nullptr;
      // What the file holds for one element. A container of resources holds the
      // resources and the id is asked of the resolver; a script's container of
      // object references holds the ids already -- an object is not a resource,
      // and there is nothing to look up on the way out.
      const auto elementId = [refs](const PhVariant &element) {
        if (element.isString())
          return element.toString();
        return (refs && *refs) ? refs->idOf(element) : std::string{};
      };
      if (subType && subType->isContainer()) {
        auto *ci = subType->containerInfo();
        if (ci->type() == PhContainerType::Associative) {
          PhArchive obj = PhArchive::object();
          for (const auto &k : ci->getKeys(ptr))
            obj[k.toString()] = PhArchive(elementId(ci->getValue(ptr, k)));
          return obj;
        }
        PhArchive arr = PhArchive::array();
        const size_t n = ci->getSize(ptr);
        for (size_t i = 0; i < n; ++i)
          arr.push(PhArchive(elementId(ci->getAt(ptr, i))));
        return arr;
      }
      return PhArchive::array();
    }
  }

  switch (v.valueType()) {
  case PhVariant::ValueType::BOOL:
    return PhArchive(v.toBool());
  case PhVariant::ValueType::INT8:
  case PhVariant::ValueType::INT16:
  case PhVariant::ValueType::INT32:
  case PhVariant::ValueType::INT64:
    return PhArchive(v.toInteger());
  case PhVariant::ValueType::UINT8:
  case PhVariant::ValueType::UINT16:
  case PhVariant::ValueType::UINT32:
  case PhVariant::ValueType::UINT64:
    return PhArchive(static_cast<int64_t>(v.toUInt64()));
  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    return PhArchive(v.toReal());
  case PhVariant::ValueType::STRING:
    return PhArchive(v.toString());
  case PhVariant::ValueType::OBJECT_SHARED:
  case PhVariant::ValueType::OBJECT_RAW: {
    void *ptr = v.isRawRef() ? v.rawPtr() : v.objectRef().get();
    if (!ptr)
      return PhArchive{};
    PhTypeInfo *subType = PhTypeRegistry::findType(&v.typeInfo());
    if (!subType)
      return PhArchive{};
    if (subType->isContainer())
      return containerToArchive(ptr, subType, refs);
    if (subType->propertyCount() > 0)
      return PhReflectionArchive::save(ptr, subType, refs);
    return PhArchive{};
  }
  default:
    return PhArchive{};
  }
}

void saveProperties(PhArchive &node, void *obj, PhTypeInfo *typeInfo,
                    const PhArchiveRefResolver *refs) {
  for (size_t i = 0; i < typeInfo->propertyCount(); ++i) {
    PhPropertyInfo *prop = typeInfo->getPropertyAt(i);
    if (!prop || prop->name().empty() || prop->isReadOnly())
      continue; // read-only / computed state is not persisted
    if (prop->meta(PhMeta::Transient))
      continue; // writable runtime state explicitly excluded from persistence
    PhVariant held = prop->getValue(obj);
    // What a person set, where an expression or a preview has put something
    // else.
    if (const PhObject *owner = asObject(obj, typeInfo)) {
      if (owner->expressions())
        held = PhObjectExpressions::savedValue(*owner, *prop, std::move(held));
      if (owner->previewValues())
        held = PhPreviewValues::savedValue(*owner, *prop, std::move(held));
    }
    // A value that says it is still unset is left out entirely. The property
    // exists on every object of the type; writing it regardless would put an
    // entry nobody filled into every object's file.
    if (const std::string omit = prop->meta(PhMeta::OmitWhen); !omit.empty()) {
      if (!held.isValid()) // one of any type, given none
        continue;
      PhTypeInfo *valueType = prop->type();
      void *value = held.isRawRef()      ? held.rawPtr()
                    : held.isObjectRef() ? held.objectRef().get()
                                         : nullptr;
      const PhVariant unset = valueType && value
                                  ? valueType->getPropertyValue(value, omit)
                                  : PhVariant();
      if (unset.isValid() && unset.toBool())
        continue;
      if (omit == "empty" && valueType && value && valueType->isContainer() &&
          valueType->containerInfo()->getSize(value) == 0)
        continue;
    }
    // Still empty where the file had an object no loaded plugin makes, or an
    // asset nothing opens: that, as it was. Anything put in its place since is
    // written instead.
    if (isEmpty(held))
      if (const PhObject *owner = asObject(obj, typeInfo))
        if (const PhArchive *absent =
                PhAbsentValues::find(*owner, prop->name())) {
          node[prop->name()] = *absent;
          continue;
        }
    PhArchive value = valueToArchive(held, prop, refs);
    if (!value.isNull())
      node[prop->name()] = std::move(value);
  }
  for (const PhBaseClassInfo &base : typeInfo->baseClasses())
    if (void *basePtr = base.cast(obj))
      saveProperties(node, basePtr, base.type(), refs);
}

PhVariant scalarToVariant(const PhArchive &node) {
  switch (node.type()) {
  case PhArchive::Type::Bool:
    return PhVariant(node.asBool());
  case PhArchive::Type::Int:
    return PhVariant(node.asInt());
  case PhArchive::Type::Double:
    return PhVariant(node.asDouble());
  case PhArchive::Type::String:
    return PhVariant(node.asString());
  default:
    return PhVariant();
  }
}

// A file says what a property no longer takes: it keeps what it has, and the
// log says so. Saving the object writes over what the file had.
void write(void *obj, const PhPropertyInfo &prop, const PhVariant &value) {
  if (const PhPropertyResult result = prop.trySetValue(obj, value);
      !result.success)
    PH_LOG_WARN("{}", result.diagnostic);
}

void warnUnless(bool taken, const PhPropertyInfo &prop,
                const PhVariant &element) {
  if (!taken)
    PH_LOG_WARN("{}: an element that is {} is not one it holds", prop.name(),
                PhVariantCast::describe(element));
}

bool trySetProperty(void *obj, PhTypeInfo *typeInfo, const std::string &key,
                    const PhArchive &value, const PhArchiveRefResolver *refs) {
  PhPropertyInfo *prop = typeInfo->findProperty(key);
  if (!prop || prop->isReadOnly())
    return false;

  // Enum from string.
  PhTypeInfo *pt = prop->type();
  if (pt && pt->isEnum() && value.isString()) {
    if (auto *ei = pt->enumInfo()) {
      if (const auto number = ei->fromString(value.asString()))
        write(obj, *prop, PhVariant(*number));
      else
        PH_LOG_WARN("{}.{}: no {} is called '{}'", typeInfo->name(), key,
                    ei->name(), value.asString());
      return true;
    }
  }

  // Reference: resolve id back to an object.
  if (isReference(prop)) {
    const std::string id = value.asString();
    if (id.empty())
      return true;
    const PhVariant resolved =
        refs && *refs ? refs->resolve(id, prop->type()) : PhVariant();
    PhObject *owner = asObject(obj, typeInfo);
    if (resolved.isValid()) {
      write(obj, *prop, resolved);
      if (owner)
        PhAbsentValues::forget(*owner, key);
    }
    // Nothing answers to it. A script's reference keeps the id itself; any
    // other refuses it, and is retried once the whole graph is there. The
    // object keeps the id: the asset may be of a type a plugin that is off
    // makes, and saving must still name it.
    else if (!prop->setValue(obj, PhVariant(id))) {
      if (owner)
        PhAbsentValues::keep(*owner, key, value);
      if (refs && refs->deferReference)
        refs->deferReference(owner, obj, prop, id, prop->type());
    }
    return true;
  }

  // Container of references: resolve each id and refill the container.
  // Sequential consumes an id array; associative consumes a {key: id} object.
  if (PhTypeInfo *elemType = prop->elementRefType()) {
    PhVariant cur = prop->getValue(obj);
    void *subPtr = cur.isRawRef()      ? cur.rawPtr()
                   : cur.isObjectRef() ? cur.objectRef().get()
                                       : nullptr;
    PhTypeInfo *subType =
        subPtr ? PhTypeRegistry::findType(&cur.typeInfo()) : nullptr;
    if (!subType || !subType->isContainer())
      return true;
    auto *ci = subType->containerInfo();
    // Whether the container can hold an id as it stands. A script's is
    // type-erased -- one container type for every element type -- and keeps its
    // object references as ids, which is what survives the target being rebuilt
    // on the next load.
    const std::type_info *elementTypeId =
        ci->type() == PhContainerType::Associative ? ci->valueTypeId()
                                                   : ci->elementTypeId();
    const bool keepsIds = elementTypeId && *elementTypeId == typeid(PhVariant);

    auto resolveId = [&](const std::string &id) -> PhVariant {
      PhVariant resolved = !id.empty() && refs && *refs
                               ? refs->resolve(id, elemType)
                               : PhVariant();
      // Nothing answered to it. In a container that holds ids the id is still
      // the value -- the target may simply not have been built yet -- and
      // dropping the element would renumber every row after it.
      if (!resolved.isValid() && keepsIds)
        return PhVariant(id);
      return resolved;
    };
    ci->clear(subPtr);
    if (ci->type() == PhContainerType::Associative && value.isObject()) {
      for (const auto &[k, v] : value.members()) {
        if (!v.isString())
          continue;
        PhVariant resolved = resolveId(v.asString());
        if (resolved.isValid())
          warnUnless(ci->setValue(subPtr, PhVariant(k), resolved), *prop,
                     resolved);
      }
    } else if (value.isArray()) {
      for (const auto &elem : value.elements()) {
        if (!elem.isString())
          continue;
        // A row with nothing in it keeps its place, as does one whose target
        // has gone: what comes after it is numbered, and may run parallel to
        // another list. Closing up the gap gives the next camera the wrong
        // lens.
        const PhVariant resolved = resolveId(elem.asString());
        warnUnless(ci->pushBack(subPtr, resolved), *prop, resolved);
      }
    }
    if (cur.isObjectRef())
      write(obj, *prop, cur);
    return true;
  }

  if (holdsList(*prop) && !value.find("__type") &&
      (value.isObject() || value.isArray())) {
    write(obj, *prop, value.toVariant());
    return true;
  }

  if (value.isObject()) {
    PhVariant cur = prop->getValue(obj);
    void *subPtr = cur.isRawRef()      ? cur.rawPtr()
                   : cur.isObjectRef() ? cur.objectRef().get()
                                       : nullptr;
    // A null object-valued, non-reference property (e.g. an inline resource
    // like a collider's collision shape) is instantiated from its declared type
    // and loaded into, otherwise its data would be dropped on load.
    if (!subPtr) {
      PhTypeInfo *declType = value.find("__type") ? nullptr : prop->type();
      if (declType && !declType->isAbstract() &&
          declType->constructorCount() > 0) {
        PhVariant inst = declType->create();
        if (auto sp = inst.objectRef()) {
          PhReflectionArchive::load(sp.get(), declType, value, refs);
          write(obj, *prop, inst);
          return true;
        }
      }
      // Polymorphic inline object carrying its own "__type".
      PhVariant created = PhReflectionArchive::create(value, refs);
      if (created.isValid()) {
        write(obj, *prop, created);
        return true;
      }
      // A plugin's object, and the plugin is not loaded: the property stays
      // empty and the object keeps what the file had, to write it back.
      if (isOfAnAbsentType(value))
        if (PhObject *owner = asObject(obj, typeInfo)) {
          PhAbsentValues::keep(*owner, key, value);
          PH_LOG_WARN("{}.{}: no loaded plugin makes {}; it is kept as the "
                      "file has it until one does",
                      typeInfo->name(), key, value.find("__type")->asString());
          return true;
        }
      return false;
    }
    PhTypeInfo *subType = PhTypeRegistry::findType(&cur.typeInfo());
    if (!subType)
      return false;
    if (subType->isContainer()) {
      auto *ci = subType->containerInfo();
      if (ci && ci->type() == PhContainerType::Associative) {
        ci->clear(subPtr);
        for (const auto &[k, v] : value.members()) {
          // An entry can be a whole object, exactly as an array's element can:
          // a map of Vector2f writes tables and has to read them back.
          PhVariant vv = v.isObject() ? PhReflectionArchive::create(v, refs)
                                      : scalarToVariant(v);
          if (vv.isValid())
            warnUnless(ci->setValue(subPtr, PhVariant(k), vv), *prop, vv);
        }
        if (cur.isObjectRef())
          write(obj, *prop, cur);
      }
      return true;
    }
    PhReflectionArchive::load(subPtr, subType, value, refs);
    if (cur.isObjectRef())
      write(obj, *prop, cur);
    return true;
  }

  if (value.isArray()) {
    PhVariant cur = prop->getValue(obj);
    void *subPtr = cur.isRawRef()      ? cur.rawPtr()
                   : cur.isObjectRef() ? cur.objectRef().get()
                                       : nullptr;
    if (!subPtr)
      return false;
    PhTypeInfo *subType = PhTypeRegistry::findType(&cur.typeInfo());
    if (subType && subType->isContainer()) {
      auto *ci = subType->containerInfo();
      if (ci && ci->type() == PhContainerType::Sequential) {
        ci->clear(subPtr);
        for (const auto &elem : value.elements()) {
          PhVariant ev = elem.isObject()
                             ? PhReflectionArchive::create(elem, refs)
                             : scalarToVariant(elem);
          if (ev.isValid())
            warnUnless(ci->pushBack(subPtr, ev), *prop, ev);
        }
        if (cur.isObjectRef())
          write(obj, *prop, cur);
        return true;
      }
    }
    return false;
  }

  PhVariant pv = scalarToVariant(value);
  if (pv.isValid()) {
    write(obj, *prop, pv);
    return true;
  }
  return false;
}

// Try to set a property anywhere in the inheritance chain (properties may be
// declared on a distant base, e.g. "name" on PhObject).
bool setPropertyRecursive(void *obj, PhTypeInfo *typeInfo,
                          const std::string &key, const PhArchive &value,
                          const PhArchiveRefResolver *refs) {
  if (trySetProperty(obj, typeInfo, key, value, refs))
    return true;
  return std::ranges::any_of(
      typeInfo->baseClasses(), [&](const PhBaseClassInfo &base) {
        void *basePtr = base.cast(obj);
        return basePtr &&
               setPropertyRecursive(basePtr, base.type(), key, value, refs);
      });
}

// A property that is still empty where its object keeps what the file had.
struct AbsentSlot {
  PhObject *owner;
  void *obj; // `owner` as the type that declares the property
  PhPropertyInfo *prop;
};

void collectAbsent(PhObject &object, std::vector<AbsentSlot> &out);

void collectAbsent(PhObject &object, void *obj, PhTypeInfo *type,
                   std::vector<AbsentSlot> &out) {
  for (size_t i = 0; i < type->propertyCount(); ++i) {
    PhPropertyInfo *prop = type->getPropertyAt(i);
    if (!prop || prop->isReadOnly())
      continue;
    const bool keeps = PhAbsentValues::find(object, prop->name());
    const bool owned = prop->refType() && prop->meta(PhMeta::Owned);
    if (!keeps && !owned)
      continue;
    const PhVariant held = prop->getValue(obj);
    if (isEmpty(held)) {
      if (keeps)
        out.push_back({&object, obj, prop});
    } else if (owned) {
      void *ptr = held.isRawRef() ? held.rawPtr() : held.objectRef().get();
      if (PhObject *inner =
              asObject(ptr, PhTypeRegistry::findType(&held.typeInfo())))
        collectAbsent(*inner, out);
    }
  }
  for (const PhBaseClassInfo &base : type->baseClasses())
    if (void *basePtr = base.cast(obj))
      collectAbsent(object, basePtr, base.type(), out);
}

void collectAbsent(PhObject &object, std::vector<AbsentSlot> &out) {
  if (PhTypeInfo *type = object.typeInfo())
    collectAbsent(object, dynamic_cast<void *>(&object), type, out);
}

} // namespace

PhArchive PhReflectionArchive::save(void *obj, PhTypeInfo *typeInfo,
                                    const PhArchiveRefResolver *refs) {
  PhArchive node = PhArchive::object();
  if (typeInfo) {
    node["__type"] = typeInfo->name();
    saveProperties(node, obj, typeInfo, refs);
  }
  return node;
}

bool PhReflectionArchive::keepsAbsentValues(PhObject &object) {
  std::vector<AbsentSlot> slots;
  collectAbsent(object, slots);
  return !slots.empty();
}

size_t
PhReflectionArchive::reviveAbsentValues(PhObject &object,
                                        const PhArchiveRefResolver *refs) {
  std::vector<AbsentSlot> slots;
  collectAbsent(object, slots);
  size_t revived = 0;
  for (const auto &[owner, obj, prop] : slots) {
    const PhArchive value = *PhAbsentValues::find(*owner, prop->name());
    PhVariant made;
    if (!isReference(prop))
      made = create(value, refs);
    else if (refs && *refs)
      made = refs->resolve(value.asString(), prop->type());
    if (!made.isValid())
      continue; // still absent
    if (const PhPropertyResult set = prop->trySetValue(obj, made);
        !set.success) {
      PH_LOG_WARN("{}", set.diagnostic);
      continue;
    }
    PhAbsentValues::forget(*owner, prop->name());
    ++revived;
  }
  return revived;
}

bool PhReflectionArchive::valueEquals(const PhVariant &a, const PhVariant &b) {
  const bool aObj = a.isObjectRef() || a.isRawRef();
  const bool bObj = b.isObjectRef() || b.isRawRef();
  if (aObj || bObj) {
    if (!aObj || !bObj || a.typeInfo() != b.typeInfo())
      return false;
    if (isStructured(a))
      return PhArchive::fromVariant(a).toJson() ==
             PhArchive::fromVariant(b).toJson();
    PhTypeInfo *ti = PhTypeRegistry::findType(&a.typeInfo());
    if (!ti)
      return false;
    // Keep shared owners alive while we read through the raw pointers.
    std::shared_ptr<void> sa = a.objectRef();
    std::shared_ptr<void> sb = b.objectRef();
    void *pa = sa ? sa.get() : a.rawPtr();
    void *pb = sb ? sb.get() : b.rawPtr();
    if (!pa || !pb)
      return pa == pb;
    // Containers carry no reflected properties, so save() can't see their
    // contents — compare element-wise. References compare by object identity
    // (a different referenced object is a change); scalars compare by value.
    if (ti->isContainer()) {
      auto *ci = ti->containerInfo();
      auto elementEquals = [](const PhVariant &x, const PhVariant &y) {
        const bool xo = x.isObjectRef() || x.isRawRef();
        const bool yo = y.isObjectRef() || y.isRawRef();
        if (xo || yo) {
          std::shared_ptr<void> sx = x.objectRef();
          std::shared_ptr<void> sy = y.objectRef();
          return (sx ? sx.get() : x.rawPtr()) == (sy ? sy.get() : y.rawPtr());
        }
        return x == y;
      };
      if (ci->type() == PhContainerType::Associative) {
        auto keys = ci->getKeys(pa);
        if (keys.size() != ci->getSize(pb))
          return false;
        for (const auto &k : keys)
          if (!ci->hasKey(pb, k) ||
              !elementEquals(ci->getValue(pa, k), ci->getValue(pb, k)))
            return false;
        return true;
      }
      const size_t n = ci->getSize(pa);
      if (n != ci->getSize(pb))
        return false;
      for (size_t i = 0; i < n; ++i)
        if (!elementEquals(ci->getAt(pa, i), ci->getAt(pb, i)))
          return false;
      return true;
    }
    return save(pa, ti).dump(PhArchive::Format::JSON) ==
           save(pb, ti).dump(PhArchive::Format::JSON);
  }
  // Scalars / strings: PhVariant compares arithmetic numerically.
  return a == b;
}

bool PhReflectionArchive::load(void *obj, PhTypeInfo *typeInfo,
                               const PhArchive &node,
                               const PhArchiveRefResolver *refs) {
  if (!obj || !typeInfo || !node.isObject())
    return false;
  // Saved while the type had another name.
  if (const PhArchive *type = node.find("__type");
      type && type->isString() && type->asString() != typeInfo->name() &&
      PhTypeRegistry::findType(type->asString()) == typeInfo)
    PhTypeRegistry::applyFormerValues(
        type->asString(), obj,
        [&](const std::string &name) { return node.find(name) != nullptr; });
  for (const auto &[key, value] : node.members()) {
    if (key == "__type")
      continue;
    setPropertyRecursive(obj, typeInfo, key, value, refs);
  }
  return true;
}

PhVariant PhReflectionArchive::create(const PhArchive &node,
                                      const PhArchiveRefResolver *refs) {
  if (!node.isObject())
    return PhVariant();
  const PhArchive *typeNode = node.find("__type");
  if (!typeNode || !typeNode->isString())
    return PhVariant();
  PhTypeInfo *ti = PhTypeRegistry::findType(typeNode->asString());
  if (!ti || ti->isAbstract() || ti->constructorCount() == 0)
    return PhVariant();
  PhVariant inst = ti->create();
  if (auto sp = inst.objectRef())
    load(sp.get(), ti, node, refs);
  return inst;
}
