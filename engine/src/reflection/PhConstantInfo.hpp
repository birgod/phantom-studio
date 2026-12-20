#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMetadataHolder.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <string>
#include <string_view>

class PhTypeInfo;

// A named compile-time value in a module (Phantom.Math.PI). The value is
// captured at registration, so bindings expose it without needing the C++
// symbol.
class PH_API PhConstantInfo : public PhMetadataHolder {
public:
  PhConstantInfo(std::string_view name, PhVariant value, PhTypeInfo *type);
  ~PhConstantInfo();

  PhConstantInfo(const PhConstantInfo &other);
  PhConstantInfo &operator=(const PhConstantInfo &other);
  PhConstantInfo(PhConstantInfo &&) noexcept;
  PhConstantInfo &operator=(PhConstantInfo &&) noexcept;

  const std::string &name() const;

  const PhVariant &value() const;

  PhTypeInfo *type() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
