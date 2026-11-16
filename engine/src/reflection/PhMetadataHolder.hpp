#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhStringMap.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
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

  // Typed readers, so callers stop repeating
  // `getMetadata(k).isValid() ? getMetadata(k).toX() : fallback`.
  std::string metaString(std::string_view key, std::string fallback = {}) const;
  bool metaBool(std::string_view key, bool fallback = false) const;
  double metaReal(std::string_view key, double fallback = 0.0) const;
  int64_t metaInt(std::string_view key, int64_t fallback = 0) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
