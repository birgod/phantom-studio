#include "reflection/PhVariantCast.hpp"

#include "reflection/PhPropertyInfo.hpp"

namespace PhVariantCast {

PhObjectCast toObject(const PhVariant &value, PhTypeInfo *target,
                      const std::type_info &exact) {
  if (value.isObjectRef() && target)
    if (auto object = value.objectRef()) {
      PhTypeInfo *actual = PhTypeRegistry::findType(&value.typeInfo());
      if (actual && actual->isDerivedFrom(target))
        if (void *adjusted = actual->castTo(object.get(), target))
          return {adjusted, std::move(object)};
    }
  void *pointer = toRaw(value, target);
  if (!pointer && value.typeInfo() == exact)
    pointer = value.isRawRef() ? value.rawPtr() : value.objectRef().get();
  return {pointer, nullptr};
}

bool fillFields(PhTypeInfo *type, void *object,
                const std::map<std::string, PhVariant> &fields) {
  if (!type || !object)
    return false;
  for (const auto &[name, value] : fields) {
    void *owner = object;
    PhPropertyInfo *property = type->resolveProperty(name, object, &owner);
    if (!property || property->isReadOnly())
      return false;
    property->setValue(owner, value);
  }
  return true;
}

} // namespace PhVariantCast
