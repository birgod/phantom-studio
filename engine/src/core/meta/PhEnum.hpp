#pragma once

#include "PhEnumInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <type_traits>

template <typename E>
  requires std::is_enum_v<E>
class PhEnum {
private:
  PhEnumInfo *_enumInfo;

public:
  explicit PhEnum(std::string_view name) {
    _enumInfo = PhTypeRegistry::registerEnum<E>(name);
    // Ensure a PhTypeInfo exists for this enum so that property type
    // lookups (prop->getType()->isEnum()) work regardless of registration order
    auto *typeInfo = PhTypeRegistry::getType<E>();
    if (!typeInfo)
      typeInfo = PhTypeRegistry::registerType<E>(name);
    typeInfo->setEnumInfo(_enumInfo);
  }

  PhEnum &value(std::string_view name, E val) {
    _enumInfo->addValue(name, static_cast<int64_t>(val));
    return *this;
  }

  PhEnum &flags() {
    _enumInfo->setIsFlags(true);
    return *this;
  }

  PhEnumInfo *getEnumInfo() const { return _enumInfo; }
};
