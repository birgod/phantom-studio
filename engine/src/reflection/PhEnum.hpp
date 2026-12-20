#pragma once

#include "reflection/PhDeclared.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <type_traits>

// The values of an enum, whether it stands by itself (PhEnum) or is declared
// inside a type (PhType::beginEnum).
template <typename Builder, typename E>
  requires std::is_enum_v<E>
class PhEnumValues {
private:
  PhEnumInfo *_enumInfo;

protected:
  explicit PhEnumValues(std::string_view name)
      : _enumInfo(PhTypeRegistry::registerEnum<E>(name)) {}

public:
  PhDeclared<Builder, PhEnumValueInfo> value(std::string_view name, E value) {
    return {static_cast<const Builder &>(*this),
            &_enumInfo->addValue(name, static_cast<int64_t>(value))};
  }

  Builder &flags() {
    _enumInfo->setIsFlags(true);
    return static_cast<Builder &>(*this);
  }

  PhEnumInfo *enumInfo() const { return _enumInfo; }
};

template <typename E> class PhEnum : public PhEnumValues<PhEnum<E>, E> {
public:
  explicit PhEnum(std::string_view name) : PhEnumValues<PhEnum<E>, E>(name) {}

  // Declares which namespace this enum belongs to, mirroring PhType::module().
  PhEnum &module(std::string_view name) {
    PhTypeRegistry::registerModule(name)->addType(PhTypeRegistry::getType<E>());
    return *this;
  }
};
