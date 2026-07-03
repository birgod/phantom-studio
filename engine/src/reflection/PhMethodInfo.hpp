#pragma once

#include "PhApi.hpp"
#include "PhParameterInfo.hpp"
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

// Forward declarations
class PhVariant;

struct PH_API PhInvokeResult {
  bool success = false;
  PhVariant value;
  std::string diagnostic;

  static PhInvokeResult ok(PhVariant value = {});
  static PhInvokeResult fail(std::string diagnostic);
};

class PH_API PhMethodInfo {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMethodInfo();
  ~PhMethodInfo();

  PhMethodInfo(const PhMethodInfo &other);
  PhMethodInfo &operator=(const PhMethodInfo &other);
  PhMethodInfo(PhMethodInfo &&) noexcept;
  PhMethodInfo &operator=(PhMethodInfo &&) noexcept;

  PhVariant call(void *object, std::span<const PhVariant> args) const;
  PhInvokeResult tryCall(void *object, std::span<const PhVariant> args) const;

  const std::string &getName() const;
  void setName(const std::string &name);

  const std::type_info *getReturnType() const;
  void setReturnType(const std::type_info *type);

  bool isConst() const;
  void setConst(bool isConst);

  bool isStatic() const;
  void setStatic(bool isStatic);

  size_t getParameterCount() const;
  const std::vector<PhParameterInfo> &getParameters() const;
  void setParameters(std::vector<PhParameterInfo> parameters);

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
