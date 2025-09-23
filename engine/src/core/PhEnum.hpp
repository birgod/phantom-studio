#pragma once

#include "PhApi.hpp"
#include "PhEnumInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <type_traits>

template <typename E>
  requires std::is_enum_v<E>
class PH_API PhEnum {
private:
  PhEnumInfo *_enumInfo;

public:
  explicit PhEnum(std::string_view name) {
    using UnderlyingType = std::underlying_type_t<E>;
    _enumInfo = PhTypeRegistry::registerEnum<E>(name, typeid(UnderlyingType));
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
