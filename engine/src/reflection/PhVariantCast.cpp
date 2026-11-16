#include "reflection/PhVariantCast.hpp"

#include "reflection/PhPropertyInfo.hpp"

namespace PhVariantCast {

bool fillFields(PhTypeInfo *type, void *object,
                const std::map<std::string, PhVariant> &fields) {
  if (!type || !object)
    return false;
  for (const auto &[name, value] : fields) {
    void *owner = object;
    PhPropertyInfo *property = type->findProperty(name, object, &owner);
    if (!property || property->isReadOnly())
      return false;
    property->setValue(owner, value);
  }
  return true;
}

} // namespace PhVariantCast
