#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhCallableInfo.hpp"

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <typeinfo>

// Forward declarations
class PhVariant;
class PhTypeInfo;

struct PH_API PhInvokeResult {
  bool success = false;
  PhVariant value;
  std::string diagnostic;

  static PhInvokeResult ok(PhVariant value = {});
  static PhInvokeResult fail(std::string diagnostic);
};

class PH_API PhMethodInfo : public PhCallableInfo {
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

  // Both representations, as on PhParameterInfo.
  const std::type_info *returnTypeId() const;
  void setReturnTypeId(const std::type_info *typeId);
  PhTypeInfo *returnType() const;
  void setReturnType(PhTypeInfo *type);

  bool isConst() const;
  void setConst(bool isConst);

  bool isStatic() const;
  void setStatic(bool isStatic);

  void setInvoke(std::function<PhVariant(void *, PhVariant *, size_t)> func);
};
