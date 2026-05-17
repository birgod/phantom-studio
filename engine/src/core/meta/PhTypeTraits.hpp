#pragma once

#include <memory>
#include <string>
#include <type_traits>
#include <typeinfo>

#if defined(__GNUC__) || defined(__clang__)
#include <cxxabi.h>
#endif

namespace PhTypeTraits {

// Demangle a C++ mangled type name.
// On GCC/Clang: uses __cxa_demangle. On MSVC: name() is already readable.
inline std::string demangle(const char *mangledName) {
#if defined(__GNUC__) || defined(__clang__)
  int status = 0;
  char *demangled =
      abi::__cxa_demangle(mangledName, nullptr, nullptr, &status);
  if (status == 0 && demangled) {
    std::string result(demangled);
    ::free(demangled);
    return result;
  }
#endif
  return mangledName;
}

template <typename T>
inline std::string typeNameOf() {
  return demangle(typeid(T).name());
}

// Concept to identify smart-pointer-like types that have an ::element_type.
template <typename T>
concept SmartPointer = requires { typename T::element_type; };

// Pointer type detection concepts
template <typename T>
concept RawPointer = std::is_pointer_v<T>;

template <typename T>
concept SharedPointer = requires {
  typename T::element_type;
} && std::is_same_v<T, std::shared_ptr<typename T::element_type>>;

template <typename T>
concept WeakPointer = requires {
  typename T::element_type;
} && std::is_same_v<T, std::weak_ptr<typename T::element_type>>;

template <typename T>
concept AnyPointer = RawPointer<T> || SharedPointer<T> || WeakPointer<T>;

// Extract element type from pointer types
template <typename T> struct pointer_element_type {
  using type = T;
};

template <typename T> struct pointer_element_type<T *> {
  using type = std::remove_cv_t<T>;
};

template <typename T> struct pointer_element_type<std::shared_ptr<T>> {
  using type = T;
};

template <typename T> struct pointer_element_type<std::weak_ptr<T>> {
  using type = T;
};

template <typename T>
using pointer_element_type_t = typename pointer_element_type<T>::type;

// Gets the underlying reflected type, unwrapping smart pointers.
template <typename T> struct get_reflected_type {
  using type = T;
};

template <SmartPointer T> struct get_reflected_type<T> {
  using type = typename T::element_type;
};

template <RawPointer T> struct get_reflected_type<T> {
  using type = std::remove_cv_t<std::remove_pointer_t<T>>;
};

// Convenience alias for get_reflected_type.
template <typename T>
using get_reflected_type_t = typename get_reflected_type<T>::type;

} // namespace PhTypeTraits
