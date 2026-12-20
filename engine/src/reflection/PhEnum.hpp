#pragma once

#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <type_traits>

template <typename E>
  requires std::is_enum_v<E>
class PhEnum {
private:
  PhEnumInfo *_enumInfo;
  PhEnumValueInfo *_lastValue = nullptr;

public:
  explicit PhEnum(std::string_view name)
      : _enumInfo(PhTypeRegistry::registerEnum<E>(name)) {}

  PhEnum &value(std::string_view name, E val) {
    _lastValue = &_enumInfo->addValue(name, static_cast<int64_t>(val));
    return *this;
  }

  // Annotates the enumerator declared by the preceding value().
  PhEnum &value_meta(const PhMetaFlag &key) {
    if (_lastValue)
      _lastValue->setMeta(key);
    return *this;
  }
  template <typename V>
  PhEnum &value_meta(const PhMetaKey<V> &key,
                     typename PhMetaKey<V>::Argument value) {
    if (_lastValue)
      _lastValue->setMeta(key, value);
    return *this;
  }

  // Declares which namespace this enum belongs to, mirroring PhType::module().
  PhEnum &module(std::string_view name) {
    if (PhTypeInfo *type = PhTypeRegistry::getType<E>())
      PhTypeRegistry::registerModule(name)->addType(type);
    return *this;
  }

  PhEnum &flags() {
    _enumInfo->setIsFlags(true);
    return *this;
  }

  PhEnumInfo *enumInfo() const { return _enumInfo; }
};
