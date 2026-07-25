#pragma once

#include "PhApi.hpp"
#include "PhStringMap.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Annotations attached to a reflected entity, shared by every Info class so
// that editor hints, binding directives and documentation are declared the same
// way on a type, a property, a method, a parameter, a signal, a constructor or
// an enum.
class PH_API PhMetadataHolder {
public:
  PhMetadataHolder();
  ~PhMetadataHolder();

  PhMetadataHolder(const PhMetadataHolder &other);
  PhMetadataHolder &operator=(const PhMetadataHolder &other);
  PhMetadataHolder(PhMetadataHolder &&) noexcept;
  PhMetadataHolder &operator=(PhMetadataHolder &&) noexcept;

  void addMetadata(std::string_view key, PhVariant value);
  PhVariant getMetadata(std::string_view key) const;
  bool hasMetadata(std::string_view key) const;
  std::vector<std::string> getMetadataKeys() const;
  const PhStringMap<PhVariant> &getAllMetadata() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
