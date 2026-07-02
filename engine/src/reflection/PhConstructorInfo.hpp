#pragma once

#include "PhApi.hpp"
#include "PhParameterInfo.hpp"
#include <functional>
#include <memory>
#include <typeinfo>
#include <vector>

// Forward declarations
class PhVariant;
class PhTypeInfo;

class PH_API PhConstructorInfo {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhConstructorInfo();
  ~PhConstructorInfo();

  PhConstructorInfo(const PhConstructorInfo &other);
  PhConstructorInfo &operator=(const PhConstructorInfo &other);
  PhConstructorInfo(PhConstructorInfo &&) noexcept;
  PhConstructorInfo &operator=(PhConstructorInfo &&) noexcept;

  PhVariant construct(PhVariant *args, size_t argCount) const;

  size_t getParameterCount() const;

  const std::vector<PhParameterInfo> &getParameters() const;
  void setParameters(std::vector<PhParameterInfo> parameters);

  const std::vector<const std::type_info *> &getParameterTypes() const;
  void setParameterTypes(const std::vector<const std::type_info *> &types);

  const std::vector<PhVariant> &getDefaultArguments() const;
  void setDefaultArguments(const std::vector<PhVariant> &args);

  void setConstruct(std::function<PhVariant(PhVariant *, size_t)> func);
};
