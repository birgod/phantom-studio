#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <string>
#include <string_view>
#include <typeindex>
#include <utility>
#include <vector>

class PhTypeInfo;

class PH_API PhEnumInfo {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // --- Constructor & Destructor ---
  PhEnumInfo(std::string_view name, std::type_index typeIndex,
             std::type_index underlyingType);
  ~PhEnumInfo();

  // Prevent copying and moving (enum info is typically singleton per type)
  PhEnumInfo(const PhEnumInfo &) = delete;
  PhEnumInfo &operator=(const PhEnumInfo &) = delete;
  PhEnumInfo(PhEnumInfo &&) = delete;
  PhEnumInfo &operator=(PhEnumInfo &&) = delete;

  // --- Value Registration ---
  void addValue(std::string_view name, int64_t value);

  // --- String Conversion ---
  std::string toString(int64_t value) const;
  int64_t fromString(std::string_view str) const;

  // --- Validation ---
  bool isValid(int64_t value) const;

  // --- Properties ---
  void setIsFlags(bool isFlags);
  bool isFlags() const;

  void setParentType(PhTypeInfo *parent);
  PhTypeInfo *getParentType() const;
  bool isInnerEnum() const;

  const std::string &getName() const;
  std::type_index getTypeIndex() const;
  std::type_index getUnderlyingTypeIndex() const;

  // --- PhVariant Integration ---
  PhVariant toVariant(int64_t value) const;
  int64_t fromVariant(const PhVariant &var) const;

  // --- Get All Values ---
  std::vector<std::pair<std::string, int64_t>> getValues() const;
};
