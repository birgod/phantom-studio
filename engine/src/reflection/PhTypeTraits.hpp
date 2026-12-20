#pragma once

#include "reflection/PhApi.hpp"

#include <array>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#include <cxxabi.h>
#endif

// The reflected reference types (core/PhRef.hpp), declared rather than
// included so reflection does not depend on core.
template <typename T> class PhRef;
class PhObject;
class PhVariant;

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
  // this, base lookups like findType("Resource") fail on Windows.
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

// A type's compiler name, demangled as above. ⚠️ Asked of the engine, never
// of type_info::name() outside it: MSVC's name() keeps the text it makes in a
// list belonging to the module that called it, and stores the pointer in the
// type_info itself. The Python plugin asked it of the engine's typeid(char);
// once the plugin was unloaded (PhEngine::finalize), that type_info pointed at
// freed memory, and the next name() on it -- from anywhere -- read it.
//
// std::string reads "string" wherever it appears (`vector<string>` too): the
// compiler's spelling differs on every standard library, and bindings and
// generated APIs read this name.
PH_API std::string nameOf(const std::type_info &type);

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

// The integer types, char aside: char is text, and typeid tells it apart from
// both of its signed forms.
template <typename T>
concept Integer =
    std::is_same_v<T, signed char> || std::is_same_v<T, unsigned char> ||
    std::is_same_v<T, short> || std::is_same_v<T, unsigned short> ||
    std::is_same_v<T, int> || std::is_same_v<T, unsigned int> ||
    std::is_same_v<T, long> || std::is_same_v<T, unsigned long> ||
    std::is_same_v<T, long long> || std::is_same_v<T, unsigned long long>;

// An integer named the same on every platform: by its size and sign, as Linux
// and macOS on 64 bits spell it -- int8_t is signed char, int16_t short,
// int32_t int, int64_t long, each with "unsigned " for its unsigned twin. The
// compiler's own name differs (MSVC says __int64, and its long is 32 bits),
// and what reflection names a type is what every binding, generated API and
// saved snapshot reads. Two types of one size share the name: MSVC's long is
// an int, Linux's long long a long.
template <Integer T> std::string integerName() {
  const char *const names[] = {"char", "short", "int", "long"};
  const size_t rank = sizeof(T) == 1   ? 0
                      : sizeof(T) == 2 ? 1
                      : sizeof(T) == 4 ? 2
                                       : 3;
  return std::string(std::is_signed_v<T> ? (rank == 0 ? "signed " : "")
                                         : "unsigned ") +
         names[rank];
}

// The same for a type known only at run time; empty when it is no integer.
inline std::string integerName(const std::type_info &id) {
  std::string name;
  const auto one = [&]<Integer T>() {
    if (name.empty() && id == typeid(T))
      name = integerName<T>();
  };
  one.template operator()<signed char>();
  one.template operator()<unsigned char>();
  one.template operator()<short>();
  one.template operator()<unsigned short>();
  one.template operator()<int>();
  one.template operator()<unsigned int>();
  one.template operator()<long>();
  one.template operator()<unsigned long>();
  one.template operator()<long long>();
  one.template operator()<unsigned long long>();
  return name;
}

template <typename T> inline std::string typeNameOf() {
  if constexpr (Integer<T>)
    return integerName<T>();
  else
    return reflectedName(nameOf(typeid(T)));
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

// The Ph*Ref types, by name, not by shape (element_type plus
// get()/shared()/id()/isValid()): any unrelated type with the same members
// would match too -- and be saved as a reference.
template <typename T, template <typename> class Template>
inline constexpr bool isSpecializationOf = false;
template <typename U, template <typename> class Template>
inline constexpr bool isSpecializationOf<Template<U>, Template> = true;

// A reference to a PhObject, saved by id (PhPropertyInfo::refType). The only
// way a property refers to one.
template <typename T>
concept PhRefPointer = isSpecializationOf<T, ::PhRef>;

// What a property can be a pointer as. std::weak_ptr is not one: nothing is
// carried by it.
template <typename T>
concept AnyPointer = RawPointer<T> || SharedPointer<T> || PhRefPointer<T>;

// A pointer whose target is a PhObject (or derives from one). Asked when a
// property is registered, by which point both types are complete.
template <typename T>
concept ObjectPointee = std::is_base_of_v<::PhObject, std::remove_cv_t<T>>;

// A reference to a PhObject as an element of a container: containers do not
// take PhRef, so a list of references shares the ownership of each.
template <typename T> inline constexpr bool isObjectReference = false;
template <typename T>
inline constexpr bool isObjectReference<std::shared_ptr<T>> = ObjectPointee<T>;
template <typename T>
concept ObjectReference = isObjectReference<T>;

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

template <PhRefPointer T> struct pointer_element_type<T> {
  using type = typename T::element_type;
};

template <typename T>
using pointer_element_type_t = typename pointer_element_type<T>::type;

template <typename T> inline constexpr bool isFixedArray = false;
template <typename E, size_t N>
inline constexpr bool isFixedArray<std::array<E, N>> = true;

// So many values and no more (std::array). To reflection it is the list of
// them, std::vector of its element.
template <typename T>
concept FixedArray = isFixedArray<T>;

// Gets the underlying reflected type, unwrapping smart pointers.
template <typename T> struct get_reflected_type {
  using type = T;
};

template <FixedArray T> struct get_reflected_type<T> {
  using type = std::vector<typename T::value_type>;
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

// A reflected value object stored directly in a container (e.g. PhVector2f,
// PhSplineKnot2f). PhVariant only holds objects by pointer, so these elements
// are boxed into a shared_ptr on read and copied back out on write.
template <typename T>
concept PhContainerValueObject =
    std::is_class_v<T> && !std::is_same_v<T, std::string> &&
    !std::is_same_v<T, ::PhVariant> && !PhTypeTraits::AnyPointer<T> &&
    !PhTypeTraits::SharedPointer<T>;

template <typename T>
concept SequentialContainer = requires(T t) {
  { t.begin() } -> std::input_or_output_iterator;
  { t.end() } -> std::input_or_output_iterator;
  { t.size() } -> std::convertible_to<size_t>;
  typename T::value_type;
  requires !requires { typename T::key_type; };
  requires !PhTypeTraits::FixedArray<T>;
  requires !std::is_same_v<T, std::string>;
  requires !std::is_same_v<T, std::wstring>;
  requires !std::is_same_v<T, std::u8string>;
  requires !std::is_same_v<T, std::u16string>;
  requires !std::is_same_v<T, std::u32string>;
};

template <typename T>
concept AssociativeContainer = requires(T t) {
  { t.begin() } -> std::input_or_output_iterator;
  { t.end() } -> std::input_or_output_iterator;
  { t.size() } -> std::convertible_to<size_t>;
  typename T::key_type;
  typename T::mapped_type;
  requires !std::is_same_v<T, std::string>;
};

template <typename T>
concept SetContainer = requires(T t) {
  { t.begin() } -> std::input_or_output_iterator;
  { t.end() } -> std::input_or_output_iterator;
  { t.size() } -> std::convertible_to<size_t>;
  typename T::key_type;
  requires !requires { typename T::mapped_type; };
};
