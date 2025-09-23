#pragma once

#include "PhVariant.hpp"
#include <concepts>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>

namespace PhTypeTraits {

// Concept to identify smart-pointer-like types that have an ::element_type.
template <typename T>
concept SmartPointer = requires { typename T::element_type; };

// Gets the underlying reflected type, unwrapping smart pointers.
template <typename T> struct get_reflected_type {
  using type = T;
};

template <SmartPointer T> struct get_reflected_type<T> {
  using type = typename T::element_type;
};

// Convenience alias for get_reflected_type.
template <typename T>
using get_reflected_type_t = typename get_reflected_type<T>::type;

// Concept to check if a type is default constructible.
template <typename T>
concept Reflectable = requires {
  typename T;
  { T() };
};

// Gets a user-friendly string representation for a given type name.
template <typename T> constexpr std::string_view getTypeName() {
  if constexpr (std::is_same_v<T, void>)
    return "void";
  else if constexpr (std::is_same_v<T, bool>)
    return "bool";
  else if constexpr (std::is_same_v<T, int>)
    return "int";
  else if constexpr (std::is_same_v<T, int64_t>)
    return "int64";
  else if constexpr (std::is_same_v<T, float>)
    return "float";
  else if constexpr (std::is_same_v<T, double>)
    return "double";
  else if constexpr (std::is_same_v<T, std::string>)
    return "string";
  else
    return typeid(T).name();
}

// Alias for std::decay_t.
template <typename T> using decay_t = std::decay_t<T>;

// Concept to check if a type is compatible with PhVariant.
template <typename T>
concept PhVariantCompatible = requires(T t) {
  PhVariant(t);
  { PhVariant().getValue<T>() } -> std::same_as<T>;
};

} // namespace PhTypeTraits
