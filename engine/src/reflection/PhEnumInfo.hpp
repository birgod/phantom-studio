#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMetadataHolder.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

class PhTypeInfo;

// One declared enumerator. Carries metadata so bindings and the editor can be
// told a display label, an icon or a deprecation without a side table.
class PH_API PhEnumValueInfo : public PhMetadataHolder {
public:
  PhEnumValueInfo(std::string_view name, int64_t value);

  const std::string &getName() const;
  int64_t getValue() const;

private:
  std::string _name;
  int64_t _value = 0;
};

class PH_API PhEnumInfo : public PhMetadataHolder {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEnumInfo(std::string_view name, const std::type_info *typeInfo,
             const std::type_info *underlyingType);
  ~PhEnumInfo();

  PhEnumInfo(const PhEnumInfo &) = delete;
  PhEnumInfo &operator=(const PhEnumInfo &) = delete;
  PhEnumInfo(PhEnumInfo &&) noexcept;
  PhEnumInfo &operator=(PhEnumInfo &&) noexcept;

  PhEnumValueInfo &addValue(std::string_view name, int64_t value);
  // For an enum whose declaration can change while the engine runs -- a
  // script's. The info object stays put and is refilled, the way a script
  // class's type is updated in place rather than swapped.
  void clearValues();

  std::string toString(int64_t value) const;
  int64_t fromString(std::string_view str) const;

  bool isValid(int64_t value) const;

  void setIsFlags(bool isFlags);
  bool isFlags() const;

  void setParentType(PhTypeInfo *parent);
  PhTypeInfo *getParentType() const;
  bool isInnerEnum() const;

  const std::string &getName() const;
  const std::type_info &getTypeInfo() const;
  const std::type_info &getUnderlyingTypeInfo() const;

  PhVariant toVariant(int64_t value) const;
  int64_t fromVariant(const PhVariant &var) const;

  const std::vector<PhEnumValueInfo> &getValues() const;
};
