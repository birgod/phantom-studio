#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

class PhTypeInfo;

class PH_API PhEnumInfo {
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

  void addValue(std::string_view name, int64_t value);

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

  std::vector<std::pair<std::string, int64_t>> getValues() const;
};
