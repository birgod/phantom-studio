#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhStringMap.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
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
  // The values a registration writes by hand, each made into a PhVariant here
  // rather than where it is written. A temporary PhVariant costs its caller
  // ~250 bytes of construction and destruction, and the engine's registrations
  // write ~3400 of them. The same PhVariant comes of each as before; anything
  // else takes the template, and is made where it is written.
  void addMetadata(std::string_view key, bool value);
  void addMetadata(std::string_view key, int8_t value);
  void addMetadata(std::string_view key, int16_t value);
  void addMetadata(std::string_view key, int32_t value);
  void addMetadata(std::string_view key, int64_t value);
  void addMetadata(std::string_view key, uint8_t value);
  void addMetadata(std::string_view key, uint16_t value);
  void addMetadata(std::string_view key, uint32_t value);
  void addMetadata(std::string_view key, uint64_t value);
  void addMetadata(std::string_view key, float value);
  void addMetadata(std::string_view key, double value);
  void addMetadata(std::string_view key, const char *value);
  void addMetadata(std::string_view key, std::string value);
  template <typename V>
    requires(!std::is_same_v<std::decay_t<V>, PhVariant>)
  void addMetadata(std::string_view key, V &&value) {
    addMetadata(key, PhVariant(std::forward<V>(value)));
  }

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
