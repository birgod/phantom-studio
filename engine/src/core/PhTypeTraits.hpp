#pragma once

#include "PhClass.hpp"
#include <string>
#include <string_view>
#include <type_traits>

namespace PhTypeTraits {

template <typename T>
concept PhClassDerived = std::derived_from<T, PhClass>;

template <typename T>
concept Reflectable = requires {
  typename T;
  { T() };
};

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

template <typename T> using decay_t = std::decay_t<T>;

template <typename T>
concept PhVariantCompatible = requires(T t) {
  PhVariant(t);
  { PhVariant().getValue<T>() } -> std::same_as<T>;
};
} // namespace PhTypeTraits
