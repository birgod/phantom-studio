#pragma once

#include "PhTypeChain.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <memory>

// Inheritance-aware extraction from a PhVariant.
//
// PhVariant::getAs<T>() strict-compares the stored typeid against T, so it
// yields null whenever the live object's actual type is a *subclass* of T --
// true for any polymorphic sub-object held as its abstract base (a physics
// backend's settings resource declared as PhPhysicsSettingsResource, say).
// PhVariant cannot fix this itself: it sits below PhTypeRegistry in the include
// graph and has no way to ask whether one typeid derives from another. This
// lives one layer up, where that answer is available.
//
// Every binding layer needs exactly this, so it is public rather than an
// implementation detail of the type builder.
namespace PhVariantCast {

// Casts to E, following inheritance. The shared_ptr aliasing constructor keeps
// E pointing at the (possibly base-offset-adjusted) subobject while sharing the
// original's control block, so the object's lifetime is unaffected.
template <typename E> std::shared_ptr<E> to(const PhVariant &value) {
  auto object = value.getObjectRef();
  if (!object)
    return nullptr;
  PhTypeInfo *actualType = PhTypeRegistry::getType(&value.getTypeInfo());
  PhTypeInfo *declaredType = PhTypeRegistry::getType<E>();
  if (!actualType || !declaredType || !actualType->isDerivedFrom(declaredType))
    return nullptr;
  void *adjusted = actualType->castTo(object.get(), declaredType);
  if (!adjusted)
    return nullptr;
  return std::shared_ptr<E>(object, static_cast<E *>(adjusted));
}

// Raw-pointer form, for variants holding a borrowed pointer rather than shared
// ownership. Returns null when the variant is not convertible to `target`.
inline void *toRaw(const PhVariant &value, PhTypeInfo *target) {
  if (!target)
    return nullptr;
  void *pointer =
      value.isRawRef() ? value.getRawPtr() : value.getObjectRef().get();
  if (!pointer)
    return nullptr;
  PhTypeInfo *actualType = PhTypeRegistry::getType(&value.getTypeInfo());
  if (!actualType)
    return nullptr;
  return PhTypeChain::upcast(actualType, target, pointer);
}

} // namespace PhVariantCast
