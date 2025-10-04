#pragma once

#include "PhApi.hpp"
#include <functional>
#include <memory>
#include <typeinfo>
#include <vector>

// Forward declarations
class PhVariant;
class PhTypeInfo;

struct PH_API PhConstructorInfo {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // --- Construction & Lifetime ---
  PhConstructorInfo();
  ~PhConstructorInfo();

  // --- Copy & Move Semantics ---
  PhConstructorInfo(const PhConstructorInfo &other);
  PhConstructorInfo &operator=(const PhConstructorInfo &other);
  PhConstructorInfo(PhConstructorInfo &&) noexcept;
  PhConstructorInfo &operator=(PhConstructorInfo &&) noexcept;

  // --- Public Interface ---
  PhVariant construct(PhVariant *args, size_t argCount) const;

  // --- Accessors ---
  size_t getParameterCount() const;

  const std::vector<const std::type_info *> &getParameterTypes() const;
  void setParameterTypes(const std::vector<const std::type_info *> &types);

  const std::vector<PhVariant> &getDefaultArguments() const;
  void setDefaultArguments(const std::vector<PhVariant> &args);

  void setConstruct(std::function<PhVariant(PhVariant *, size_t)> func);
};
