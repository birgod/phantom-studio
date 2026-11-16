#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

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

// The object a variant holds, as `target` (following inheritance), and what
// owns it: the variant's shared ownership when it holds the object that way,
// nothing for a borrowed pointer. An object of a class reflection does not
// know is taken when it is held as exactly `exact`. What a reference property
// is set from, worked out here once rather than in every property's setter.
struct PhObjectCast {
  void *pointer = nullptr;
  std::shared_ptr<void> owner;
};
PH_API PhObjectCast toObject(const PhVariant &value, PhTypeInfo *target,
                             const std::type_info &exact);

// An element, from a variant that holds it loosely: text for a string, any
// number for a number. What a container arriving from outside is made of.
template <typename T> std::optional<T> element(const PhVariant &value) {
  if constexpr (std::is_same_v<T, PhVariant>) {
    return value;
  } else if constexpr (std::is_same_v<T, std::string>) {
    if (!value.isString())
      return std::nullopt;
    return value.toString();
  } else if constexpr (std::is_same_v<T, bool>) {
    if (!value.isBool() && !value.isNumeric())
      return std::nullopt;
    return value.toBool();
  } else if constexpr (std::is_integral_v<T>) {
    if (!value.isNumeric() && !value.isBool())
      return std::nullopt;
    return static_cast<T>(value.toInteger());
  } else if constexpr (std::is_floating_point_v<T>) {
    if (!value.isNumeric())
      return std::nullopt;
    return static_cast<T>(value.toReal());
  } else {
    if (auto held = value.getAs<T>())
      return *held;
    return std::nullopt;
  }
}

// A value of a reflected type (a vector, a colour, a record) filled from the
// loose map a binding hands over -- a script's dict, a JSON object -- field by
// field through the type's own properties, so a field that is itself a value
// is filled the same way. The map is the whole value: a field it does not name
// keeps what `object` already holds. False when the type is not reflected or a
// name is not one of its writable fields.
PH_API bool fillFields(PhTypeInfo *type, void *object,
                       const std::map<std::string, PhVariant> &fields);

// A container of C's own type, from the loose one a binding hands over: a
// script's dict or list, a JSON object or array, all of which arrive as
// PhVariant elements. Nullopt when an element is not what C holds -- half a
// map is not a map.
template <typename C> std::optional<C> container(const PhVariant &value) {
  if constexpr (requires { typename C::mapped_type; }) {
    auto loose = value.getAs<std::map<std::string, PhVariant>>();
    if (!loose)
      return std::nullopt;
    C out;
    for (const auto &[key, looseValue] : *loose) {
      auto k = element<typename C::key_type>(PhVariant(key));
      auto v = element<typename C::mapped_type>(looseValue);
      if (!k || !v)
        return std::nullopt;
      out.emplace(std::move(*k), std::move(*v));
    }
    return out;
  } else if constexpr (requires(C c, typename C::value_type e) {
                         c.push_back(e);
                       }) {
    auto loose = value.getAs<std::vector<PhVariant>>();
    if (!loose)
      return std::nullopt;
    C out;
    for (const auto &looseElement : *loose) {
      auto e = element<typename C::value_type>(looseElement);
      if (!e)
        return std::nullopt;
      out.push_back(std::move(*e));
    }
    return out;
  } else {
    return std::nullopt;
  }
}

} // namespace PhVariantCast
