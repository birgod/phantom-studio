#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhTypeTraits.hpp"
#include "reflection/PhVariant.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

class PhTypeInfo;

// What a PhVariant holds, as a C++ type. A property's setter, a method's
// argument and a container's element all ask here, so a value means the same
// however the member taking it was declared:
//
//   PhVariant          anything
//   bool               a bool or a number
//   a number           a number, a bool, or text that is a number and nothing
//                      else. A fraction given to an integer is dropped; a
//                      number the type cannot hold is refused
//   an enum            a number, or the name of one of its values
//   text               text
//   a reflected class  an object of it or of a class derived from it, or a map
//                      of its fields
//   a container        one of the same type, or a loose list or map (elements
//                      held as PhVariant) whose elements all convert
//   a fixed array      a list of no more elements than it has; those it does
//                      not name are zero
//   a reference        an object of the type or of one derived from it, or
//                      nothing (null, an unset value)
//
// Anything else is refused. ⚠️ A caller that goes on with a default instead
// hides a wrong write behind a plausible value.
namespace PhVariantCast {

// How a converted T is held: a class by a pointer that keeps what the variant
// shares (no copy is made of what it already holds), the rest by value. Both
// are empty when the value is not a T, and read with `*`.
template <typename T>
inline constexpr bool HeldByPointer =
    std::is_class_v<T> && !std::is_same_v<T, std::string> &&
    !std::is_same_v<T, PhVariant> && !PhTypeTraits::AnyPointer<T>;
template <typename T>
using Converted =
    std::conditional_t<HeldByPointer<T>, std::shared_ptr<T>, std::optional<T>>;

// An object a variant holds, as the type asked for, and what owns it: nothing
// when the variant only borrows it.
struct ObjectView {
  void *pointer = nullptr;
  std::shared_ptr<void> owner;
};
// Follows inheritance, adjusting the pointer. An object of a class reflection
// does not know is taken when it is exactly the type asked for.
PH_API ObjectView toObject(const PhVariant &value,
                           const std::type_info &wanted);

// No object at all, as against one of another type: null, unset, or a pointer
// to nothing.
PH_API bool isNothing(const PhVariant &value);

// The scalars, worked out once here rather than in every setter.
PH_API std::optional<int64_t> toSigned(const PhVariant &value);
PH_API std::optional<uint64_t> toUnsigned(const PhVariant &value);
PH_API std::optional<double> toReal(const PhVariant &value);
PH_API std::optional<int64_t> toEnum(const PhVariant &value,
                                     const std::type_info &type);

// Fills the fields of a reflected value (a vector, a colour, a record) from the
// loose map a binding hands over -- a script's dict, a JSON object. A field
// the map does not name keeps what `object` holds. False when the type is not
// reflected, a name is not one of its writable fields, or a field refuses its
// value.
PH_API bool fillFields(const std::type_info &type, void *object,
                       const std::map<std::string, PhVariant> &fields);

// What a value is, as reflection names it: for saying why one was refused.
PH_API std::string describe(const PhVariant &value);
PH_API std::string describe(const std::type_info &type);
[[noreturn]] PH_API void refuse(const PhVariant &value,
                                const std::type_info &wanted);

template <typename T> Converted<T> convert(const PhVariant &value);

// A container of C's own type from the loose one a binding hands over. None
// when an element is not what C holds: half a map is not a map.
template <typename C> std::shared_ptr<C> refill(const PhVariant &value) {
  if constexpr (AssociativeContainer<C>) {
    const auto loose = value.getAs<std::map<std::string, PhVariant>>();
    if (!loose)
      return nullptr;
    auto out = std::make_shared<C>();
    for (const auto &[name, entry] : *loose) {
      const auto key = convert<typename C::key_type>(PhVariant(name));
      const auto mapped = convert<typename C::mapped_type>(entry);
      if (!key || !mapped)
        return nullptr;
      out->emplace(*key, *mapped);
    }
    return out;
  } else {
    const auto loose = value.getAs<std::vector<PhVariant>>();
    if (!loose)
      return nullptr;
    auto out = std::make_shared<C>();
    for (const PhVariant &entry : *loose) {
      const auto element = convert<typename C::value_type>(entry);
      if (!element)
        return nullptr;
      out->push_back(*element);
    }
    return out;
  }
}

template <typename T> Converted<T> convert(const PhVariant &value) {
  if constexpr (std::is_same_v<T, PhVariant>) {
    return value;
  } else if constexpr (std::is_same_v<T, std::string>) {
    return value.isString() ? Converted<T>(value.toString()) : std::nullopt;
  } else if constexpr (std::is_same_v<T, bool>) {
    return value.isBool() || value.isNumeric() ? Converted<T>(value.toBool())
                                               : std::nullopt;
  } else if constexpr (std::is_enum_v<T>) {
    const auto number = toEnum(value, typeid(T));
    if (!number || static_cast<int64_t>(static_cast<std::underlying_type_t<T>>(
                       *number)) != *number)
      return std::nullopt;
    return static_cast<T>(*number);
  } else if constexpr (std::is_floating_point_v<T>) {
    const auto number = toReal(value);
    return number ? Converted<T>(static_cast<T>(*number)) : std::nullopt;
  } else if constexpr (std::is_integral_v<T>) {
    const auto number = [&] {
      if constexpr (std::is_signed_v<T>)
        return toSigned(value);
      else
        return toUnsigned(value);
    }();
    if (!number || *number < std::numeric_limits<T>::min() ||
        *number > std::numeric_limits<T>::max())
      return std::nullopt;
    return static_cast<T>(*number);
  } else if constexpr (PhTypeTraits::AnyPointer<T>) {
    using E = PhTypeTraits::pointer_element_type_t<T>;
    if (isNothing(value))
      return T(nullptr);
    auto [pointer, owner] = toObject(value, typeid(E));
    auto *object = static_cast<E *>(pointer);
    if (!object)
      return std::nullopt;
    if constexpr (PhTypeTraits::RawPointer<T>)
      return T(object);
    else if (owner)
      return T(std::shared_ptr<E>(std::move(owner), object));
    // A PhRef watches what is only lent to it; a shared_ptr cannot.
    else if constexpr (PhTypeTraits::PhRefPointer<T>)
      return T(object);
    else
      return std::nullopt;
  } else if constexpr (PhTypeTraits::FixedArray<T>) {
    const auto list = convert<std::vector<typename T::value_type>>(value);
    if (!list || list->size() > std::tuple_size_v<T>)
      return nullptr;
    auto built = std::make_shared<T>();
    std::ranges::copy(*list, built->begin());
    return built;
  } else {
    static_assert(std::is_class_v<T>, "not a type a PhVariant can hold");
    if (auto [pointer, owner] = toObject(value, typeid(T)); pointer)
      return std::shared_ptr<T>(std::move(owner), static_cast<T *>(pointer));
    if constexpr (SequentialContainer<T> || AssociativeContainer<T>) {
      return refill<T>(value);
    } else if constexpr (std::is_default_constructible_v<T>) {
      if (const auto fields = value.getAs<std::map<std::string, PhVariant>>()) {
        auto built = std::make_shared<T>();
        if (fillFields(typeid(T), built.get(), *fields))
          return built;
      }
      return nullptr;
    } else {
      return nullptr;
    }
  }
}

// The same for a caller with nowhere to go without the value: throws, saying
// what was wanted and what came.
template <typename T> Converted<T> require(const PhVariant &value) {
  auto converted = convert<T>(value);
  if (!converted)
    refuse(value, typeid(PhTypeTraits::get_reflected_type_t<T>));
  return converted;
}

} // namespace PhVariantCast
