#pragma once

#include "PhApi.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

enum class PhParameterDirection {
  In,
  Out,
  InOut,
};

class PH_API PhParameterInfo {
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

  const std::string &getName() const;
  void setName(std::string name);

  const std::type_info *getType() const;
  void setType(const std::type_info *type);

  PhParameterDirection getDirection() const;
  void setDirection(PhParameterDirection direction);

  bool hasDefaultValue() const;
  const PhVariant &getDefaultValue() const;
  void setDefaultValue(PhVariant value);
  void clearDefaultValue();

  void addMetadata(std::string_view key, PhVariant value);
  PhVariant getMetadata(std::string_view key) const;
  bool hasMetadata(std::string_view key) const;
  std::vector<std::string> getMetadataKeys() const;
};
