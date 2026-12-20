#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMetadataHolder.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

class PhEnumInfo;
class PhTypeInfo;

class PH_API PhParameterInfo : public PhMetadataHolder {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhParameterInfo();
  ~PhParameterInfo();

  PhParameterInfo(const PhParameterInfo &other);
  PhParameterInfo &operator=(const PhParameterInfo &other);
  PhParameterInfo(PhParameterInfo &&) noexcept;
  PhParameterInfo &operator=(PhParameterInfo &&) noexcept;

  const std::string &name() const;
  void setName(std::string name);

  // The declared type in both representations: the typeid drives argument
  // matching (PhVariant compares against it), the PhTypeInfo is what bindings
  // describe. Resolution is lazy, so a type registered after this parameter was
  // declared still resolves.
  const std::type_info *typeId() const;
  void setTypeId(const std::type_info *typeId);
  PhTypeInfo *type() const;
  // For a declaration that has the type itself, a script's. The typeid is null
  // for a dynamic one: they all share theirs, which says nothing to match.
  void setType(PhTypeInfo *type);
  // The enum it takes a value of, or null.
  PhEnumInfo *enumInfo() const;

  bool hasDefaultValue() const;
  const PhVariant &defaultValue() const;
  void setDefaultValue(PhVariant value);
  void clearDefaultValue();
};
