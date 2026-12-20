#pragma once

#include "reflection/PhCallableBuilder.hpp"
#include "reflection/PhDeclared.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhTypeTraits.hpp"

#include <string_view>
#include <type_traits>

// Declares constants, free functions and type membership for a namespace:
//
//   PH_REGISTRATION {
//     PhModule("Math")
//         .constant("PI", PH_PI_D)
//         .function("deg2rad", &deg2rad<double>).params({"degrees"})
//         .type<PhVector3f>();
//   }
//
// Repeated construction with the same name extends the same module, so
// declarations can live next to the code they describe.
class PhModule {
private:
  PhModuleInfo *_moduleInfo;

  template <typename T> static PhTypeInfo *ensureTypeRegistered() {
    PhTypeInfo *type = PhTypeRegistry::getType<T>();
    if (!type)
      type = PhTypeRegistry::registerProvisionalType<T>(
          PhTypeTraits::typeNameOf<T>());
    return type;
  }

public:
  explicit PhModule(std::string_view name)
      : _moduleInfo(PhTypeRegistry::registerModule(name)) {}

  template <typename T>
  PhDeclared<PhModule, PhConstantInfo> constant(std::string_view name,
                                                T value) {
    using D = std::decay_t<T>;
    _moduleInfo->addConstant(
        PhConstantInfo(name, PhVariant(value),
                       PhTypeRegistry::kindOf<D>() == PhTypeKind::Class
                           ? PhTypeRegistry::getType<D>()
                           : ensureTypeRegistered<D>()));
    return {*this, _moduleInfo->findConstant(name)};
  }

  template <typename RetType, typename... Args>
  PhDeclared<PhModule, PhMethodInfo> function(std::string_view name,
                                              RetType (*funcPtr)(Args...)) {
    _moduleInfo->addFunction(
        PhReflectionDetail::makeFunctionInfo(name, funcPtr));
    return {*this, _moduleInfo->findFunction(name)};
  }

  // Declares that a type belongs to this module. The type registry still owns
  // it; this only records where bindings should surface it.
  template <typename T> PhModule &type() {
    _moduleInfo->addType(ensureTypeRegistered<T>());
    return *this;
  }

  template <typename V>
  PhModule &moduleMeta(const PhMetaKey<V> &key,
                       typename PhMetaKey<V>::Argument value) {
    _moduleInfo->setMeta(key, value);
    return *this;
  }

  PhModuleInfo *moduleInfo() const { return _moduleInfo; }
};
