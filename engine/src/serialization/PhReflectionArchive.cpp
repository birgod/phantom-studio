#include "serialization/PhReflectionArchive.hpp"

#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"

#include <map>
#include <string>
#include <vector>

namespace {

// A "refType" property serializes as an id string, except when marked "owned":
// an owned sub-resource (e.g. a collider's collision shape) has no independent
// identity in the resource graph, so it is serialized inline like a value.
bool isReference(PhPropertyInfo *prop) {
  return prop && prop->hasMetadata("refType") && !prop->hasMetadata("owned");
}

// A list or an object of plain values: what JSON is as a value.
bool isStructured(const PhVariant &v) {
  return v.isObjectRef() && (v.getAs<std::map<std::string, PhVariant>>() ||
                             v.getAs<std::vector<PhVariant>>());
}

// Whether a list in this property is the value it was given, and not a
// container of the object's own to fill in.
bool holdsList(const PhPropertyInfo &prop) {
  return prop.holdsAnything() && !prop.hasMetadata("refType") &&
         !prop.hasMetadata("refElement");
}

PhArchive valueToArchive(const PhVariant &v, PhPropertyInfo *prop,
                         const PhArchiveRefResolver *refs);

PhArchive containerToArchive(void *ptr, PhTypeInfo *containerType,
                             const PhArchiveRefResolver *refs) {
  auto *ci = containerType->getContainerInfo();
  if (ci->getType() == PhContainerType::Associative) {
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
    PhTypeInfo *pt = prop->getType();
    if (pt && pt->isEnum()) {
      if (auto *ei = pt->getEnumInfo())
        return PhArchive(ei->toString(v.toInteger()));
    }
    // References serialize as an id string, never inlined.
    if (isReference(prop)) {
      std::string id = (refs && *refs) ? refs->idOf(v) : std::string{};
      return PhArchive(id);
    }
    // A container of references -> sequential: array of id strings;
    // associative: object mapping key -> id string.
    if (prop->hasMetadata("refElement")) {
      void *ptr = v.isRawRef() ? v.getRawPtr() : v.getObjectRef().get();
      PhTypeInfo *subType =
          ptr ? PhTypeRegistry::getType(&v.getTypeInfo()) : nullptr;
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
        auto *ci = subType->getContainerInfo();
        if (ci->getType() == PhContainerType::Associative) {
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

  switch (v.getValueType()) {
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
    void *ptr = v.isRawRef() ? v.getRawPtr() : v.getObjectRef().get();
    if (!ptr)
      return PhArchive{};
    PhTypeInfo *subType = PhTypeRegistry::getType(&v.getTypeInfo());
    if (!subType)
      return PhArchive{};
    if (subType->isContainer())
      return containerToArchive(ptr, subType, refs);
    if (subType->getPropertyCount() > 0)
      return PhReflectionArchive::save(ptr, subType, refs);
    return PhArchive{};
  }
  default:
    return PhArchive{};
  }
}

void saveProperties(PhArchive &node, void *obj, PhTypeInfo *typeInfo,
                    const PhArchiveRefResolver *refs) {
  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    PhPropertyInfo *prop = typeInfo->getPropertyAt(i);
    if (!prop || prop->getName().empty() || prop->isReadOnly())
      continue; // read-only / computed state is not persisted
    if (prop->hasMetadata("transient"))
      continue; // writable runtime state explicitly excluded from persistence
    const PhVariant held = prop->getValue(obj);
    // A value that says it is still unset is left out entirely. The property
    // exists on every object of the type; writing it regardless would put an
    // entry nobody filled into every object's file.
    if (const PhVariant &omit = prop->getMetadata(PhMeta::OmitWhen);
        omit.isString()) {
      PhTypeInfo *valueType = prop->getType();
      void *value = held.isRawRef()      ? held.getRawPtr()
                    : held.isObjectRef() ? held.getObjectRef().get()
                                         : nullptr;
      if (valueType && value &&
          valueType->getPropertyValue(value, omit.toString()).toBool())
        continue;
    }
    PhArchive value = valueToArchive(held, prop, refs);
    if (!value.isNull())
      node[prop->getName()] = std::move(value);
  }
  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *base = typeInfo->getBaseClassAt(i);
    if (!base)
      continue;
    PhTypeInfo *baseType = base->getType();
    void *basePtr = baseType ? base->cast(obj) : nullptr;
    if (basePtr)
      saveProperties(node, basePtr, baseType, refs);
  }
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

bool trySetProperty(void *obj, PhTypeInfo *typeInfo, const std::string &key,
                    const PhArchive &value, const PhArchiveRefResolver *refs) {
  PhPropertyInfo *prop = typeInfo->getProperty(key);
  if (!prop || prop->isReadOnly())
    return false;

  // Enum from string.
  PhTypeInfo *pt = prop->getType();
  if (pt && pt->isEnum() && value.isString()) {
    if (auto *ei = pt->getEnumInfo()) {
      prop->setValue(obj, PhVariant(ei->fromString(value.asString())));
      return true;
    }
  }

  // Reference: resolve id back to an object.
  if (isReference(prop)) {
    if (!value.isString())
      return true;
    const std::string id = value.asString();
    if (!id.empty() && refs && *refs) {
      PhVariant resolved = refs->resolve(id, prop->getType());
      if (resolved.isValid())
        prop->setValue(obj, resolved);
      else if (refs->deferReference)
        // The target may not be built yet; retry after the whole graph loads.
        refs->deferReference(obj, prop, id, prop->getType());
    }
    return true;
  }

  // Container of references: resolve each id and refill the container.
  // Sequential consumes an id array; associative consumes a {key: id} object.
  if (prop->hasMetadata("refElement")) {
    PhVariant cur = prop->getValue(obj);
    void *subPtr = cur.isRawRef()      ? cur.getRawPtr()
                   : cur.isObjectRef() ? cur.getObjectRef().get()
                                       : nullptr;
    PhTypeInfo *subType =
        subPtr ? PhTypeRegistry::getType(&cur.getTypeInfo()) : nullptr;
    if (!subType || !subType->isContainer())
      return true;
    auto *ci = subType->getContainerInfo();
    PhVariant elemMeta = prop->getMetadata("refElement");
    PhTypeInfo *elemType =
        elemMeta.isValid() ? PhTypeRegistry::getTypeByName(elemMeta.toString())
                           : nullptr;
    // Whether the container can hold an id as it stands. A script's is
    // type-erased -- one container type for every element type -- and keeps its
    // object references as ids, which is what survives the target being rebuilt
    // on the next load.
    const std::type_info *elementTypeId =
        ci->getType() == PhContainerType::Associative ? ci->getValueTypeId()
                                                      : ci->getElementTypeId();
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
    if (ci->getType() == PhContainerType::Associative && value.isObject()) {
      for (const auto &[k, v] : value.members()) {
        if (!v.isString())
          continue;
        PhVariant resolved = resolveId(v.asString());
        if (resolved.isValid())
          ci->setValue(subPtr, PhVariant(k), resolved);
      }
    } else if (value.isArray()) {
      for (const auto &elem : value.elements()) {
        if (!elem.isString())
          continue;
        // A row with nothing in it keeps its place, as does one whose target
        // has gone: what comes after it is numbered, and may run parallel to
        // another list. Closing up the gap gives the next camera the wrong
        // lens.
        ci->pushBack(subPtr, resolveId(elem.asString()));
      }
    }
    if (cur.isObjectRef())
      prop->setValue(obj, cur);
    return true;
  }

  if (holdsList(*prop) && !value.find("__type") &&
      (value.isObject() || value.isArray())) {
    prop->setValue(obj, value.toVariant());
    return true;
  }

  if (value.isObject()) {
    PhVariant cur = prop->getValue(obj);
    void *subPtr = cur.isRawRef()      ? cur.getRawPtr()
                   : cur.isObjectRef() ? cur.getObjectRef().get()
                                       : nullptr;
    // A null object-valued, non-reference property (e.g. an inline resource
    // like a collider's collision shape) is instantiated from its declared type
    // and loaded into, otherwise its data would be dropped on load.
    if (!subPtr) {
      PhTypeInfo *declType = value.find("__type") ? nullptr : prop->getType();
      if (declType && !declType->isAbstract() &&
          declType->getConstructorCount() > 0) {
        PhVariant inst = declType->create();
        if (auto sp = inst.getObjectRef()) {
          PhReflectionArchive::load(sp.get(), declType, value, refs);
          prop->setValue(obj, inst);
          return true;
        }
      }
      // Polymorphic inline object carrying its own "__type".
      PhVariant created = PhReflectionArchive::create(value, refs);
      if (created.isValid()) {
        prop->setValue(obj, created);
        return true;
      }
      return false;
    }
    PhTypeInfo *subType = PhTypeRegistry::getType(&cur.getTypeInfo());
    if (!subType)
      return false;
    if (subType->isContainer()) {
      auto *ci = subType->getContainerInfo();
      if (ci && ci->getType() == PhContainerType::Associative) {
        ci->clear(subPtr);
        for (const auto &[k, v] : value.members()) {
          // An entry can be a whole object, exactly as an array's element can:
          // a map of Vector2f writes tables and has to read them back.
          PhVariant vv = v.isObject() ? PhReflectionArchive::create(v, refs)
                                      : scalarToVariant(v);
          if (vv.isValid())
            ci->setValue(subPtr, PhVariant(k), vv);
        }
        if (cur.isObjectRef())
          prop->setValue(obj, cur);
      }
      return true;
    }
    PhReflectionArchive::load(subPtr, subType, value, refs);
    if (cur.isObjectRef())
      prop->setValue(obj, cur);
    return true;
  }

  if (value.isArray()) {
    PhVariant cur = prop->getValue(obj);
    void *subPtr = cur.isRawRef()      ? cur.getRawPtr()
                   : cur.isObjectRef() ? cur.getObjectRef().get()
                                       : nullptr;
    if (!subPtr)
      return false;
    PhTypeInfo *subType = PhTypeRegistry::getType(&cur.getTypeInfo());
    if (subType && subType->isContainer()) {
      auto *ci = subType->getContainerInfo();
      if (ci && ci->getType() == PhContainerType::Sequential) {
        ci->clear(subPtr);
        for (const auto &elem : value.elements()) {
          PhVariant ev = elem.isObject()
                             ? PhReflectionArchive::create(elem, refs)
                             : scalarToVariant(elem);
          if (ev.isValid())
            ci->pushBack(subPtr, ev);
        }
        if (cur.isObjectRef())
          prop->setValue(obj, cur);
        return true;
      }
    }
    return false;
  }

  PhVariant pv = scalarToVariant(value);
  if (pv.isValid()) {
    prop->setValue(obj, pv);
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
  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *base = typeInfo->getBaseClassAt(i);
    if (!base)
      continue;
    PhTypeInfo *baseType = base->getType();
    void *basePtr = baseType ? base->cast(obj) : nullptr;
    if (basePtr && setPropertyRecursive(basePtr, baseType, key, value, refs))
      return true;
  }
  return false;
}

} // namespace

PhArchive PhReflectionArchive::save(void *obj, PhTypeInfo *typeInfo,
                                    const PhArchiveRefResolver *refs) {
  PhArchive node = PhArchive::object();
  if (typeInfo) {
    node["__type"] = typeInfo->getName();
    saveProperties(node, obj, typeInfo, refs);
  }
  return node;
}

bool PhReflectionArchive::valueEquals(const PhVariant &a, const PhVariant &b) {
  const bool aObj = a.isObjectRef() || a.isRawRef();
  const bool bObj = b.isObjectRef() || b.isRawRef();
  if (aObj || bObj) {
    if (!aObj || !bObj || a.getTypeInfo() != b.getTypeInfo())
      return false;
    if (isStructured(a))
      return PhArchive::fromVariant(a).toJson() ==
             PhArchive::fromVariant(b).toJson();
    PhTypeInfo *ti = PhTypeRegistry::getType(&a.getTypeInfo());
    if (!ti)
      return false;
    // Keep shared owners alive while we read through the raw pointers.
    std::shared_ptr<void> sa = a.getObjectRef();
    std::shared_ptr<void> sb = b.getObjectRef();
    void *pa = sa ? sa.get() : a.getRawPtr();
    void *pb = sb ? sb.get() : b.getRawPtr();
    if (!pa || !pb)
      return pa == pb;
    // Containers carry no reflected properties, so save() can't see their
    // contents — compare element-wise. References compare by object identity
    // (a different referenced object is a change); scalars compare by value.
    if (ti->isContainer()) {
      auto *ci = ti->getContainerInfo();
      auto elementEquals = [](const PhVariant &x, const PhVariant &y) {
        const bool xo = x.isObjectRef() || x.isRawRef();
        const bool yo = y.isObjectRef() || y.isRawRef();
        if (xo || yo) {
          std::shared_ptr<void> sx = x.getObjectRef();
          std::shared_ptr<void> sy = y.getObjectRef();
          return (sx ? sx.get() : x.getRawPtr()) ==
                 (sy ? sy.get() : y.getRawPtr());
        }
        return x == y;
      };
      if (ci->getType() == PhContainerType::Associative) {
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
  PhTypeInfo *ti = PhTypeRegistry::getTypeByName(typeNode->asString());
  if (!ti || ti->isAbstract() || ti->getConstructorCount() == 0)
    return PhVariant();
  PhVariant inst = ti->create();
  if (auto sp = inst.getObjectRef())
    load(sp.get(), ti, node, refs);
  return inst;
}
