#pragma once

#include "reflection/PhCallableBuilder.hpp"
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
  PhConstantInfo *_lastConstant = nullptr;
  PhMethodInfo *_lastFunction = nullptr;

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

  template <typename T> PhModule &constant(std::string_view name, T value) {
    using D = std::decay_t<T>;
    _moduleInfo->addConstant(
        PhConstantInfo(name, PhVariant(value),
                       PhTypeRegistry::kindOf<D>() == PhTypeKind::Class
                           ? PhTypeRegistry::getType<D>()
                           : ensureTypeRegistered<D>()));
    _lastConstant = _moduleInfo->getConstant(name);
    _lastFunction = nullptr;
    return *this;
  }

  template <typename RetType, typename... Args>
  PhModule &function(std::string_view name, RetType (*funcPtr)(Args...)) {
    _moduleInfo->addFunction(
        PhReflectionDetail::makeFunctionInfo(name, funcPtr));
    _lastFunction = _moduleInfo->getFunction(name);
    _lastConstant = nullptr;
    return *this;
  }

  // Declares that a type belongs to this module. The type registry still owns
  // it; this only records where bindings should surface it.
  template <typename T> PhModule &type() {
    _moduleInfo->addType(ensureTypeRegistered<T>());
    return *this;
  }

  PhModule &params(std::initializer_list<std::string_view> names) {
    if (!_lastFunction)
      return *this;
    auto parameters = _lastFunction->getParameters();
    size_t index = 0;
    for (std::string_view name : names) {
      if (index >= parameters.size())
        break;
      parameters[index].setName(std::string(name));
      ++index;
    }
    _lastFunction->setParameters(std::move(parameters));
    return *this;
  }

  PhModule &defaults(std::initializer_list<PhVariant> defaults) {
    if (_lastFunction)
      _lastFunction->setDefaultArguments(defaults);
    return *this;
  }

  // Annotates whichever constant or function was declared last.
  PhModule &meta(std::string_view key, PhVariant value) {
    if (_lastFunction)
      _lastFunction->addMetadata(key, std::move(value));
    else if (_lastConstant)
      _lastConstant->addMetadata(key, std::move(value));
    return *this;
  }

  PhModule &module_meta(std::string_view key, PhVariant value) {
    _moduleInfo->addMetadata(key, std::move(value));
    return *this;
  }

  PhModuleInfo *getModuleInfo() const { return _moduleInfo; }
};
