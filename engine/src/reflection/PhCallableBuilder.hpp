#pragma once

#include "reflection/PhCallableInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhMethodInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhTypeTraits.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"

#include <format>
#include <list>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// Turning a C++ callable into reflection data: parameter descriptions, argument
// unpacking and result boxing. Member functions (PhType) and free functions
// (PhModule) differ only in whether an object pointer is involved, so both
// build on these.
namespace PhReflectionDetail {

template <typename Container> inline std::string containerTypeName() {
  if constexpr (requires { typename Container::value_type; }) {
    using ValueType = typename Container::value_type;
    if constexpr (std::is_same_v<Container, std::vector<ValueType>>) {
      return std::format("vector<{}>", PhTypeTraits::typeNameOf<ValueType>());
    }
    if constexpr (std::is_same_v<Container, std::list<ValueType>>) {
      return std::format("list<{}>", PhTypeTraits::typeNameOf<ValueType>());
    }
  }
  return PhTypeTraits::typeNameOf<Container>();
}

template <typename Element> inline void ensureReferredRegistered() {
  if constexpr (PhTypeTraits::ObjectReference<Element>) {
    using Referred = PhTypeTraits::pointer_element_type_t<Element>;
    if (!PhTypeRegistry::isRegistered<Referred>())
      PhTypeRegistry::registerProvisionalType<Referred>(
          PhTypeTraits::typeNameOf<Referred>());
  }
}

template <typename Container> inline PhTypeInfo *ensureContainerRegistered() {
  auto *containerType = PhTypeRegistry::getType<Container>();
  if (!containerType) {
    containerType =
        PhTypeRegistry::registerType<Container>(containerTypeName<Container>());

    // An element that is a reference says what it refers to, whether that is
    // declared yet or not.
    if constexpr (requires { typename Container::mapped_type; })
      ensureReferredRegistered<typename Container::mapped_type>();
    else
      ensureReferredRegistered<typename Container::value_type>();

    if constexpr (SequentialContainer<Container>) {
      containerType->setContainerInfo(
          PhContainerInfo::createSequential<Container>());
    } else if constexpr (AssociativeContainer<Container>) {
      containerType->setContainerInfo(
          PhContainerInfo::createAssociative<Container>());
    }
  }
  return containerType;
}

// Container parameter and return types must exist before they can be described.
template <typename... Args> inline void registerContainerArgs() {
  (
      []() {
        using D = std::decay_t<Args>;
        if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
          ensureContainerRegistered<D>();
        }
      }(),
      ...);
}

template <typename Arg> inline PhParameterInfo makeParameterInfo() {
  PhParameterInfo info;
  info.setTypeId(
      &typeid(PhTypeTraits::get_reflected_type_t<std::decay_t<Arg>>));
  return info;
}

template <typename... Args>
inline std::vector<PhParameterInfo> makeParameterInfos() {
  std::vector<PhParameterInfo> parameters;
  parameters.reserve(sizeof...(Args));
  (parameters.push_back(makeParameterInfo<Args>()), ...);
  return parameters;
}

template <typename ResultType>
inline PhVariant resultToVariant(ResultType &&result) {
  using D = std::decay_t<ResultType>;
  if constexpr (std::is_void_v<D>) {
    return PhVariant();
  } else if constexpr (std::is_same_v<D, PhVariant>) {
    return std::forward<ResultType>(result);
  } else if constexpr (std::is_enum_v<D>) {
    // As its underlying number, the way an argument comes in (PhVariantCast):
    // wrapped as an object, no binding could read it.
    return PhVariant(static_cast<int64_t>(result));
  } else if constexpr (std::is_pointer_v<D>) {
    return PhVariant(std::forward<ResultType>(result));
  } else if constexpr (PhTypeTraits::SmartPointer<D>) {
    return PhVariant(std::forward<ResultType>(result));
  } else if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
    return PhVariant(std::make_shared<D>(std::forward<ResultType>(result)));
  } else if constexpr (PhVariantBasicType<D> || std::is_integral_v<D>) {
    // Every integer as a number: size_t is unsigned long on macOS, not the
    // uint64_t of the basic types, and no binding reads one wrapped as an
    // object.
    return PhVariant(std::forward<ResultType>(result));
  } else {
    return PhVariant(std::make_shared<D>(std::forward<ResultType>(result)));
  }
}

// What a member function's type says, taken apart: R(Args...) and whether it
// is called on a const object.
template <typename Signature> struct SignatureOf;
template <typename Ret, typename... Args> struct SignatureOf<Ret(Args...)> {
  using Plain = Ret(Args...);
  static constexpr bool isConst = false;
};
template <typename Ret, typename... Args>
struct SignatureOf<Ret(Args...) const> : SignatureOf<Ret(Args...)> {
  static constexpr bool isConst = true;
};
template <typename Ret, typename... Args>
struct SignatureOf<Ret(Args...) noexcept> : SignatureOf<Ret(Args...)> {};
template <typename Ret, typename... Args>
struct SignatureOf<Ret(Args...) const noexcept>
    : SignatureOf<Ret(Args...) const> {};

// The one description of something callable, from call(object, args...).
template <typename Ret, typename... Args>
inline PhMethodInfo makeMethodInfo(std::string_view name, bool isConst,
                                   bool isStatic, auto call,
                                   std::type_identity<Ret(Args...)>) {
  registerContainerArgs<Ret, Args...>();

  PhMethodInfo info;
  info.setName(std::string(name));
  info.setReturnTypeId(&typeid(PhTypeTraits::get_reflected_type_t<Ret>));
  info.setConst(isConst);
  info.setStatic(isStatic);
  info.setParameters(makeParameterInfos<Args...>());
  info.setInvoke([call](void *object, PhVariant *args, size_t) -> PhVariant {
    return [&]<size_t... Is>(std::index_sequence<Is...>) -> PhVariant {
      if constexpr (std::is_void_v<Ret>) {
        call(object,
             static_cast<Args>(
                 *PhVariantCast::require<std::decay_t<Args>>(args[Is]))...);
        return PhVariant();
      } else {
        return resultToVariant(
            call(object,
                 static_cast<Args>(*PhVariantCast::require<std::decay_t<Args>>(
                     args[Is]))...));
      }
    }(std::index_sequence_for<Args...>{});
  });
  return info;
}

// A member function of T, or of a base of it, called on a T.
template <typename T, typename Signature, typename Class>
inline PhMethodInfo makeMethodInfo(std::string_view name,
                                   Signature Class::*member) {
  using Form = SignatureOf<Signature>;
  return makeMethodInfo(
      name, Form::isConst, /*isStatic=*/false,
      [member](void *object, auto &&...args) -> decltype(auto) {
        return (static_cast<T *>(object)->*member)(
            std::forward<decltype(args)>(args)...);
      },
      std::type_identity<typename Form::Plain>{});
}

// Free functions and static member functions are the same thing to every
// binding layer, so they share one representation.
template <typename Ret, typename... Args>
inline PhMethodInfo makeFunctionInfo(std::string_view name,
                                     Ret (*function)(Args...)) {
  return makeMethodInfo(
      name, /*isConst=*/false, /*isStatic=*/true,
      [function](void *, auto &&...args) -> decltype(auto) {
        return function(std::forward<decltype(args)>(args)...);
      },
      std::type_identity<Ret(Args...)>{});
}

} // namespace PhReflectionDetail
