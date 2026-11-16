#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhCallableInfo.hpp"

#include <functional>
#include <memory>

// Forward declarations
class PhVariant;
class PhTypeInfo;

class PH_API PhConstructorInfo : public PhCallableInfo {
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

  void setConstruct(std::function<PhVariant(PhVariant *, size_t)> func);
};
