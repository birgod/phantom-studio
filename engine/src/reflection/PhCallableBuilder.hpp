#pragma once

#include "PhCallableInfo.hpp"
#include "PhContainerInfo.hpp"
#include "PhMethodInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhTypeTraits.hpp"
#include "PhVariant.hpp"
#include <format>
#include <list>
#include <stdexcept>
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

template <typename Container> inline PhTypeInfo *ensureContainerRegistered() {
  auto *containerType = PhTypeRegistry::getType<Container>();
  if (!containerType) {
    containerType =
        PhTypeRegistry::registerType<Container>(containerTypeName<Container>());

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

// A callable described by a function type rather than by a pointer to one.
//
// For contracts the engine states but does not itself implement -- a script
// hook is answered by the script, so there is nothing here to invoke. The
// resulting PhMethodInfo carries the signature and no invoker.
template <typename Signature> struct HookSignature;

template <typename Ret, typename... Args> struct HookSignature<Ret(Args...)> {
  static PhMethodInfo make(std::string_view name) {
    registerContainerArgs<Args...>();
    PhMethodInfo info;
    info.setName(std::string(name));
    info.setReturnTypeId(
        &typeid(PhTypeTraits::get_reflected_type_t<std::decay_t<Ret>>));
    info.setConst(false);
    info.setStatic(false);
    info.setParameters(makeParameterInfos<Args...>());
    return info;
  }
};

template <typename TargetType>
inline decltype(auto) getArgumentFromVariant(const PhVariant &v) {
  using DecayedType = std::decay_t<TargetType>;

  if constexpr (std::is_same_v<DecayedType, PhVariant>) {
    return (const PhVariant &)v;
  } else if constexpr (PhTypeTraits::SmartPointer<DecayedType>) {
    using ContainedType = typename DecayedType::element_type;
    return v.template getAs<ContainedType>();
  } else if constexpr (std::is_pointer_v<DecayedType>) {
    return v.template getValue<TargetType>();
  } else if constexpr (SequentialContainer<DecayedType> ||
                       AssociativeContainer<DecayedType>) {
    auto ptr = v.getAs<DecayedType>();
    if (!ptr) {
      static DecayedType empty;
      return (const DecayedType &)empty;
    }
    return (const DecayedType &)*ptr;
  } else if constexpr (!PhVariantBasicType<DecayedType> &&
                       std::is_class_v<DecayedType>) {
    auto ptr = v.getAs<DecayedType>();
    if (!ptr) {
      throw std::runtime_error(
          std::format("Failed to get object of type '{}' from PhVariant.",
                      PhTypeTraits::typeNameOf<DecayedType>()));
    }
    return *ptr;
  } else {
    return v.template getValue<DecayedType>();
  }
}

template <typename ResultType>
inline PhVariant resultToVariant(ResultType &&result) {
  using D = std::decay_t<ResultType>;
  if constexpr (std::is_void_v<D>) {
    return PhVariant();
  } else if constexpr (std::is_same_v<D, PhVariant>) {
    return std::forward<ResultType>(result);
  } else if constexpr (std::is_pointer_v<D>) {
    return PhVariant(std::forward<ResultType>(result));
  } else if constexpr (PhTypeTraits::SmartPointer<D>) {
    return PhVariant(std::forward<ResultType>(result));
  } else if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
    return PhVariant(std::make_shared<D>(std::forward<ResultType>(result)));
  } else if constexpr (PhVariantBasicType<D>) {
    return PhVariant(std::forward<ResultType>(result));
  } else {
    return PhVariant(std::make_shared<D>(std::forward<ResultType>(result)));
  }
}

// Describe a free function as a static PhMethodInfo. Free functions and static
// member functions are the same thing to every binding layer, so they share one
// representation rather than getting a parallel PhFunctionInfo.
template <typename RetType, typename... Args>
inline PhMethodInfo makeFunctionInfo(std::string_view name,
                                     RetType (*funcPtr)(Args...)) {
  using D = std::decay_t<RetType>;
  if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
    ensureContainerRegistered<D>();
  }
  registerContainerArgs<Args...>();

  PhMethodInfo info;
  info.setName(std::string(name));
  info.setReturnTypeId(&typeid(PhTypeTraits::get_reflected_type_t<RetType>));
  info.setConst(false);
  info.setStatic(true);
  info.setParameters(makeParameterInfos<Args...>());

  info.setInvoke([funcPtr](void *, PhVariant *args, size_t) -> PhVariant {
    return [&]<size_t... Is>(std::index_sequence<Is...>) {
      if constexpr (std::is_void_v<RetType>) {
        funcPtr(getArgumentFromVariant<Args>(args[Is])...);
        return PhVariant();
      } else {
        return resultToVariant(
            funcPtr(getArgumentFromVariant<Args>(args[Is])...));
      }
    }(std::index_sequence_for<Args...>{});
  });

  return info;
}

} // namespace PhReflectionDetail
