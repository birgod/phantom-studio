#pragma once

#include <cctype>

#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>

#if defined(__GNUC__) || defined(__clang__)
#include <cxxabi.h>
#endif

// The reflected reference types (core/PhRef.hpp), declared rather than
// included so reflection does not depend on core.
template <typename T> class PhSharedRef;
template <typename T> class PhRef;
template <typename T> class PhWeakRef;
class PhObject;

namespace PhTypeTraits {

// Demangle a C++ mangled type name.
// On GCC/Clang: uses __cxa_demangle. On MSVC: name() is already readable.
inline std::string demangle(const char *mangledName) {
#if defined(__GNUC__) || defined(__clang__)
  int status = 0;
  char *demangled = abi::__cxa_demangle(mangledName, nullptr, nullptr, &status);
  if (status == 0 && demangled) {
    std::string result(demangled);
    ::free(demangled);
    return result;
  }
  return mangledName;
#else
  // MSVC's typeid(T).name() yields a readable but class-key-prefixed form such
  // as "class PhResource" or "struct Foo". GCC/Clang demangle to the bare
  // "Resource". Strip the leading class-key so type names match across
  // compilers and against the explicit names used in PH_REGISTRATION; without
  // this, base lookups like getTypeByName("Resource") fail on Windows.
  std::string name(mangledName);
  for (std::string_view prefix : {"class ", "struct ", "enum ", "union "}) {
    if (name.compare(0, prefix.size(), prefix) == 0) {
      name.erase(0, prefix.size());
      break;
    }
  }
  return name;
#endif
}

// The reflected name of a C++ type: its own name without the vendor prefix.
//
// `PhComponent3d` is registered, serialized and imported as `Component3d`. The
// prefix is how C++ keeps one flat namespace apart; reflection has real
// modules (`Scene3d.Component3d`), so repeating it there says the same thing
// twice -- and every binding would have to strip it again, which is the exact
// duplication the module names avoid by carrying no vendor layer either.
//
// Stripped in one place, because a name derived here (a reference's target
// type, a container's element) has to match a name written in PH_REGISTRATION.
inline std::string reflectedName(std::string name) {
  if (name.size() > 2 && name[0] == 'P' && name[1] == 'h' &&
      std::isupper(static_cast<unsigned char>(name[2])))
    name.erase(0, 2);
  return name;
}

template <typename T> inline std::string typeNameOf() {
  return reflectedName(demangle(typeid(T).name()));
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

// The Ph*Ref types, by name. These used to be matched by shape (element_type
// plus get()/shared()/getId()/isValid()), which any unrelated type with the
// same members would have matched too -- and been saved as a reference.
template <typename T, template <typename> class Template>
inline constexpr bool isSpecializationOf = false;
template <typename U, template <typename> class Template>
inline constexpr bool isSpecializationOf<Template<U>, Template> = true;

// An asset reference: keeps it alive, saved by id (PhMeta::RefType).
template <typename T>
concept PhSharedRefPointer = isSpecializationOf<T, ::PhSharedRef>;

// A scene object reference that serializes by id.
template <typename T>
concept PhRefPointer = isSpecializationOf<T, ::PhRef>;

// A runtime-only weak reference to a PhObject. Never a property: known here
// only so registering one can be refused.
template <typename T>
concept PhWeakRefPointer = isSpecializationOf<T, ::PhWeakRef>;

// A saved reference: PhRef<T> to a scene object, PhSharedRef<T> to an asset.
// The only way a property refers to a PhObject.
template <typename T>
concept ReferencePointer = PhSharedRefPointer<T> || PhRefPointer<T>;

// What a property can be a pointer as. std::weak_ptr is not one: nothing is
// carried by it.
template <typename T>
concept AnyPointer = RawPointer<T> || SharedPointer<T> || ReferencePointer<T>;

// A pointer whose target is a PhObject (or derives from one). Asked when a
// property is registered, by which point both types are complete.
template <typename T>
concept ObjectPointee = std::is_base_of_v<::PhObject, std::remove_cv_t<T>>;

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

template <ReferencePointer T> struct pointer_element_type<T> {
  using type = typename T::element_type;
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
