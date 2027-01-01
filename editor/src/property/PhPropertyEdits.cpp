#include "property/PhPropertyEdits.hpp"

#include <core/PhColor.hpp>
#include <core/PhObject.hpp>
#include <core/PhObjectMeta.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhContainerInfo.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/PhResource.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <scripting/PhScriptType.hpp>

// Build a default element for a freshly-appended list slot. References append
// an empty slot (null of the element type); scalars append a zero/identity
// value.
PhVariant phDefaultElementVariant(const QString &kind,
                                  const std::type_info *elemTi) {
  if (kind == "bool")
    return PhVariant(false);
  if (kind == "int")
    return PhVariant(static_cast<int64_t>(0));
  if (kind == "float")
    return PhVariant(0.0f);
  if (kind == "string")
    return PhVariant(std::string());
  if (kind == "Color")
    return PhVariant(std::make_shared<PhColor>(1.0f, 1.0f, 1.0f, 1.0f));
  if (kind == "Vector2f")
    return PhVariant(std::make_shared<PhVector2f>());
  if (kind == "Vector3f")
    return PhVariant(std::make_shared<PhVector3f>());
  if (kind == "Vector4f")
    return PhVariant(std::make_shared<PhVector4f>());
  if (kind == "Vector2i")
    return PhVariant(std::make_shared<PhVector2i>());
  if (kind == "Vector3i")
    return PhVariant(std::make_shared<PhVector3i>());
  if (kind == "Vector4i")
    return PhVariant(std::make_shared<PhVector4i>());
  if (kind == "record")
    if (PhTypeInfo *type = elemTi ? PhTypeRegistry::findType(elemTi) : nullptr)
      return type->create();
  // Reference / unknown element: an empty (null) slot of the element type.
  return PhVariant::fromSharedPtr(std::shared_ptr<void>(),
                                  elemTi ? elemTi : &typeid(PhResource));
}

// The same answer from a reflected type name, for a container that does not
// carry its element type in C++.
QString phElementKindByName(std::string_view spelled) {
  if (spelled == "bool")
    return "bool";
  if (spelled == "int")
    return "int";
  if (spelled == "double" || spelled == "float")
    return "float";
  if (spelled == "string")
    return "string";
  PhTypeInfo *type = PhTypeRegistry::findType(spelled);
  return type ? phScalarElementKind(&type->typeInfo()) : QString();
}

const std::type_info *phContainerRowTypeId(PhContainerInfo *ci) {
  // ⚠️ A map has no element type: asking for one gave a native map (a Lookup
  // node's table) no row editor, and the whole table showed read-only.
  return ci->type() == PhContainerType::Associative ? ci->valueTypeId()
                                                    : ci->elementTypeId();
}

QString phElementKind(const PhPropertyInfo *property, PhContainerInfo *ci) {
  if (property->elementRefType())
    return "ref";
  if (property->meta(PhMeta::Widget) == "records")
    return "record";
  // A script's list is type-erased -- one container type for every element
  // type, because the engine has no vector<T> to instantiate from a name it
  // learns at runtime -- so what it holds is said beside it.
  const std::string declared = property->meta(PhMeta::ElementType);
  return declared.empty() ? phScalarElementKind(phContainerRowTypeId(ci))
                          : phElementKindByName(declared);
}

QString phScalarElementKind(const std::type_info *t) {
  if (!t)
    return {};
  if (*t == typeid(bool))
    return "bool";
  if (*t == typeid(float) || *t == typeid(double))
    return "float";
  if (*t == typeid(int8_t) || *t == typeid(int16_t) || *t == typeid(int32_t) ||
      *t == typeid(int64_t) || *t == typeid(uint8_t) ||
      *t == typeid(uint16_t) || *t == typeid(uint32_t) ||
      *t == typeid(uint64_t))
    return "int";
  if (*t == typeid(std::string))
    return "string";
  if (*t == typeid(PhColor))
    return "Color";
  if (*t == typeid(PhVector2f))
    return "Vector2f";
  if (*t == typeid(PhVector3f))
    return "Vector3f";
  if (*t == typeid(PhVector4f))
    return "Vector4f";
  if (*t == typeid(PhVector2i))
    return "Vector2i";
  if (*t == typeid(PhVector3i))
    return "Vector3i";
  if (*t == typeid(PhVector4i))
    return "Vector4i";
  return {};
}

bool phIsObjectRef(const PhPropertyInfo *prop) {
  return prop && (prop->meta(PhMeta::Ref) == "object" ||
                  phIsScriptReferenceType(prop->refType()));
}

bool phIsObjectRefElement(const PhPropertyInfo *prop) {
  return prop && phIsScriptReferenceType(prop->elementRefType());
}

// A container's entries in the order the panel draws them. A list numbers its
// rows, so the index is the whole address; a map names them, and the key is.
// std::map keeps its keys sorted, so a row does not move under the user
// between one snapshot and the next.
std::vector<PhVariant> phContainerKeys(PhContainerInfo *ci, void *ptr) {
  return ci->type() == PhContainerType::Associative ? ci->getKeys(ptr)
                                                    : std::vector<PhVariant>();
}

// The element at a row, whichever kind of container it is.
PhVariant phContainerElementAt(PhContainerInfo *ci, void *ptr, size_t row,
                               const std::vector<PhVariant> &keys) {
  if (ci->type() != PhContainerType::Associative)
    return ci->getAt(ptr, row);
  return row < keys.size() ? ci->getValue(ptr, keys[row]) : PhVariant();
}

// Resolve a writable container property to its element store. Shared by the
// edits below.
PhContainerInfo *phResolveListProperty(void *object, PhTypeInfo *type,
                                       const std::string &propName,
                                       PhVariant &cur, void *&ptr,
                                       const PhPropertyInfo **property) {
  if (!object || !type)
    return nullptr;
  // Through the bases too: a node's list may be declared on the class it
  // derives from, and the edit that commits it resolves the same way.
  void *owner = object;
  auto *prop = type->resolveProperty(propName, object, &owner);
  if (!prop || prop->isReadOnly())
    return nullptr;
  if (property)
    *property = prop;
  cur = prop->getValue(owner);
  ptr = cur.isRawRef()      ? cur.rawPtr()
        : cur.isObjectRef() ? cur.objectRef().get()
                            : nullptr;
  auto *subType = ptr ? PhTypeRegistry::findType(&cur.typeInfo()) : nullptr;
  if (!subType || !subType->isContainer())
    return nullptr;
  auto *ci = subType->containerInfo();
  if (ci->type() == PhContainerType::Set)
    return nullptr;
  return ci;
}

PhContainerInfo *phResolveListProperty(PhObject *comp,
                                       const std::string &propName,
                                       PhVariant &cur, void *&ptr) {
  return comp
             ? phResolveListProperty(comp, comp->typeInfo(), propName, cur, ptr)
             : nullptr;
}

bool phSetContainerElementAt(PhContainerInfo *ci, void *ptr, int row,
                             const PhVariant &value) {
  if (row < 0 || row >= static_cast<int>(ci->getSize(ptr)))
    return false;
  if (ci->type() != PhContainerType::Associative)
    return ci->setAt(ptr, static_cast<size_t>(row), value);
  return ci->setValue(ptr, ci->getKeys(ptr)[static_cast<size_t>(row)], value);
}

// A key no entry is under yet. Adding to a map has to invent one -- there is
// no position to append to -- and it must not land on an entry already there.
PhVariant phFreshMapKey(PhContainerInfo *ci, void *ptr) {
  for (int suffix = 1;; ++suffix) {
    const std::string candidate =
        suffix == 1 ? "key" : "key" + std::to_string(suffix);
    if (!ci->hasKey(ptr, PhVariant(candidate)))
      return PhVariant(candidate);
  }
}

std::optional<PhVariant> phListResized(void *object, PhTypeInfo *type,
                                       const std::string &propName, bool append,
                                       int eraseIndex, const PhVariant &row) {
  PhVariant cur;
  void *ptr = nullptr;
  const PhPropertyInfo *prop = nullptr;
  auto *ci = phResolveListProperty(object, type, propName, cur, ptr, &prop);
  if (!ci)
    return std::nullopt;
  const bool keyed = ci->type() == PhContainerType::Associative;
  if (append) {
    // The same three answers the row itself is drawn from, in the same order:
    // a new element has to be the kind the rows already are, or the list grows
    // a slot nothing can edit.
    const QString kind = phElementKind(prop, ci);
    const PhVariant fresh =
        row.isString() && kind == "string" ? row
        : phIsObjectRefElement(prop)
            ? PhVariant(std::string())
            : phDefaultElementVariant(kind, phContainerRowTypeId(ci));
    // A map has no end to append to, so a new row has to be given a name.
    if (!(keyed ? ci->setValue(ptr, phFreshMapKey(ci, ptr), fresh)
                : ci->pushBack(ptr, fresh)))
      return std::nullopt;
  } else {
    if (eraseIndex < 0 || eraseIndex >= static_cast<int>(ci->getSize(ptr)))
      return std::nullopt;
    if (keyed)
      ci->eraseKey(ptr, ci->getKeys(ptr)[static_cast<size_t>(eraseIndex)]);
    else
      ci->eraseAt(ptr, static_cast<size_t>(eraseIndex));
  }
  return cur;
}

std::optional<PhVariant> phListMoved(void *object, PhTypeInfo *type,
                                     const std::string &propName, int from,
                                     int to) {
  PhVariant cur;
  void *ptr = nullptr;
  auto *ci = phResolveListProperty(object, type, propName, cur, ptr);
  if (!ci || ci->type() != PhContainerType::Sequential || from == to)
    return std::nullopt;
  const int count = static_cast<int>(ci->getSize(ptr));
  if (from < 0 || from >= count || to < 0 || to >= count)
    return std::nullopt;
  const int step = from < to ? 1 : -1;
  const PhVariant moved = ci->getAt(ptr, static_cast<size_t>(from));
  for (int row = from; row != to; row += step)
    if (!phSetContainerElementAt(
            ci, ptr, row, ci->getAt(ptr, static_cast<size_t>(row + step))))
      return std::nullopt;
  if (!phSetContainerElementAt(ci, ptr, to, moved))
    return std::nullopt;
  return cur;
}

std::optional<PhVariant> phListElementSet(void *object, PhTypeInfo *type,
                                          const std::string &propName,
                                          int index, const PhVariant &value) {
  PhVariant cur;
  void *ptr = nullptr;
  auto *ci = phResolveListProperty(object, type, propName, cur, ptr);
  if (!ci || !phSetContainerElementAt(ci, ptr, index, value))
    return std::nullopt;
  return cur;
}

std::optional<PhVariant> phListKeyRenamed(void *object, PhTypeInfo *type,
                                          const std::string &propName,
                                          int index, const std::string &key) {
  PhVariant cur;
  void *ptr = nullptr;
  auto *ci = phResolveListProperty(object, type, propName, cur, ptr);
  if (!ci || ci->type() != PhContainerType::Associative)
    return std::nullopt;
  const std::vector<PhVariant> keys = ci->getKeys(ptr);
  if (index < 0 || index >= static_cast<int>(keys.size()) || key.empty())
    return std::nullopt;
  const PhVariant &old = keys[static_cast<size_t>(index)];
  if (old.toString() == key)
    return std::nullopt;
  // A name already taken would swallow the entry that has it.
  if (ci->hasKey(ptr, PhVariant(key)))
    return std::nullopt;
  const PhVariant value = ci->getValue(ptr, old);
  ci->eraseKey(ptr, old);
  ci->setValue(ptr, PhVariant(key), value);
  return cur;
}

std::optional<PhScenePropertyEdit>
phAsPropertyEdit(PhObject *object, std::string propName,
                 std::optional<PhVariant> value) {
  if (!object || !value)
    return std::nullopt;
  return PhScenePropertyEdit{PhRef<PhObject>(object), std::move(propName),
                             std::move(*value)};
}

PhVariant phListRowFromQml(const QVariant &value) {
  return value.typeId() == QMetaType::QString
             ? PhVariant(value.toString().toStdString())
             : PhVariant();
}

std::optional<PhScenePropertyEdit>
phMakeListResizeEdit(PhObject *comp, std::string propName, bool append,
                     int eraseIndex, const PhVariant &row) {
  auto value = comp ? phListResized(comp, comp->typeInfo(), propName, append,
                                    eraseIndex, row)
                    : std::nullopt;
  return phAsPropertyEdit(comp, std::move(propName), std::move(value));
}

std::optional<PhScenePropertyEdit>
phMakeListMoveEdit(PhObject *comp, std::string propName, int from, int to) {
  auto value = comp ? phListMoved(comp, comp->typeInfo(), propName, from, to)
                    : std::nullopt;
  return phAsPropertyEdit(comp, std::move(propName), std::move(value));
}

std::optional<PhScenePropertyEdit>
phMakeListStringElementEdit(PhObject *comp, std::string propName, int index,
                            const std::string &id) {
  auto value = comp ? phListElementSet(comp, comp->typeInfo(), propName, index,
                                       PhVariant(id))
                    : std::nullopt;
  return phAsPropertyEdit(comp, std::move(propName), std::move(value));
}

std::optional<PhScenePropertyEdit> phMakeMapKeyEdit(PhObject *comp,
                                                    std::string propName,
                                                    int index,
                                                    const std::string &key) {
  auto value =
      comp ? phListKeyRenamed(comp, comp->typeInfo(), propName, index, key)
           : std::nullopt;
  return phAsPropertyEdit(comp, std::move(propName), std::move(value));
}
