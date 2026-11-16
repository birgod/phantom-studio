#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMetadataHolder.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <string>
#include <string_view>

class PhTypeInfo;

// A named compile-time value: a module constant (Phantom.Math.PI) or a class
// constant. The value is captured at registration, so bindings expose it
// without needing the C++ symbol.
class PH_API PhConstantInfo : public PhMetadataHolder {
public:
  PhConstantInfo();
  PhConstantInfo(std::string_view name, PhVariant value, PhTypeInfo *type);
  ~PhConstantInfo();

  PhConstantInfo(const PhConstantInfo &other);
  PhConstantInfo &operator=(const PhConstantInfo &other);
  PhConstantInfo(PhConstantInfo &&) noexcept;
  PhConstantInfo &operator=(PhConstantInfo &&) noexcept;

  const std::string &getName() const;
  void setName(std::string name);

  const PhVariant &getValue() const;
  void setValue(PhVariant value);

  PhTypeInfo *getType() const;
  void setType(PhTypeInfo *type);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
