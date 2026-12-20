#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMetaKey.hpp"
#include "reflection/PhStringMap.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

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

  // What is stated under a key; where nothing is, or what a script stated is
  // not of the key's type, the key's fallback.
  bool meta(const PhMetaFlag &key) const;
  bool meta(const PhMetaKey<bool> &key) const;
  int64_t meta(const PhMetaKey<int64_t> &key) const;
  double meta(const PhMetaKey<double> &key) const;
  std::string meta(const PhMetaKey<std::string> &key) const;
  PhVariant meta(const PhMetaKey<PhVariant> &key) const;
  // Whether anything is stated, an empty value too: one that keeps a type from
  // taking its base's.
  bool states(const auto &key) const { return metadata().contains(key.name); }

  // Not templates: the registrations state thousands, and each would make its
  // PhVariant where it is written.
  void setMeta(const PhMetaFlag &key);
  void setMeta(const PhMetaKey<bool> &key, bool value);
  void setMeta(const PhMetaKey<int64_t> &key, int64_t value);
  void setMeta(const PhMetaKey<double> &key, double value);
  void setMeta(const PhMetaKey<std::string> &key, std::string_view value);
  void setMeta(const PhMetaKey<PhVariant> &key, const PhVariant &value);

  // All of it by name, for whoever passes it on without knowing the keys: a
  // description sent to a client, the hints a script's class declares.
  const PhStringMap<PhVariant> &metadata() const;
  void setMetadata(std::string_view name, PhVariant value);
  void removeMetadata(std::string_view name);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
