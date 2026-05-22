#pragma once

#include "PhApi.hpp"
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

// Forward declarations
class PhVariant;

class PH_API PhMethodInfo {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // --- Construction & Lifetime ---
  PhMethodInfo();
  ~PhMethodInfo();

  // --- Copy & Move Semantics ---
  PhMethodInfo(const PhMethodInfo &other);
  PhMethodInfo &operator=(const PhMethodInfo &other);
  PhMethodInfo(PhMethodInfo &&) noexcept;
  PhMethodInfo &operator=(PhMethodInfo &&) noexcept;

  // --- Public Interface ---
  PhVariant call(void *object, std::span<const PhVariant> args) const;

  // --- Accessors ---
  const std::string &getName() const;
  void setName(const std::string &name);

  const std::type_info *getReturnType() const;
  void setReturnType(const std::type_info *type);

  bool isConst() const;
  void setConst(bool isConst);

  bool isStatic() const;
  void setStatic(bool isStatic);

  const std::vector<const std::type_info *> &getParameterTypes() const;
  void setParameterTypes(const std::vector<const std::type_info *> &types);

  const std::vector<PhVariant> &getDefaultArguments() const;
  void setDefaultArguments(const std::vector<PhVariant> &args);

  void setInvoke(std::function<PhVariant(void *, PhVariant *, size_t)> func);

  void addMetadata(std::string_view key, const PhVariant &value);
  PhVariant getMetadata(std::string_view key) const;
  bool hasMetadata(std::string_view key) const;
  std::vector<std::string> getMetadataKeys() const;
};
